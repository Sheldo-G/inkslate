#include "pomodoro_manager.h"
#include "sdcard_manager.h"
#include "mp3_tag_utils.h"  // 工单 38：解码前显式跳过 ID3v2
#include "psram_allocator.h"  // 工单 38：PCM 向量 PsramVector（OutputData PSRAM 重载）
#include "yielding_playback.h"  // 工单 34②：让路谓词/输出门/重采样 RAII/声道转换共享件
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <freertos/idf_additions.h>  // 工单 38：xTaskCreatePinnedToCoreWithCaps（PSRAM 任务栈）
#include "esp_audio_dec_default.h"
#include "esp_audio_simple_dec.h"
#include "esp_audio_simple_dec_default.h"
#include <esp_ae_rate_cvt.h>
#include "board.h"
#include "display/display.h"
#include "application.h"
#include "assets/lang_config.h"
#include <cstdio>
#include <cstring>
#include <memory>  // 工单 51：SD I/O 租约 unique_ptr 守卫
#include <algorithm>

// ===== 公开接口 =====

bool PomodoroManager::start(int minutes, bool white_noise) {
    // 如果已经在运行，先停止
    if (state_.load() != IDLE) {
        stop();
        vTaskDelay(pdMS_TO_TICKS(500));  // 等待旧任务清理
    }

    minutes_ = minutes;
    play_white_noise_ = white_noise;

    int total_secs = minutes * 60;
    stop_requested_.store(false);
    noise_stop_requested_.store(false);
    remaining_seconds_.store(total_secs);
    total_seconds_.store(total_secs);
    state_.store(COUNTING);

    // 启动倒计时主任务（工单 51 / 审计 D-04：创建结果必查——旧实现失败仍返回
    // true 且状态停在 COUNTING，形成"假启动"。失败回滚状态返回 false，与
    // startWhiteNoiseTask 的工单 38 判查同款语义）
    if (xTaskCreatePinnedToCore(PomodoroTask, "pomodoro_task", 4 * 1024, this, 2,
                                &pomodoro_task_handle_, 0) != pdPASS) {
        pomodoro_task_handle_ = nullptr;
        state_.store(IDLE);
        remaining_seconds_.store(0);
        total_seconds_.store(0);
        ESP_LOGE(TAG, "番茄钟任务创建失败（internal free=%u largest=%u），不启动",
                 static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
                 static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)));
        return false;
    }

    // 启动白噪音播放
    if (white_noise && SdcardManager::getInstance().isMounted()) {
        auto files = scanWhiteNoiseFiles();
        if (!files.empty()) {
            startWhiteNoiseTask();
        } else {
            ESP_LOGW(TAG, "SD 卡 %s 目录下没有找到 MP3 文件，跳过白噪音", WHITE_NOISE_DIR);
        }
    }

    ESP_LOGI(TAG, "番茄钟已启动: %d 分钟倒计时, 白噪音=%s", minutes, white_noise ? "开" : "关");
    return true;
}

void PomodoroManager::stop() {
    if (state_.load() == IDLE) return;

    stop_requested_.store(true);
    stopWhiteNoise();
    state_.store(IDLE);
    remaining_seconds_.store(0);
    total_seconds_.store(0);

    // 等待任务退出
    if (pomodoro_task_handle_) {
        int wait_count = 0;
        while (pomodoro_task_handle_ && wait_count < 20) {
            vTaskDelay(pdMS_TO_TICKS(100));
            wait_count++;
        }
    }

    ESP_LOGI(TAG, "番茄钟已停止");
}

void PomodoroManager::togglePause() {
    State current = state_.load();
    if (current == COUNTING) {
        state_.store(PAUSED);
        stopWhiteNoise();
        ESP_LOGI(TAG, "番茄钟已暂停");
    } else if (current == PAUSED) {
        // 恢复倒计时，重新启动白噪音
        state_.store(COUNTING);
        if (play_white_noise_ && SdcardManager::getInstance().isMounted()) {
            noise_stop_requested_.store(false);
            auto files = scanWhiteNoiseFiles();
            if (!files.empty() && noise_task_handle_ == nullptr) {
                startWhiteNoiseTask();
            }
        }
        ESP_LOGI(TAG, "番茄钟已恢复");
    }
}

std::string PomodoroManager::getStateText() const {
    switch (state_.load()) {
        case IDLE:     return "空闲";
        case COUNTING: return "倒计时中";
        case PAUSED:   return "已暂停";
        default:       return "未知";
    }
}

std::string PomodoroManager::getRemainingTimeStr() const {
    int secs = remaining_seconds_.load();
    int min = secs / 60;
    int sec = secs % 60;
    char buf[16];
    snprintf(buf, sizeof(buf), "%02d:%02d", min, sec);
    return std::string(buf);
}

PomodoroManager::~PomodoroManager() {
    stop();
}

// ===== 内部方法 =====

std::vector<std::string> PomodoroManager::scanWhiteNoiseFiles() {
    return SdcardManager::getInstance().listFiles(WHITE_NOISE_DIR, ".mp3");
}

bool PomodoroManager::startWhiteNoiseTask() {
    // 工单 38：任务栈改 PSRAM（根因与 music_player StartTaskLocked 同款——
    // 首次语音会话后稳态 internal free≈8.5KB，8KB 内部栈创建必失败，且旧代码
    // 不检查返回值完全静默）。白噪音任务用较低优先级，避免影响 UI 与语音主流程。
    const BaseType_t ok = xTaskCreatePinnedToCoreWithCaps(
        WhiteNoiseTask, "white_noise", 8 * 1024, this, 1, &noise_task_handle_, 0,
        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (ok != pdPASS) {
        noise_task_handle_ = nullptr;
        ESP_LOGE(TAG, "白噪音任务创建失败（internal free=%u largest=%u）",
                 static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
                 static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)));
        return false;
    }
    return true;
}

void PomodoroManager::stopWhiteNoise() {
    noise_stop_requested_.store(true);
    int wait_count = 0;
    while (noise_task_handle_ && wait_count < 30) {
        vTaskDelay(pdMS_TO_TICKS(100));
        wait_count++;
    }
}

// ===== 倒计时主任务（纯倒计时，到 0 就结束） =====

void PomodoroManager::PomodoroTask(void* arg) {
    auto* self = static_cast<PomodoroManager*>(arg);

    ESP_LOGI(TAG, "倒计时任务启动，共 %d 秒", self->remaining_seconds_.load());

    while (!self->stop_requested_.load()) {
        State current = self->state_.load();

        if (current == PAUSED) {
            // 暂停状态，不倒计时
            vTaskDelay(pdMS_TO_TICKS(500));
            continue;
        }

        if (current == IDLE) {
            break;
        }

        // 每秒倒计时
        vTaskDelay(pdMS_TO_TICKS(1000));

        if (self->stop_requested_.load()) break;
        if (self->state_.load() == PAUSED) continue;

        int remaining = self->remaining_seconds_.load();
        if (remaining > 0) {
            self->remaining_seconds_.store(remaining - 1);
        }

        // 倒计时结束
        if (remaining <= 1) {
            ESP_LOGI(TAG, "倒计时结束！");

            // 停止白噪音
            self->stopWhiteNoise();

            // 屏幕显示提醒（经 ChatFeed 桥接进对话页转录 + 音乐页 AI 卡片；
            // 框架番茄钟页经 on_finished 横幅提醒）
            auto display = Board::GetInstance().GetDisplay();
            if (display) {
                display->SetChatMessage("system", "时间到！倒计时结束~");
            }

            // 回到空闲
            self->state_.store(IDLE);
            self->remaining_seconds_.store(0);
            self->total_seconds_.store(0);

            // 结束提醒（工单 13：屏幕 + 声音）：提示音走 AudioService 解码队列
            //（跨任务安全，备忘闹钟 Alert 同款先例）；随后触发自然结束回调
            //（UI 框架番茄钟页横幅）。注意先置 IDLE 再回调，注册方读到的是终态。
            Application::GetInstance().PlaySound(Lang::Sounds::OGG_SUCCESS);
            if (self->on_finished_) {
                self->on_finished_();
            }
            break;
        }
    }

    self->pomodoro_task_handle_ = nullptr;
    ESP_LOGI(TAG, "倒计时任务退出");
    vTaskDelete(nullptr);
}

// ===== 白噪音播放任务 =====

void PomodoroManager::WhiteNoiseTask(void* arg) {
    auto* self = static_cast<PomodoroManager*>(arg);
    auto& board = Board::GetInstance();
    auto codec = board.GetAudioCodec();
    auto& app = Application::GetInstance();

    ESP_LOGI(TAG, "白噪音播放任务启动");

    // 扫描可用的白噪音文件
    auto files = self->scanWhiteNoiseFiles();
    if (files.empty()) {
        ESP_LOGW(TAG, "没有找到白噪音文件");
        self->noise_task_handle_ = nullptr;
        vTaskDeleteWithCaps(nullptr);  // 工单 38：WithCaps 创建的任务须配对删除
        return;
    }

    // 选第一个文件（如果有多个可以后续加随机）
    std::string file_path = files[0];
    ESP_LOGI(TAG, "播放白噪音: %s", file_path.c_str());

    // 解码器相关变量
    constexpr int kReadBufSize = 2048;
    int out_buf_size = 8192;
    uint8_t* in_buf = nullptr;
    uint8_t* out_buf = nullptr;
    esp_audio_simple_dec_handle_t decoder = nullptr;
    rlcd_media::PcmRateConverter rate_cvt;  // 工单 34②：重采样器 RAII（原裸 handle）
    bool decoder_registered = false;

    auto& audio_svc = app.GetAudioService();
    // 工单 34②：让路输出门（原 noise_output_enabled 标志 + SetActive/EnableOutput
    // 成对迁移的共享实现；各调用点方法形态与原逐调用一致，见 yielding_playback.h）
    // 工单 62 / 审计 D-02：持有位改共享输出租约（三站点同一注册表，最后释放
    // 者才停 codec + 清 external）
    rlcd_media::PlaybackOutputGate gate(rlcd_media::SharedOutputLease(audio_svc, *codec));
    // 工单 51（审计 D-04）：SD I/O 租约——文件持有期与 SD 重挂载互斥。
    // 声明在 goto cleanup 之前（跨越非平凡初始化跳转非法）；释放点在各
    // fclose 旁成对显式 reset（vTaskDeleteWithCaps 不回栈，不依赖析构）。
    std::unique_ptr<SdcardManager::IoLease> sd_lease;

    // 工单 38：解码/文件缓冲改 PSRAM（旧代码 MALLOC_CAP_8BIT 全落内部 RAM：
    // 稳态 internal free≈8.5KB 连 10KB 缓冲都放不下；与 music_player/推流同纪律）
    in_buf = static_cast<uint8_t*>(heap_caps_malloc(kReadBufSize, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    out_buf = static_cast<uint8_t*>(heap_caps_malloc(out_buf_size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!in_buf || !out_buf) {
        ESP_LOGE(TAG, "内存不足，无法播放白噪音");
        goto cleanup;
    }

    // 循环播放（文件播完后重新打开）
    while (!self->noise_stop_requested_.load()) {
        sd_lease = std::make_unique<SdcardManager::IoLease>();
        if (!sd_lease->ok()) {
            sd_lease.reset();
            ESP_LOGW(TAG, "SD 卡重挂载进行中，白噪音停止");
            break;
        }
        FILE* fp = fopen(file_path.c_str(), "rb");
        if (!fp) {
            ESP_LOGE(TAG, "无法打开白噪音文件: %s", file_path.c_str());
            sd_lease.reset();
            break;
        }
        {
            // 工单 38：解码前显式跳过 ID3v2（失败自动回 0 交给 parser 兜底）
            const long id3_skipped = rlcd_media::Mp3SkipId3v2(fp);
            if (id3_skipped > 0) {
                ESP_LOGI(TAG, "白噪音：跳过 ID3v2 标签 %ld 字节", id3_skipped);
            }
        }

        // 取得共享解码器登记并打开 MP3 解码器（工单 62 / 审计 D-01：引用计数
        // +锁——与 music 本地播放源互协调，每轮文件的取得/归还只动计数，双源
        // 重叠期不落底层 register/unregister；失败分支 = 原"注册默认解码器
        // 失败"错误路径逐调用保留）
        if (!rlcd_media::SharedDecoderRegistrationInstance().Acquire()) {
            ESP_LOGE(TAG, "取得共享解码器登记失败");
            fclose(fp);
            sd_lease.reset();
            break;
        }
        decoder_registered = true;

        esp_audio_simple_dec_cfg_t dec_cfg = {
            .dec_type = ESP_AUDIO_SIMPLE_DEC_TYPE_MP3,
            .dec_cfg = nullptr,
            .cfg_size = 0,
            .use_frame_dec = false,
        };
        esp_audio_err_t ret = esp_audio_simple_dec_open(&dec_cfg, &decoder);
        if (ret != ESP_AUDIO_ERR_OK || !decoder) {
            ESP_LOGE(TAG, "打开 MP3 解码器失败: %d", ret);
            fclose(fp);
            sd_lease.reset();
            break;
        }

        gate.PokeExternalActive();  // 形态 C：SetActive(true) 无条件（原每轮起始段）
        gate.EnsureOutputOn();      // 形态 D：输出前取得租约（工单 62：未持有即入册，
                                    // 最后释放者才停共享输出——他源在播时不误关）

        bool info_ready = false;
        int stream_sample_rate = codec->output_sample_rate();
        int stream_channels = 1;

        // 读取并解码文件
        while (!self->noise_stop_requested_.load()) {
            // AI 语音会话期间让出音频通道，避免与白噪音抢占导致卡顿
            DeviceState ds = app.GetDeviceState();
            // 语音链路占用期间（连接/聆听/播报）都让出音频输出，
            // 避免白噪音与 ASR/TTS 反复抢占导致 I2S 通道频繁重开。
            //（工单 34②：谓词收敛 rlcd_media::InVoiceSession，判定集合逐字一致）
            const bool in_voice_session = rlcd_media::InVoiceSession(ds);
            if (in_voice_session) {
                gate.Release();  // 形态 E：持有时成对让出（原让路分支）
                vTaskDelay(pdMS_TO_TICKS(120));
                continue;
            }
            gate.AcquireIfOff();  // 形态 B：未持有才重新取得（原恢复分支）

            int read_bytes = fread(in_buf, 1, kReadBufSize, fp);
            if (read_bytes <= 0) {
                // 文件读完，跳出内层循环准备重新播放
                ESP_LOGI(TAG, "白噪音文件播放完一轮，准备循环");
                break;
            }

            esp_audio_simple_dec_raw_t raw = {
                .buffer = in_buf,
                .len = static_cast<uint32_t>(read_bytes),
                .eos = (read_bytes < kReadBufSize),
                .consumed = 0,
                .frame_recover = ESP_AUDIO_SIMPLE_DEC_RECOVERY_NONE,
            };

            while (raw.len > 0 && !self->noise_stop_requested_.load()) {
                esp_audio_simple_dec_out_t out = {
                    .buffer = out_buf,
                    .len = static_cast<uint32_t>(out_buf_size),
                    .needed_size = 0,
                    .decoded_size = 0,
                };
                ret = esp_audio_simple_dec_process(decoder, &raw, &out);
                if (ret == ESP_AUDIO_ERR_BUFF_NOT_ENOUGH) {
                    auto* new_buf = static_cast<uint8_t*>(heap_caps_realloc(out_buf, out.needed_size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
                    if (!new_buf) {
                        ESP_LOGE(TAG, "扩容解码缓冲区失败");
                        goto file_done;
                    }
                    out_buf = new_buf;
                    out_buf_size = static_cast<int>(out.needed_size);
                    continue;
                }
                if (ret != ESP_AUDIO_ERR_OK) {
                    // 解码错误，跳过这段数据
                    break;
                }

                // 获取解码信息（只需一次）
                if (!info_ready && out.decoded_size > 0) {
                    esp_audio_simple_dec_info_t dec_info = {};
                    if (esp_audio_simple_dec_get_info(decoder, &dec_info) == ESP_AUDIO_ERR_OK) {
                        stream_sample_rate = static_cast<int>(dec_info.sample_rate);
                        stream_channels = std::max(1, static_cast<int>(dec_info.channel));
                        info_ready = true;
                        ESP_LOGI(TAG, "白噪音解码信息: sample_rate=%d channel=%d", stream_sample_rate, stream_channels);
                    }
                }

                if (out.decoded_size > 0) {
                    // 工单 38：PCM/声道转换/重采样缓冲全 PsramVector（旧代码
                    // std::vector 每帧 4-9KB 内部 RAM 瞬态分配，低水位下失败；
                    // OutputData 走 PSRAM 重载，music_player/推流同纪律）
                    PsramVector<int16_t> pcm(out.decoded_size / sizeof(int16_t));
                    memcpy(pcm.data(), out.buffer, out.decoded_size);

                    // 声道转换（工单 34②：模板共享件，分配模式=原每帧新建 PsramVector）
                    if (stream_channels == 2 && codec->output_channels() == 1) {
                        PsramVector<int16_t> mono;
                        rlcd_media::StereoToMono(pcm, mono);
                        pcm = std::move(mono);
                    } else if (stream_channels == 1 && codec->output_channels() == 2) {
                        PsramVector<int16_t> stereo;
                        rlcd_media::MonoToStereo(pcm, stereo);
                        pcm = std::move(stereo);
                    }

                    // 重采样（工单 34②：PcmRateConverter RAII；cfg 字段与原逐一致，
                    // 缓冲仍每帧新建 PsramVector——33 内存布局红线不动）
                    if (stream_sample_rate != codec->output_sample_rate()) {
                        if (rate_cvt.Ensure(stream_sample_rate, codec->output_sample_rate(),
                                            codec->output_channels())) {
                            const uint32_t in_samples = static_cast<uint32_t>(
                                pcm.size() / codec->output_channels());
                            const uint32_t out_samples = rate_cvt.MaxOutSamples(in_samples);
                            PsramVector<int16_t> resampled(
                                static_cast<size_t>(out_samples) * codec->output_channels());
                            const uint32_t actual_out =
                                rate_cvt.Process(pcm.data(), in_samples, resampled.data(),
                                                 out_samples);
                            resampled.resize(
                                static_cast<size_t>(actual_out) * codec->output_channels());
                            pcm = std::move(resampled);
                        }
                    }

                    if (!pcm.empty()) {
                        gate.EnsureOutputOn();  // 形态 D：输出前取得租约（原解码环内分支）
                        codec->OutputData(pcm);
                    }
                }

                raw.len -= raw.consumed;
                raw.buffer += raw.consumed;
            }
        }

file_done:
        fclose(fp);
        sd_lease.reset();  // 工单 51：文件关闭即还租约

        // 关闭解码器（每轮循环重新打开，确保状态干净）
        if (decoder) {
            esp_audio_simple_dec_close(decoder);
            decoder = nullptr;
        }
        if (decoder_registered) {
            // 工单 62 / 审计 D-01：归还共享登记计数（另一源持有时不落底层反注册）
            rlcd_media::SharedDecoderRegistrationInstance().Release();
            decoder_registered = false;
        }
        rate_cvt.Close();  // 每轮文件末显式关闭（重开由下轮 Ensure；析构不会执行，
                           // vTaskDeleteWithCaps 不返回——与原裸 handle 关闭点一致）

        // 循环间隔（避免文件读完后立即重开导致 CPU 占用过高）
        vTaskDelay(pdMS_TO_TICKS(100));
    }

cleanup:
    if (decoder) {
        esp_audio_simple_dec_close(decoder);
    }
    if (decoder_registered) {
        // 工单 62 / 审计 D-01：任务 cleanup 归还共享登记计数
        rlcd_media::SharedDecoderRegistrationInstance().Release();
    }
    rate_cvt.Close();  // 显式关闭（同上：vTaskDeleteWithCaps 前必须手动回收）
    if (in_buf) heap_caps_free(in_buf);
    if (out_buf) heap_caps_free(out_buf);
    gate.ReleaseForced();  // 形态 F：归还租约（工单 62：最后释放者停 codec + 清
                           // external；未持有但 poke 过 → 仅无人持有时收 external）

    self->noise_task_handle_ = nullptr;
    ESP_LOGI(TAG, "白噪音播放任务退出");
    vTaskDeleteWithCaps(nullptr);  // 工单 38：PSRAM 栈任务配对删除
}
