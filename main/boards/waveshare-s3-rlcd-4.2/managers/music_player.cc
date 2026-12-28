// 本地音乐播放器实现（工单 15）——mp3/wav 解码任务，模式与互斥让路见头注释。
//
// 播放路径（白噪音先例 pomodoro_manager.cc WhiteNoiseTask 的扩展）：
//   SD 文件 → mp3: esp_audio_simple_dec / wav: RIFF PCM16 直读 →
//   声道转换 → esp_ae_rate_cvt 重采样到 codec 输出率（24kHz）→ codec->OutputData
//
// 缓冲纪律（工单 15 内存红线，工单 26 先例）：
//   in/out/PCM/重采样缓冲全部 PSRAM——裸缓冲 heap_caps_malloc(MALLOC_CAP_SPIRAM)，
//   PCM 向量 PsramVector<int16_t>（codec OutputData 的 PSRAM 重载），
//   内部 RAM 零常驻增量（任务栈 8KB 除外，白噪音同款量级）。
#include "music_player.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <memory>  // 工单 51：SD I/O 租约 unique_ptr 守卫

#include <esp_heap_caps.h>
#include <esp_log.h>
#include <freertos/idf_additions.h>  // 工单 38：xTaskCreatePinnedToCoreWithCaps（PSRAM 任务栈）
#include <sys/stat.h>

#include "esp_ae_rate_cvt.h"
#include "esp_audio_dec_default.h"
#include "esp_audio_simple_dec.h"
#include "esp_audio_simple_dec_default.h"

#include "application.h"
#include "mp3_tag_utils.h"  // 工单 38：解码前显式跳过 ID3v2
#include "psram_allocator.h"
#include "board.h"
#include "sdcard_manager.h"
#include "yielding_playback.h"  // 工单 34②：让路谓词/输出门/重采样 RAII/声道转换共享件
#include "ui/apps/wav_format.h"  // 工单 34：WAV 头解析单一实现（与 recorder_model 统一）

namespace {

// ---------- MP3 时长估算（首帧码率 × 文件大小，CBR 精度/VBR 尽力而为） ----------
// 只做展示用估算（进度条分母）；真实曲终由解码 EOF 判定，估算偏差不影响播放。
uint32_t EstimateMp3DurationMs(FILE* fp, const char* path) {
    struct stat st;
    if (stat(path, &st) != 0 || st.st_size <= 0) return 0;
    uint64_t offset = 0;
    uint8_t head[10];
    rewind(fp);
    // 跳过 ID3v2 标签（synchsafe 长度）
    if (fread(head, 1, 10, fp) == 10 && std::memcmp(head, "ID3", 3) == 0) {
        const uint32_t tag_size =
            ((static_cast<uint32_t>(head[6]) & 0x7F) << 21) |
            ((static_cast<uint32_t>(head[7]) & 0x7F) << 14) |
            ((static_cast<uint32_t>(head[8]) & 0x7F) << 7) |
            (static_cast<uint32_t>(head[9]) & 0x7F);
        offset = 10u + tag_size;
    }
    // 从 offset 起扫描帧同步（最多 8KB，覆盖 Xing/VBRI 头帧）。
    // 工单 38：扫描缓冲改 PSRAM 堆——原 8KB 栈数组在 8KB 任务栈上必炸
    //（真机实证 stack overflow in task music_local；旧固件因任务创建先失败
    // 从未暴露），堆分配保持扫描窗口行为完全不变。
    fseek(fp, static_cast<long>(offset), SEEK_SET);
    std::vector<uint8_t> scan_heap(8192);
    uint8_t* scan = scan_heap.data();
    const size_t got = fread(scan, 1, scan_heap.size(), fp);
    static const uint16_t kMpeg1L3[16] = {0, 32, 40, 48, 56, 64, 80, 96,
                                          112, 128, 160, 192, 224, 256, 320, 0};
    static const uint16_t kMpeg2L3[16] = {0, 8, 16, 24, 32, 40, 48, 56,
                                          64, 80, 96, 112, 128, 144, 160, 0};
    for (size_t i = 0; i + 4 <= got; ++i) {
        if (scan[i] != 0xFF || (scan[i + 1] & 0xE0) != 0xE0) continue;
        const uint8_t version_bits = (scan[i + 1] >> 3) & 0x03;  // 3=MPEG1 2=MPEG2 0=MPEG2.5
        const uint8_t layer_bits = (scan[i + 1] >> 1) & 0x03;    // 1=Layer III
        if (layer_bits != 1 || version_bits == 1) continue;
        const uint8_t br_idx = (scan[i + 2] >> 4) & 0x0F;
        if (br_idx == 0 || br_idx == 15) continue;  // free/VBR 头帧：不估
        const uint32_t kbps = (version_bits == 3) ? kMpeg1L3[br_idx] : kMpeg2L3[br_idx];
        if (kbps == 0) continue;
        const uint64_t audio_bytes =
            (static_cast<uint64_t>(st.st_size) > offset + i)
                ? static_cast<uint64_t>(st.st_size) - offset - i
                : 0;
        // duration_ms = bytes * 8 / kbps（kbps = kbit/s；ms = bytes*8/kbit）
        return static_cast<uint32_t>(audio_bytes * 8 / kbps);
    }
    return 0;  // 未识别：时长未知（页面显示 --:--，legacy 同款降级）
}

bool EndsWithNoCase(const std::string& s, const char* suffix) {
    const size_t n = std::strlen(suffix);
    if (s.size() < n) return false;
    for (size_t i = 0; i < n; ++i) {
        if (std::tolower(static_cast<unsigned char>(s[s.size() - n + i])) !=
            std::tolower(static_cast<unsigned char>(suffix[i]))) {
            return false;
        }
    }
    return true;
}

}  // namespace

// ===== 控制面（任意线程，mutex_ 串行化） =====

rlcd_ui::LocalMusicSnapshot MusicPlayer::GetSnapshot() {
    std::lock_guard<std::mutex> lock(mutex_);
    return engine_.GetSnapshot();
}

std::vector<std::string> MusicPlayer::ScanDirLocked() {
    std::vector<std::string> tracks;
    if (!SdcardManager::getInstance().isMounted()) {
        return tracks;
    }
    auto& sd = SdcardManager::getInstance();
    auto mp3 = sd.listFiles(MUSIC_DIR, ".mp3");
    auto wav = sd.listFiles(MUSIC_DIR, ".wav");
    tracks.insert(tracks.end(), mp3.begin(), mp3.end());
    tracks.insert(tracks.end(), wav.begin(), wav.end());
    std::sort(tracks.begin(), tracks.end());  // 名字升序（readdir 序不确定）
    return tracks;
}

std::vector<std::string> MusicPlayer::Rescan() {
    std::lock_guard<std::mutex> lock(mutex_);
    auto tracks = ScanDirLocked();
    // SetTracks 按路径保持正在播放曲目（热插拔/串口 rescan 不打断播放）
    engine_.SetTracks(std::move(tracks));
    return engine_.tracks();
}

bool MusicPlayer::SdReady() {
    return SdcardManager::getInstance().isMounted();
}

void MusicPlayer::PlayAt(size_t index) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!engine_.PlayAt(static_cast<int>(index))) {
        return;
    }
    task_stop_.store(false);
    StartTaskLocked();
}

void MusicPlayer::TogglePause() {
    std::lock_guard<std::mutex> lock(mutex_);
    engine_.TogglePause();
}

void MusicPlayer::Next() {
    std::lock_guard<std::mutex> lock(mutex_);
    engine_.NextManual();  // 停止态 → 播放选中曲；播放态 → 回绕换曲（任务经 generation 感知）
    task_stop_.store(false);
    StartTaskLocked();     // 覆盖"停止后按下一曲 = 从选中曲开播"的路径
}

void MusicPlayer::MoveSelection(int delta) {
    std::lock_guard<std::mutex> lock(mutex_);
    engine_.MoveSelection(delta);
}

void MusicPlayer::Stop() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        engine_.Stop();
        task_stop_.store(true);  // 请求任务退出（回收栈/缓冲）
    }
    // 锁外等待任务退出（≤3s，白噪音 stopWhiteNoise 同款；任务轮询周期 ≤200ms）
    for (int i = 0; i < 30; ++i) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (task_handle_ == nullptr) {
                return;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    ESP_LOGW(TAG, "等待播放任务退出超时（任务将自行清理）");
}

rlcd_ui::MusicPlayMode MusicPlayer::GetMode() {
    std::lock_guard<std::mutex> lock(mutex_);
    return engine_.mode();
}

void MusicPlayer::SetMode(rlcd_ui::MusicPlayMode mode) {
    std::lock_guard<std::mutex> lock(mutex_);
    engine_.SetMode(mode);
}

bool MusicPlayer::DeleteAt(size_t index) {
    std::string removed_path;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (index >= engine_.track_count()) {
            return false;
        }
        removed_path = engine_.tracks()[index];
        // RemoveTrackAt：删的是正在播放曲目 → 引擎停止 + generation 自增
        //（任务下轮轮询即关闭文件句柄；FATFS unlink 打开中的文件合法，POSIX 语义）
        if (!engine_.RemoveTrackAt(index)) {
            return false;
        }
    }
    const bool ok = (std::remove(removed_path.c_str()) == 0);
    ESP_LOGI(TAG, "删除曲目 %s: %s", removed_path.c_str(), ok ? "成功" : "失败");
    return ok;
}

MusicPlayer::~MusicPlayer() {
    task_stop_.store(true);  // 进程生命周期单例，实际不析构；防御性置位
}

void MusicPlayer::StartTaskLocked() {
    if (task_handle_ != nullptr) {
        return;  // 已在运行（含停止态待命窗口）：任务经 generation 感知新状态
    }
    // 工单 38：任务栈改 PSRAM（xTaskCreatePinnedToCoreWithCaps；IDF Xtensa 端口
    // StackType_t=uint8_t → 深度单位仍是字节，与普通 xTaskCreate 语义一致，TCB
    // 仍落内部 ~370B）。根因：首次语音会话后 AfeAudioProcessor 常驻占 ~13KB
    // internal，稳态 free≈8.5KB/min≈6.7KB（t35 round5 串口实测 serial_boot_
    // mergetree.log），8KB 内部栈+TCB 创建必失败且旧代码仅日志静默——与工单 37
    // 录音机"播放任务创建失败"同根因。播放任务不做 flash/NVS 写（模式持久化在
    // UI/串口线程），PSRAM 栈安全（CONFIG_SPIRAM_ALLOW_STACK_EXTERNAL_MEMORY=y）。
    const BaseType_t ok = xTaskCreatePinnedToCoreWithCaps(
        PlayTask, "music_local", kTaskStack, this, kTaskPriority, &task_handle_, 0,
        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (ok != pdPASS) {
        task_handle_ = nullptr;
        // 失败不再静默：记录内部水位供取证，并把引擎回退到停止态（UI 不假"播放中"）
        ESP_LOGE(TAG, "播放任务创建失败（internal free=%u largest=%u）",
                 static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
                 static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)));
        engine_.Stop();
    }
}

// ===== 解码任务 =====
//
// 生命周期：PlayAt/Next 拉起；停止态待命 kIdleExitDelayTicks 后自行退出回收资源
//（自然曲终 once 模式停止 → 待命窗口内再播免重建）。task_stop_ 立即退出。
void MusicPlayer::PlayTask(void* arg) {
    auto* self = static_cast<MusicPlayer*>(arg);
    auto& board = Board::GetInstance();
    auto codec = board.GetAudioCodec();
    auto& app = Application::GetInstance();
    auto& audio_svc = app.GetAudioService();

    ESP_LOGI(TAG, "本地播放任务启动");

    // ---- PSRAM 缓冲（内存红线：解码/文件缓冲零内部 RAM） ----
    constexpr int kReadBufSize = 4096;
    int out_buf_size = 8192;
    uint8_t* in_buf = static_cast<uint8_t*>(
        heap_caps_malloc(kReadBufSize, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    uint8_t* out_buf = static_cast<uint8_t*>(
        heap_caps_malloc(out_buf_size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (in_buf == nullptr || out_buf == nullptr) {
        ESP_LOGE(TAG, "PSRAM 缓冲分配失败，任务退出");
        if (in_buf) heap_caps_free(in_buf);
        if (out_buf) heap_caps_free(out_buf);
        std::lock_guard<std::mutex> lock(self->mutex_);
        self->task_handle_ = nullptr;
        vTaskDeleteWithCaps(nullptr);  // 工单 38：WithCaps 创建的任务须配对删除
        return;
    }

    // PCM 管线向量（PsramVector：工单 26 codec OutputData PSRAM 重载同款）
    PsramVector<int16_t> pcm;          // 解码/直读 PCM（源采样率/源声道）
    PsramVector<int16_t> converted;    // 声道转换后
    PsramVector<int16_t> resampled;    // 重采样后（= 最终输出块）

    esp_audio_simple_dec_handle_t decoder = nullptr;
    bool decoder_registered = false;
    // 工单 34②：重采样器 RAII（"参数变才重开"策略 = 原 resampler_src_rate/
    // resampler_channels 簿记的共享实现，跨曲复用行为不变）
    rlcd_media::PcmRateConverter rate_cvt;

    FILE* fp = nullptr;
    // SD I/O 租约（工单 51 / 审计 D-04）：fp 持有期间与 SD 重挂载互斥。
    // 打开曲目前 acquire，close_track() 成对释放（任务退出 vTaskDeleteWithCaps
    // 不回栈，故释放点必须在 close_track 而非依赖 unique_ptr 析构）。
    std::unique_ptr<SdcardManager::IoLease> sd_lease;
    std::string open_path;
    uint32_t open_gen = 0;
    bool open_gen_valid = false;
    bool is_wav = false;
    rlcd_ui::WavFormatInfo wav;  // 工单 34：统一 WAV 头解析（ui/apps/wav_format）
    uint32_t wav_remaining = 0;   // data chunk 剩余字节（wav EOF 判据）
    // 工单 34②：让路输出门（原 output_on 标志 + SetActive/EnableOutput 成对迁移；
    // 退出时对称让出，各调用点方法形态与原逐调用一致，见 yielding_playback.h）
    // 工单 62 / 审计 D-02：持有位改共享输出租约（三站点同一注册表，最后释放
    // 者才停 codec + 清 external——一源让路/退出不踩另一活跃源）
    rlcd_media::PlaybackOutputGate gate(rlcd_media::SharedOutputLease(audio_svc, *codec));
    int idle_ticks = 0;
    constexpr int kIdleExitDelayTicks = 50;  // 停止态待命 ~10s（200ms×50）后退出

    // 关闭当前曲目资源（文件/解码器/重采样器保留跨曲复用，见下方注释）
    auto close_track = [&]() {
        if (fp != nullptr) {
            fclose(fp);
            fp = nullptr;
        }
        sd_lease.reset();  // 租约随文件关闭成对释放（工单 51）
        open_path.clear();
        open_gen_valid = false;
        if (decoder != nullptr) {
            esp_audio_simple_dec_close(decoder);
            decoder = nullptr;
        }
    };

    while (true) {
        // ---- 读引擎状态（短锁） ----
        self->mutex_.lock();
        const bool stop_req = self->task_stop_.load();
        const rlcd_ui::LocalMusicSnapshot snap = self->engine_.GetSnapshot();
        const uint32_t gen = self->engine_.generation();
        self->mutex_.unlock();

        if (stop_req) {
            break;
        }
        if (snap.state == rlcd_ui::LocalMusicState::kStopped) {
            // 停止态：立即释放文件/解码器，待命窗口后退出任务（回收栈/缓冲）
            if (fp != nullptr || decoder != nullptr) {
                close_track();
            }
            gate.Release();
            if (++idle_ticks >= kIdleExitDelayTicks) {
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(200));
            continue;
        }
        idle_ticks = 0;
        if (snap.state == rlcd_ui::LocalMusicState::kPaused) {
            vTaskDelay(pdMS_TO_TICKS(150));  // 暂停：文件保持打开，续播零重扫
            continue;
        }

        // ---- 互斥让路（spec 用户故事 32）：语音会话 / AI 推流播放中 ----
        const DeviceState ds = app.GetDeviceState();
        // 工单 34②：谓词收敛 InVoiceSession（判定集合逐字一致）；music 特有的
        // IsMusicPlaying 扩展条件与 SetYielded 标志（让路策略差异）保留在本站。
        const bool in_voice_session = rlcd_media::InVoiceSession(ds);
        if (in_voice_session || app.IsMusicPlaying()) {
            {
                std::lock_guard<std::mutex> lock(self->mutex_);
                self->engine_.SetYielded(true);  // UI 呈现"会话中 · 自动暂停"
            }
            gate.Release();  // 让出 I2S（白噪音先例同款，防抢占爆音）
            vTaskDelay(pdMS_TO_TICKS(120));
            continue;
        }
        {
            std::lock_guard<std::mutex> lock(self->mutex_);
            self->engine_.SetYielded(false);  // 会话结束：自动恢复（手动暂停优先，见引擎）
        }
        gate.AcquireIfOff();  // 防省电定时器关输出（原取得分支）

        // ---- 打开/切换曲目（generation 变化 = 换曲/重扫打断） ----
        if (fp == nullptr || !open_gen_valid || gen != open_gen) {
            close_track();
            std::string path;
            {
                std::lock_guard<std::mutex> lock(self->mutex_);
                if (self->engine_.state() != rlcd_ui::LocalMusicState::kPlaying) {
                    continue;  // 竞态窗口内被暂停/停止：下轮重判
                }
                const std::string* cur = self->engine_.current_track();
                if (cur != nullptr) {
                    path = *cur;
                }
                open_gen = self->engine_.generation();
            }
            if (path.empty()) {
                vTaskDelay(pdMS_TO_TICKS(100));
                continue;
            }
            // 工单 51：打开 SD 文件前先取 I/O 租约——重挂载进行中则本轮推迟
            // （换曲窗口极短，用户无感；重挂载结束后下轮正常打开）
            sd_lease = std::make_unique<SdcardManager::IoLease>();
            if (!sd_lease->ok()) {
                sd_lease.reset();
                ESP_LOGW(TAG, "SD 卡重挂载进行中，推迟打开曲目: %s", path.c_str());
                vTaskDelay(pdMS_TO_TICKS(300));
                continue;
            }
            fp = fopen(path.c_str(), "rb");
            if (fp == nullptr) {
                ESP_LOGE(TAG, "无法打开曲目: %s（跳到下一曲）", path.c_str());
                sd_lease.reset();  // 无文件可持：租约即还
                std::lock_guard<std::mutex> lock(self->mutex_);
                self->engine_.OnTrackEnded();  // 打不开按曲终决策走（next/loop 跳过坏文件）
                continue;
            }
            open_path = path;
            open_gen_valid = true;
            is_wav = EndsWithNoCase(path, ".wav");
            uint32_t duration_ms = 0;
            if (is_wav) {
                // 工单 34：解析统一走 ui/apps/wav_format（chunk 链走查单一实现，
                // 宿主可测）。PCM16 严格校验保留合并前解析器的拒绝条件（移到本
                // 调用点）；截断文件钳制仍由 fstat 探测实际大小（原语义不变）。
                struct stat st;
                const uint64_t actual_size = (fstat(fileno(fp), &st) == 0)
                                                 ? static_cast<uint64_t>(st.st_size)
                                                 : 0;
                wav = rlcd_ui::ParseWavHeaderFile(fp, actual_size);
                if (!wav.valid || wav.bits_per_sample != 16 || wav.channels == 0 ||
                    wav.channels > 2 || wav.sample_rate == 0) {
                    ESP_LOGE(TAG, "WAV 头无效/非 PCM16: %s（跳到下一曲）", path.c_str());
                    close_track();
                    std::lock_guard<std::mutex> lock(self->mutex_);
                    self->engine_.OnTrackEnded();
                    continue;
                }
                fseek(fp, static_cast<long>(wav.data_offset), SEEK_SET);
                wav_remaining = wav.data_size;
                duration_ms = wav.byte_rate > 0
                                  ? static_cast<uint32_t>(
                                        static_cast<uint64_t>(wav.data_size) * 1000 / wav.byte_rate)
                                  : 0;
            } else {
                duration_ms = EstimateMp3DurationMs(fp, path.c_str());
                rewind(fp);
                // 工单 38：解码前显式跳过 ID3v2（用户文件带 38-47KB 标签含
                // APIC 封面；跳过失败自动回 0 交给 parser 兜底）
                const long skipped = rlcd_media::Mp3SkipId3v2(fp);
                if (skipped > 0) {
                    ESP_LOGI(TAG, "跳过 ID3v2 标签 %ld 字节", skipped);
                }
                // MP3 解码器按曲重开（状态干净）；登记走共享注册（工单 62 /
                // 审计 D-01：引用计数+锁——与白噪音源互协调，任务退出归还计数，
                // 不再抢先反注册拆掉另一源正在使用的登记）
                if (!decoder_registered) {
                    decoder_registered =
                        rlcd_media::SharedDecoderRegistrationInstance().Acquire();
                    if (!decoder_registered) {
                        // 原实现忽略 register 返回值，靠 dec_open 失败兜底跳曲；
                        // 共享注册失败同语义：不计数、走下方 dec_open 失败路径
                        ESP_LOGW(TAG, "共享解码器登记失败（按解码打开失败路径跳曲）");
                    }
                }
                esp_audio_simple_dec_cfg_t dec_cfg = {
                    .dec_type = ESP_AUDIO_SIMPLE_DEC_TYPE_MP3,
                    .dec_cfg = nullptr,
                    .cfg_size = 0,
                    .use_frame_dec = false,
                };
                if (esp_audio_simple_dec_open(&dec_cfg, &decoder) != ESP_AUDIO_ERR_OK ||
                    decoder == nullptr) {
                    ESP_LOGE(TAG, "打开 MP3 解码器失败: %s（跳到下一曲）", path.c_str());
                    decoder = nullptr;
                    close_track();
                    std::lock_guard<std::mutex> lock(self->mutex_);
                    self->engine_.OnTrackEnded();
                    continue;
                }
            }
            {
                std::lock_guard<std::mutex> lock(self->mutex_);
                self->engine_.SetTrackDuration(duration_ms);
            }
            ESP_LOGI(TAG, "播放: %s (%s, 估时长 %us)", path.c_str(),
                     is_wav ? "wav" : "mp3", static_cast<unsigned>(duration_ms / 1000));
        }

        // ---- 源格式（wav 头 / mp3 首帧 info） ----
        int stream_rate = is_wav ? static_cast<int>(wav.sample_rate) : codec->output_sample_rate();
        int stream_channels = is_wav ? wav.channels : 1;
        bool info_ready = is_wav;  // wav 打开即就绪；mp3 等首帧解码 info

        // ---- 读一块 → 解码/直读 → 声道转换 → 重采样 → 输出 → 走时 ----
        int read_bytes = 0;
        if (is_wav) {
            uint32_t want = kReadBufSize;
            if (wav_remaining < want) {
                want = wav_remaining;
            }
            if (want == 0) {
                // data chunk 播完 = 曲终
                close_track();
                std::lock_guard<std::mutex> lock(self->mutex_);
                self->engine_.OnTrackEnded();
                continue;
            }
            read_bytes = static_cast<int>(fread(in_buf, 1, want, fp));
            if (read_bytes <= 0) {
                close_track();
                std::lock_guard<std::mutex> lock(self->mutex_);
                self->engine_.OnTrackEnded();
                continue;
            }
            wav_remaining -= static_cast<uint32_t>(read_bytes);
            // PCM16 直读：in_buf 即解码后 PCM
            pcm.assign(reinterpret_cast<const int16_t*>(in_buf),
                       reinterpret_cast<const int16_t*>(in_buf) + read_bytes / 2);
        } else {
            read_bytes = static_cast<int>(fread(in_buf, 1, kReadBufSize, fp));
            if (read_bytes <= 0) {
                // 文件读完 = 曲终（按模式自动切曲/停止）
                close_track();
                std::lock_guard<std::mutex> lock(self->mutex_);
                self->engine_.OnTrackEnded();
                continue;
            }
            esp_audio_simple_dec_raw_t raw = {
                .buffer = in_buf,
                .len = static_cast<uint32_t>(read_bytes),
                .eos = false,
                .consumed = 0,
                .frame_recover = ESP_AUDIO_SIMPLE_DEC_RECOVERY_NONE,
            };
            pcm.clear();
            while (raw.len > 0) {
                esp_audio_simple_dec_out_t out = {
                    .buffer = out_buf,
                    .len = static_cast<uint32_t>(out_buf_size),
                    .needed_size = 0,
                    .decoded_size = 0,
                };
                const esp_audio_err_t ret = esp_audio_simple_dec_process(decoder, &raw, &out);
                if (ret == ESP_AUDIO_ERR_BUFF_NOT_ENOUGH) {
                    uint8_t* grown = static_cast<uint8_t*>(heap_caps_realloc(
                        out_buf, out.needed_size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
                    if (grown == nullptr) {
                        ESP_LOGE(TAG, "解码缓冲扩容失败（PSRAM 不足）");
                        break;
                    }
                    out_buf = grown;
                    out_buf_size = static_cast<int>(out.needed_size);
                    continue;
                }
                if (ret != ESP_AUDIO_ERR_OK) {
                    break;  // 坏帧：丢弃本块剩余（frame_recover=NONE，与白噪音一致）
                }
                if (!info_ready && out.decoded_size > 0) {
                    esp_audio_simple_dec_info_t dec_info = {};
                    if (esp_audio_simple_dec_get_info(decoder, &dec_info) == ESP_AUDIO_ERR_OK) {
                        stream_rate = static_cast<int>(dec_info.sample_rate);
                        stream_channels = std::max(1, static_cast<int>(dec_info.channel));
                        info_ready = true;
                    }
                }
                if (out.decoded_size > 0) {
                    const auto* samples = reinterpret_cast<const int16_t*>(out.buffer);
                    pcm.insert(pcm.end(), samples,
                               samples + out.decoded_size / sizeof(int16_t));
                }
                raw.len -= raw.consumed;
                raw.buffer += raw.consumed;
            }
            if (pcm.empty()) {
                continue;  // 本块无产出（坏帧/缓冲不足），读下一块
            }
        }

        if (pcm.empty() || !info_ready) {
            continue;
        }

        // 声道转换（源声道 → codec 输出声道，白噪音同款；工单 34②：模板共享件，
        // converted 缓冲跨块复用模式不变）
        const PsramVector<int16_t>* src_pcm = &pcm;
        if (stream_channels == 2 && codec->output_channels() == 1) {
            rlcd_media::StereoToMono(pcm, converted);
            src_pcm = &converted;
        } else if (stream_channels == 1 && codec->output_channels() == 2) {
            rlcd_media::MonoToStereo(pcm, converted);
            src_pcm = &converted;
        }

        // 重采样（源率 ≠ 输出率时；换曲变率重开 resampler = PcmRateConverter::Ensure
        // 的参数变重开策略，工单 34②；resampled 缓冲复用模式不变）
        const PsramVector<int16_t>* out_pcm = src_pcm;
        if (stream_rate != codec->output_sample_rate()) {
            if (rate_cvt.Ensure(stream_rate, codec->output_sample_rate(),
                                codec->output_channels())) {
                const uint32_t in_samples =
                    static_cast<uint32_t>(src_pcm->size() / codec->output_channels());
                const uint32_t max_out = rate_cvt.MaxOutSamples(in_samples);
                resampled.resize(static_cast<size_t>(max_out) * codec->output_channels());
                const uint32_t actual_out =
                    rate_cvt.Process(const_cast<int16_t*>(src_pcm->data()), in_samples,
                                     resampled.data(), max_out);
                resampled.resize(static_cast<size_t>(actual_out) * codec->output_channels());
                out_pcm = &resampled;
            }
        }

        if (!out_pcm->empty()) {
            codec->OutputData(const_cast<PsramVector<int16_t>&>(*out_pcm));
            // 走时：按源采样率折算本块音频时长（引擎仅在播放且未让路时推进）
            const uint32_t chunk_ms =
                static_cast<uint32_t>(src_pcm->size()) * 1000 /
                (static_cast<uint32_t>(stream_rate) *
                 static_cast<uint32_t>(std::max(1, codec->output_channels())));
            std::lock_guard<std::mutex> lock(self->mutex_);
            self->engine_.Tick(chunk_ms);
        }
    }

    // ---- 清理（对称回收：文件/解码器/重采样器/PSRAM 缓冲/输出使能） ----
    close_track();
    if (decoder_registered) {
        // 工单 62 / 审计 D-01：归还共享登记计数（最后持有者才落底层反注册）
        rlcd_media::SharedDecoderRegistrationInstance().Release();
    }
    rate_cvt.Close();  // 显式关闭（vTaskDeleteWithCaps 不返回，析构不会执行）
    heap_caps_free(in_buf);
    heap_caps_free(out_buf);
    gate.Release();  // 原退出清理：持有时成对让出（条件语义 = 原 if(output_on)）

    {
        std::lock_guard<std::mutex> lock(self->mutex_);
        self->engine_.SetYielded(false);  // 任务退出复位让路标志（下轮任务重新评估）
        self->task_handle_ = nullptr;
    }
    ESP_LOGI(TAG, "本地播放任务退出");
    vTaskDeleteWithCaps(nullptr);  // 工单 38：PSRAM 栈任务配对删除（内部起临时清理任务）
}
