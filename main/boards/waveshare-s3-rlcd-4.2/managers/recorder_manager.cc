// 录音机业务内核实现（工单 16）。架构/线程模型/守卫策略见 recorder_manager.h 头注释。
// WAV 头与守卫阈值的契约唯一实现在 ui/apps/recorder_model.cc（宿主可测）。
#include "recorder_manager.h"

#include "display/display.h"          // 工单 65：互斥屏示提示（SetChatMessage）
#include "media_exclusion_policy.h"   // 工单 65：互斥判定纯函数（宿主断言同源）

#include <freertos/idf_additions.h>  // 工单 37/38：xTaskCreatePinnedToCoreWithCaps（PSRAM 任务栈）

#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_vfs_fat.h>  // esp_vfs_fat_info（SD 剩余空间；本工具链无 sys/statvfs.h）
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>

#include <esp_ae_rate_cvt.h>

#include "application.h"
#include "audio_service.h"
#include "board.h"
#include "playback_gain.h"      // 工单 70：回放侧数字补偿增益 + C¹ 软拐点限幅（宿主同源）
#include "sdcard_manager.h"
#include "yielding_playback.h"  // 工单 34②：让路谓词/输出门/重采样 RAII/声道转换共享件

// 桥接 static_cast 前提：与 rlcd_ui::RecorderState 数值逐一对齐（对位番茄钟同款断言）
static_assert(static_cast<int>(RecorderManager::IDLE) ==
              static_cast<int>(rlcd_ui::RecorderState::kIdle), "recorder state enum mismatch");
static_assert(static_cast<int>(RecorderManager::RECORDING) ==
              static_cast<int>(rlcd_ui::RecorderState::kRecording), "recorder state enum mismatch");
static_assert(static_cast<int>(RecorderManager::PAUSED) ==
              static_cast<int>(rlcd_ui::RecorderState::kPaused), "recorder state enum mismatch");
static_assert(static_cast<int>(RecorderManager::PLAYING) ==
              static_cast<int>(rlcd_ui::RecorderState::kPlaying), "recorder state enum mismatch");

using rlcd_ui::RecorderModel;

RecorderManager::~RecorderManager() {
    stopPlayback();
    stopRecording();
}

// ===== 状态快照 =====

RecorderManager::State RecorderManager::getState() const {
    const int s = lifecycle_.state();
    // PAUSED 是派生态：录音中 + 语音会话（writer 任务维护 voice_paused_）
    if (s == RECORDING && voice_paused_.load()) {
        return PAUSED;
    }
    return static_cast<State>(s);
}

uint32_t RecorderManager::getElapsedMs() const {
    return RecorderModel::DurationMsFromDataSize(data_bytes_.load());
}

int RecorderManager::getLevel() const {
    return (lifecycle_.state() == RECORDING && !voice_paused_.load()) ? level_.load() : 0;
}

int RecorderManager::getPlayingIndex() const { return play_index_.load(); }
uint32_t RecorderManager::getPlaybackPosMs() const { return play_pos_ms_.load(); }
uint32_t RecorderManager::getPlaybackTotalMs() const { return play_total_ms_.load(); }

std::string RecorderManager::getLastMessage() const {
    std::lock_guard<std::mutex> lock(msg_mutex_);
    return message_;
}

void RecorderManager::setMessage(const std::string& message) {
    std::lock_guard<std::mutex> lock(msg_mutex_);
    message_ = message;
    ESP_LOGI(TAG, "%s", message.c_str());
}

bool RecorderManager::isSdAvailable() const {
    return SdcardManager::getInstance().isMounted();
}

// ===== 旁路 tap 回调（audio_input 任务，优先级 8：memcpy 级，禁止阻塞 IO） =====

void RecorderManager::OnAudioInput(const int16_t* data, size_t samples, int channels) {
    // 旁路自诊断模式（rec tap）：只计数不落盘（无卡验收时证明旁路链路生效）
    if (diag_active_.load(std::memory_order_relaxed)) {
        diag_frames_.fetch_add(1, std::memory_order_relaxed);
        diag_samples_.fetch_add(static_cast<uint32_t>(samples), std::memory_order_relaxed);
        int16_t dpeak = 0;
        for (size_t i = 0; i < samples; ++i) {
            const int16_t v = data[i];
            const int16_t a = (v < 0) ? static_cast<int16_t>(-static_cast<int32_t>(v)) : v;
            if (a > dpeak) {
                dpeak = a;
            }
        }
        int prev = diag_peak_.load(std::memory_order_relaxed);
        while (dpeak > prev &&
               !diag_peak_.compare_exchange_weak(prev, dpeak, std::memory_order_relaxed)) {
        }
        return;
    }

    uint8_t* ring = ring_;
    if (ring == nullptr || lifecycle_.state() != RECORDING || data == nullptr || samples == 0) {
        return;
    }

    // 声道选择：channels==2 时数据为 [mic,ref] 交错（BoxAudioCodec input_reference，
    // 偶数下标 = MIC1，探索笔记 03 §1 / 工单 27 micmap 实测定案）→ 取麦克风通道。
    // 电平 = 帧峰值 → dB 映射（-50dB..0dB → 0..100），快 attack 慢 release 平滑。
    int16_t peak = 0;
    const size_t step = (channels >= 2) ? static_cast<size_t>(channels) : 1;
    size_t mono_count = samples / step;
    if (mono_count == 0) {
        return;
    }
    for (size_t i = 0; i < mono_count; ++i) {
        const int16_t v = data[i * step];
        const int16_t a = (v < 0) ? static_cast<int16_t>(-static_cast<int32_t>(v)) : v;
        if (a > peak) {
            peak = a;
        }
    }
    int inst = 0;
    if (peak > 0) {
        const double db = 20.0 * std::log10(static_cast<double>(peak) / 32768.0);
        double scaled = (db + 50.0) * 2.0;  // -50dB→0，0dB→100
        if (scaled < 0) scaled = 0;
        if (scaled > 100) scaled = 100;
        inst = static_cast<int>(scaled);
    }
    const int prev = level_.load(std::memory_order_relaxed);
    level_.store(inst > prev ? inst : (prev * 3 + inst) / 4, std::memory_order_relaxed);

    // SPSC 写入（单生产者）：满则丢新（写盘掉速时保音频链路零阻塞，drop 计数观测）。
    // 单声道 16bit：字节数 = mono_count * 2。
    const size_t bytes = mono_count * sizeof(int16_t);
    const size_t head = ring_head_.load(std::memory_order_relaxed);
    const size_t tail = ring_tail_.load(std::memory_order_acquire);
    size_t free_bytes = kRingBytes - (head - tail);
    size_t n = std::min(bytes, free_bytes);
    if (n < bytes) {
        drop_bytes_.fetch_add(static_cast<uint32_t>(bytes - n), std::memory_order_relaxed);
        n &= ~static_cast<size_t>(1);  // 保持样本对齐（偶数字节）
    }
    if (n == 0) {
        return;
    }
    const size_t pos = head % kRingBytes;
    const size_t first = std::min(n, kRingBytes - pos);
    if (step == 1) {
        std::memcpy(ring + pos, data, first);
        if (n > first) {
            std::memcpy(ring, reinterpret_cast<const uint8_t*>(data) + first, n - first);
        }
    } else {
        // [mic,ref] 交错 → 连续 mono：分两段写入（跨 ring 回绕边界拆分）
        auto write_mono = [&](uint8_t* dst, size_t sample_off, size_t sample_cnt) {
            int16_t* d = reinterpret_cast<int16_t*>(dst);
            for (size_t i = 0; i < sample_cnt; ++i) {
                d[i] = data[(sample_off + i) * step];
            }
        };
        const size_t first_samples = first / 2;
        const size_t rest_samples = (n / 2) - first_samples;
        write_mono(ring + pos, 0, first_samples);
        if (rest_samples > 0) {
            write_mono(ring, first_samples, rest_samples);
        }
    }
    ring_head_.store(head + n, std::memory_order_release);
}

// ===== 录音：启动 =====

bool RecorderManager::startRecording(std::string* message) {
    auto fail = [&](const char* m) {
        setMessage(m);
        if (message != nullptr) *message = m;
        ESP_LOGW(TAG, "拒绝录音：%s", m);
        return false;
    };
    // 工单 65：录音/推流产品互斥——推流活跃则先自动停推流 + 屏示提示。
    // 全入口一致：串口 rec start / UI 按键（recorder_page）/ device_services
    // 桥（MCP/语音）均收口本函数（互斥单实现位）。StopMusicPlayback 任意
    // 线程安全（置停止标志 + 轮询等任务退出，阻塞上界同既有先例 ≤3s）；
    // 白噪音（pomodoro）共存不变零改动。判定 = media_exclusion_policy.h
    // 纯函数（宿主断言同源，入口矩阵单点定义）。
    {
        auto& app_excl = Application::GetInstance();
        const rlcd_media::MediaExclActivity act{false, app_excl.IsMusicPlaying(), false};
        if (rlcd_media::MediaExclusionCheck(rlcd_media::kMediaExclStartRecording, act) ==
            rlcd_media::kMediaExclStopStreamFirst) {
            ESP_LOGW(TAG, "录音/推流互斥：推流播放中，自动停止推流后启动录音");
            // fail-safe（工单 65）：停推流限时 5s——弱网下推流收尾可被组件
            // 阻塞 recv 挂起（真机复测实证）。超时则放弃本次录音启动（拒绝
            // 文案入 message），**不允许推流×录音共存窗**（内存包络优先 =
            // 本票根因）；推流僵尸由其收尾迟到自清理。
            if (!app_excl.StopMusicPlayback(true, 5000)) {
                return fail("AI 推流停止超时（网络慢），请稍后再试录音");
            }
            auto* display_excl = Board::GetInstance().GetDisplay();
            if (display_excl != nullptr) {
                display_excl->SetChatMessage(
                    "system", "录音已开始：AI 推流播放已自动停止（录音与推流不可同时使用）");
            }
        }
    }

    // 便宜前置读（锁外，只为尽早给出拒绝文案；权威 busy 判定在启动窗口锁内）
    const int s = lifecycle_.state();
    if (s == RECORDING) return fail("正在录音中");
    if (s == PLAYING) return fail("播放中，请先停止播放");
    if (diag_active_.load()) return fail("旁路自诊断运行中（rec tap），稍后再试");

    // ---- 启动窗口（工单 62 / 审计 D-03）：busy 权威复查 + 守卫链 + 资源构建
    // + 状态提交 + 句柄写入全部在 lifecycle_ 同一临界区——启动先取得旧任务
    // 所有权（TryStart 要求句柄已归还，即旧 writer/playback 收尾完成），并发
    // 入口重入被互斥拒绝，窗口内替换成员/句柄干扰从结构上不可能。----
    std::unique_lock<std::mutex> lk = lifecycle_.TryStart();
    if (!lk.owns_lock()) {
        return fail(lifecycle_.state() == PLAYING ? "播放中，请先停止播放" : "正在录音中");
    }
    if (diag_active_.load()) return fail("旁路自诊断运行中（rec tap），稍后再试");
    // 守卫链（与 MockRecorder 同序）：无卡 → 空间 → 序号 → 内存
    if (!SdcardManager::getInstance().isMounted()) {
        return fail("无 SD 卡，无法录音");
    }
    uint64_t free_bytes = 0;
    if (esp_vfs_fat_info("/sdcard", nullptr, &free_bytes) != ESP_OK) {
        return fail("读取 SD 卡空间失败");
    }
    if (!RecorderModel::HasSpace(free_bytes)) {
        return fail("存储空间不足（<2MB），无法录音");
    }
    mkdir(kRecordDir, 0777);  // 已存在时失败无妨

    // 序号：扫目录取最大 +1（RecorderModel 契约实现，宿主可测；锁内计算——
    // 并发会话不得拿到同名序号）
    std::vector<std::string> names;
    for (const auto& path : SdcardManager::getInstance().listFiles(kRecordDir, ".wav")) {
        const size_t slash = path.find_last_of('/');
        names.push_back(slash == std::string::npos ? path : path.substr(slash + 1));
    }
    const int index = RecorderModel::NextFileIndex(names);
    if (index < 0) {
        return fail("录音序号已满（rec_9999）");
    }

    // PSRAM 环形缓冲（工单 16 内存红线：录音缓冲必须 PSRAM，不占内部 SRAM）
    ring_ = static_cast<uint8_t*>(
        heap_caps_malloc(kRingBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (ring_ == nullptr) {
        return fail("内存不足（PSRAM 环形缓冲申请失败）");
    }
    ring_head_.store(0);
    ring_tail_.store(0);
    drop_bytes_.store(0);
    data_bytes_.store(0);
    level_.store(0);
    space_check_accum_ = 0;
    stop_requested_.store(false);
    voice_paused_.store(false);

    rec_name_ = RecorderModel::FormatFileName(index);
    rec_path_ = std::string(kRecordDir) + "/" + rec_name_;
    // 工单 51（审计 D-04）：录音写盘期持 SD I/O 租约，与重挂载互斥——
    // 重挂载进行中拒绝开始录音（旧实现 remount 可在录音 fwrite 中途卸载 FS）
    rec_lease_ = std::make_unique<SdcardManager::IoLease>();
    if (!rec_lease_->ok()) {
        rec_lease_.reset();
        heap_caps_free(ring_);
        ring_ = nullptr;
        return fail("SD 卡重挂载进行中，请稍后再录");
    }
    rec_file_ = std::fopen(rec_path_.c_str(), "wb");
    if (rec_file_ == nullptr) {
        rec_lease_.reset();
        heap_caps_free(ring_);
        ring_ = nullptr;
        return fail("创建录音文件失败");
    }
    // 44 字节占位头（收尾回填实际大小；断电残留文件头为 0 数据段，播放器安全跳过）
    const std::string head = RecorderModel::BuildWavHeader(0);
    if (std::fwrite(head.data(), 1, head.size(), rec_file_) != head.size()) {
        std::fclose(rec_file_);
        rec_file_ = nullptr;
        rec_lease_.reset();
        std::remove(rec_path_.c_str());
        heap_caps_free(ring_);
        ring_ = nullptr;
        return fail("写 SD 卡失败（WAV 头）");
    }

    // 注册旁路 tap（audio_input 任务只读复制，唤醒词/处理器供给不变）
    Application::GetInstance().GetAudioService().SetInputTap(
        [this](const std::vector<int16_t>& data, int channels) {
            OnAudioInput(data.data(), data.size(), channels);
        });

    TaskHandle_t writer = nullptr;
    if (xTaskCreatePinnedToCoreWithCaps(WriterTask, "rec_writer", kWriterStackBytes, this, 3,
                                        &writer, 0,
                                        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        // 回滚（状态尚未提交——资源即建即还，无窗口残留；tap 先注销再清 ring，
        // 顺序契约 = FinalizeInTask 同款）
        Application::GetInstance().GetAudioService().SetInputTap(nullptr);
        std::fclose(rec_file_);
        rec_file_ = nullptr;
        rec_lease_.reset();  // 工单 51：任务未起，租约即还
        std::remove(rec_path_.c_str());
        heap_caps_free(ring_);
        ring_ = nullptr;
        // 失败不静默（工单 38 模式）：记录水位供取证（PSRAM 栈失败 = PSRAM 耗尽级）
        ESP_LOGW(TAG, "录音任务创建失败: stack=%uB(PSRAM) internal free=%uB psram free=%uB",
                 static_cast<unsigned>(kWriterStackBytes),
                 static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
                 static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)));
        return fail("录音任务创建失败");
    }
    // 状态+句柄同锁落定（新任务若在提交前抢跑收尾，其 FinalizeInTask 会阻塞
    // 在本锁上，直到句柄写入后才执行所有权比对——早退路径同样窗口安全）
    lifecycle_.CommitStart(lk, RECORDING, writer);
    lk.unlock();

    const std::string ok = "开始录音 " + rec_name_;
    setMessage(ok);
    if (message != nullptr) *message = ok;
    // nano newlib（CONFIG_LIBC_NEWLIB_NANO_FORMAT=y）不支持 %ll*：原样输出 "ld"
    // 且不消费参数致后续 varargs 错位（工单 40 查明）——统一 %lu + 强转。
    ESP_LOGI(TAG, "录音开始：%s（free=%luKB）", rec_path_.c_str(),
             static_cast<unsigned long>(free_bytes / 1024));
    return true;
}

// ===== 录音：停止（同步等待 writer 收尾，对位 PomodoroManager::stopWhiteNoise 模式） =====

void RecorderManager::stopRecording() {
    if (lifecycle_.state() != RECORDING) {
        return;  // 幂等：未录音无操作
    }
    stop_requested_.store(true);
    // 等待 writer 收尾（句柄归还 = FinalizeInTask 同锁完成，工单 62 / D-03：
    // 句柄非空即旧任务未完全退出，绝不与状态提交脱节）
    int waited = 0;
    while (lifecycle_.handle() != nullptr && waited < 150) {  // 上界 3s
        vTaskDelay(pdMS_TO_TICKS(20));
        ++waited;
    }
    if (lifecycle_.handle() != nullptr) {
        ESP_LOGE(TAG, "writer 任务退出超时（3s），放弃等待");
    }
}

// ===== writer 任务：drain 环形缓冲 → fwrite → 守卫判定 → 收尾 =====

void RecorderManager::WriterTask(void* arg) {
    auto* self = static_cast<RecorderManager*>(arg);
    auto& app = Application::GetInstance();
    uint8_t* chunk =
        static_cast<uint8_t*>(heap_caps_malloc(kDrainChunk, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (chunk == nullptr) {
        // 收尾（含句柄归还）全部在 FinalizeInTask 临界区内（工单 62 / D-03）
        self->FinalizeInTask("内存不足，录音已保存", true);
        vTaskDeleteWithCaps(nullptr);  // 工单 37/38：WithCaps 创建须配对删除
        return;
    }

    ESP_LOGI(TAG, "writer 任务启动");
    while (true) {
        // 对话暂停策略（工单 16 决策）：语音会话期间丢弃旁路数据（走时冻结），
        // 回 idle 自动续录。数据仍进 ring（tap 不感知暂停），drain 后不写盘。
        const DeviceState ds = app.GetDeviceState();
        const bool in_voice = (ds == kDeviceStateConnecting || ds == kDeviceStateListening ||
                               ds == kDeviceStateSpeaking);
        self->voice_paused_.store(in_voice);

        // drain（单消费者）
        const size_t head = self->ring_head_.load(std::memory_order_acquire);
        size_t tail = self->ring_tail_.load(std::memory_order_relaxed);
        size_t avail = head - tail;
        bool write_error = false;
        while (avail > 0) {
            const size_t n = std::min(avail, kDrainChunk);
            const size_t pos = tail % kRingBytes;
            const size_t first = std::min(n, kRingBytes - pos);
            std::memcpy(chunk, self->ring_ + pos, first);
            if (n > first) {
                std::memcpy(chunk + first, self->ring_, n - first);
            }
            self->ring_tail_.store(tail + n, std::memory_order_release);
            tail += n;
            avail -= n;
            if (!in_voice) {
                if (std::fwrite(chunk, 1, n, self->rec_file_) != n) {
                    write_error = true;
                    break;
                }
                self->data_bytes_.fetch_add(static_cast<uint32_t>(n));
                self->space_check_accum_ += static_cast<uint32_t>(n);
            }
        }
        if (write_error) {
            ESP_LOGE(TAG, "写 SD 卡失败，提前收尾");
            self->FinalizeInTask("写卡失败，录音已提前保存", true);
            break;
        }

        // 10 分钟上限：强制收尾保存（工单验收）
        if (RecorderModel::ReachedTimeCap(self->getElapsedMs())) {
            self->FinalizeInTask(("已到 10 分钟上限，自动保存 " + self->rec_name_).c_str(), false);
            break;
        }
        // 录音途中空间耗尽守卫：每落盘 ~10s 数据复查一次（f_getfree 轻量）
        if (self->space_check_accum_ >= kSpaceCheckBytes) {
            self->space_check_accum_ = 0;
            uint64_t free_bytes = 0;
            if (esp_vfs_fat_info("/sdcard", nullptr, &free_bytes) == ESP_OK) {
                if (!RecorderModel::HasSpace(free_bytes)) {
                    self->FinalizeInTask("存储空间不足，已自动保存", true);
                    break;
                }
            }
        }
        if (self->stop_requested_.load()) {
            // 手动停止：再 drain 一轮尾部数据（上面 while 已 drain 到空；tap 与
            // stop 并发时可能又进了少量数据，补一次）后正常收尾
            const size_t head2 = self->ring_head_.load(std::memory_order_acquire);
            size_t tail2 = self->ring_tail_.load(std::memory_order_relaxed);
            while (head2 - tail2 > 0) {
                const size_t n = std::min(head2 - tail2, kDrainChunk);
                const size_t pos = tail2 % kRingBytes;
                const size_t first = std::min(n, kRingBytes - pos);
                std::memcpy(chunk, self->ring_ + pos, first);
                if (n > first) {
                    std::memcpy(chunk + first, self->ring_, n - first);
                }
                self->ring_tail_.store(tail2 + n, std::memory_order_release);
                tail2 += n;
                if (!self->voice_paused_.load() &&
                    std::fwrite(chunk, 1, n, self->rec_file_) == n) {
                    self->data_bytes_.fetch_add(static_cast<uint32_t>(n));
                }
            }
            const uint32_t secs = self->getElapsedMs() / 1000;
            const std::string msg = "已保存 " + self->rec_name_ + "（" +
                                    RecorderModel::FormatDuration(secs) + "）";
            self->FinalizeInTask(msg.c_str(), false);
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(50));
    }

    heap_caps_free(chunk);
    // 工单 62 / 审计 D-03：句柄归还后不再读本对象成员（data/drop 取证日志已移入
    // FinalizeInTask 临界区——旧实现在此处读 self-> 计数器并与清句柄分离，
    // 构成"先 IDLE 后清句柄"的窗口尾段）
    vTaskDeleteWithCaps(nullptr);  // 工单 37/38：PSRAM 栈任务配对删除
}

// writer 任务侧收尾：回填 WAV 头 → fclose → 注销 tap → 释放 ring → IDLE。
// 顺序契约：先注销 tap（返回后保证无新回调）再释放 ring（tap 捕获 this 读 ring_）。
// 工单 62 / 审计 D-03：资源取走与状态提交（IDLE）+ 句柄归还全部在 lifecycle_
// 同一临界区——启动窗口（TryStart）绝不会再观察到"已 IDLE 但句柄/成员仍被
// 旧任务占用"的中间态；所有权比对（own = 当前任务句柄）保证陈旧收尾不清新句柄。
void RecorderManager::FinalizeInTask(const char* result_message, bool error) {
    const bool empty_recording = (data_bytes_.load() == 0);
    std::string final_message;
    {
        std::unique_lock<std::mutex> lk = lifecycle_.Lock();
        if (rec_file_ != nullptr) {
            const std::string head = RecorderModel::BuildWavHeader(data_bytes_.load());
            if (std::fseek(rec_file_, 0, SEEK_SET) == 0) {
                std::fwrite(head.data(), 1, head.size(), rec_file_);
            }
            std::fclose(rec_file_);
            rec_file_ = nullptr;
            rec_lease_.reset();  // 工单 51：文件关闭即还租约（remount 解除阻塞）
            if (empty_recording) {
                std::remove(rec_path_.c_str());  // 零数据文件不保留（如启动即停/全程暂停）
            }
        }
        Application::GetInstance().GetAudioService().SetInputTap(nullptr);
        if (ring_ != nullptr) {
            heap_caps_free(ring_);
            ring_ = nullptr;
        }
        lifecycle_.FinalizeLocked(lk, xTaskGetCurrentTaskHandle());
        voice_paused_.store(false);
        level_.store(0);
        // data/drop 取证日志（自旧 WriterTask 尾段移入——句柄归还后不再读成员）
        ESP_LOGI(TAG, "writer 收尾（data=%uB drop=%uB）",
                 static_cast<unsigned>(data_bytes_.load()),
                 static_cast<unsigned>(drop_bytes_.load()));
        final_message = empty_recording ? "录音过短，未保存" : result_message;
    }
    if (error) {
        ESP_LOGW(TAG, "%s", result_message);
    }
    setMessage(final_message);
}

// ===== 列表 / 删除 =====

std::vector<rlcd_ui::RecordingEntry> RecorderManager::listRecordings() {
    std::vector<rlcd_ui::RecordingEntry> entries;
    if (!SdcardManager::getInstance().isMounted()) {
        return entries;
    }
    auto paths = SdcardManager::getInstance().listFiles(kRecordDir, ".wav");
    std::sort(paths.begin(), paths.end());  // rec_NNNN 数字序 = 字典序（readdir 无序，必须排）
    for (const auto& path : paths) {
        struct stat st;
        if (stat(path.c_str(), &st) != 0 ||
            st.st_size < static_cast<off_t>(RecorderModel::kWavHeaderSize)) {
            continue;  // 坏文件/残留占位跳过
        }
        rlcd_ui::RecordingEntry e;
        const size_t slash = path.find_last_of('/');
        e.name = (slash == std::string::npos) ? path : path.substr(slash + 1);
        e.size_bytes = static_cast<uint32_t>(st.st_size);
        e.duration_seconds = RecorderModel::DurationMsFromDataSize(
            e.size_bytes - RecorderModel::kWavHeaderSize) / 1000;
        entries.push_back(std::move(e));
    }
    return entries;
}

bool RecorderManager::deleteRecording(size_t index) {
    if (lifecycle_.state() == PLAYING && play_index_.load() == static_cast<int>(index)) {
        setMessage("播放中，不可删除");
        return false;
    }
    const auto entries = listRecordings();
    if (index >= entries.size()) {
        setMessage("删除失败：无效序号");
        return false;
    }
    const std::string path = std::string(kRecordDir) + "/" + entries[index].name;
    if (std::remove(path.c_str()) != 0) {
        setMessage("删除失败：" + entries[index].name);
        return false;
    }
    setMessage("已删除 " + entries[index].name);
    return true;
}

// ===== 回放 =====

bool RecorderManager::playRecording(size_t index, std::string* message) {
    auto fail = [&](const char* m) {
        setMessage(m);
        if (message != nullptr) *message = m;
        return false;
    };
    // 便宜前置读（锁外文案分流；权威 busy 判定在启动窗口锁内）
    const int s = lifecycle_.state();
    if (s == RECORDING) return fail("录音中，无法播放");
    if (s == PLAYING) return fail("已在播放中");
    if (!SdcardManager::getInstance().isMounted()) return fail("无 SD 卡，无法播放");
    const auto entries = listRecordings();
    if (index >= entries.size()) return fail("播放失败：无效序号");

    // ---- 启动窗口（工单 62 / 审计 D-03）：与 startRecording 同款同锁纪律；
    // 进度成员写入 + 状态提交 + 句柄写入一个临界区（旧实现先 store(PLAYING)
    // 后建任务、失败再 store(IDLE)，play_task_ 与状态脱节）----
    std::unique_lock<std::mutex> lk = lifecycle_.TryStart();
    if (!lk.owns_lock()) {
        return fail(lifecycle_.state() == RECORDING ? "录音中，无法播放" : "已在播放中");
    }

    play_index_.store(static_cast<int>(index));
    play_pos_ms_.store(0);
    play_total_ms_.store(entries[index].duration_seconds * 1000);
    play_stop_.store(false);

    // 路径经堆传递给播放任务（PlaybackTask 自行 listRecordings 对齐下标）
    auto* path = new std::string(std::string(kRecordDir) + "/" + entries[index].name);
    // 工单 37 缺陷 2 修复：任务栈落 PSRAM（WithCaps，工单 38 music_player 同款
    // 模式）——内部堆稳态碎片化（largest 实测低至 3456B）令任何内部栈方案在
    // 内存洼地窗不可靠；PSRAM 栈（6.9MB 空闲）彻底移出该失败类。
    TaskHandle_t player = nullptr;
    if (xTaskCreatePinnedToCoreWithCaps(PlaybackTask, "rec_play", kPlaybackStackBytes, path, 2,
                                        &player, 0,
                                        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        // 失败不静默（工单 38 模式）：PSRAM 栈失败 = PSRAM 耗尽级，记录双侧水位
        ESP_LOGW(TAG, "播放任务创建失败: stack=%uB(PSRAM) internal free=%uB largest=%uB psram=%uB",
                 static_cast<unsigned>(kPlaybackStackBytes),
                 static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
                 static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)),
                 static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)));
        delete path;
        // 回滚：状态未提交（仍 idle），只清进度残留（工单 37：否则空闲态
        // status 仍显示"播放#0 00:00/MM:SS"）
        play_index_.store(-1);
        play_pos_ms_.store(0);
        play_total_ms_.store(0);
        return fail("播放任务创建失败");
    }
    lifecycle_.CommitStart(lk, PLAYING, player);  // 状态+句柄同锁落定
    lk.unlock();
    const std::string ok = "播放 " + entries[index].name;
    ESP_LOGI(TAG, "播放启动: %s (internal free=%uB largest=%uB)", entries[index].name.c_str(),
             static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
             static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)));
    setMessage(ok);
    if (message != nullptr) *message = ok;
    return true;
}

void RecorderManager::stopPlayback() {
    if (lifecycle_.state() != PLAYING) {
        return;
    }
    play_stop_.store(true);
    // 等待 playback 任务收尾（句柄归还 = 临界区内完成，工单 62 / D-03）
    int waited = 0;
    while (lifecycle_.handle() != nullptr && waited < 100) {  // 上界 2s
        vTaskDelay(pdMS_TO_TICKS(20));
        ++waited;
    }
}

// ===== 旁路自诊断（rec tap；无卡真机验收入口，见头文件注释） =====

bool RecorderManager::startDiagCapture(int seconds, std::string* message) {
    auto fail = [&](const char* m) {
        setMessage(m);
        if (message != nullptr) *message = m;
        return false;
    };
    if (seconds < 1) seconds = 1;
    if (seconds > 60) seconds = 60;

    // 工单 62 / 审计 D-03：状态判定 + diag 置位 + tap 注册放进 lifecycle_
    // 临界区——与 startRecording 的锁内 diag 复查互斥（旧实现两处判定皆无锁，
    // 并发启动可互相顶掉 tap 槽位）。诊断不占句柄槽（无跟踪任务句柄）。
    {
        std::unique_lock<std::mutex> lk = lifecycle_.Lock();
        if (lifecycle_.state() != IDLE) return fail("录音/播放中，旁路自诊断不可用");
        if (diag_active_.load()) return fail("自诊断已在运行");

        diag_frames_.store(0);
        diag_samples_.store(0);
        diag_peak_.store(0);
        diag_seconds_.store(seconds);
        diag_active_.store(true);
        // 与录音完全相同的注册路径（同一 tap 槽位；诊断期间禁止 startRecording，
        // 由 state 守卫 + diag_active 双重拦截）
        Application::GetInstance().GetAudioService().SetInputTap(
            [this](const std::vector<int16_t>& data, int channels) {
                OnAudioInput(data.data(), data.size(), channels);
            });
    }
    if (xTaskCreate(DiagTask, "rec_diag", 3072, this, 2, nullptr) != pdPASS) {
        Application::GetInstance().GetAudioService().SetInputTap(nullptr);
        diag_active_.store(false);
        return fail("自诊断任务创建失败");
    }
    const std::string ok = "旁路自诊断已启动（" + std::to_string(seconds) +
                           "s，日志前缀 [RECTAP]；期间可 voicetrig 验证会话链路）";
    setMessage(ok);
    if (message != nullptr) *message = ok;
    return true;
}

void RecorderManager::DiagTask(void* arg) {
    auto* self = static_cast<RecorderManager*>(arg);
    const int seconds = self->diag_seconds_.load();
    ESP_LOGI(TAG, "[RECTAP] start seconds=%d（旁路=纯观察者，唤醒词/处理器供给不变）", seconds);
    for (int t = 1; t <= seconds; ++t) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        ESP_LOGI(TAG, "[RECTAP] t=%ds frames=%u samples=%u peak=%d",
                 t, static_cast<unsigned>(self->diag_frames_.load()),
                 static_cast<unsigned>(self->diag_samples_.load()),
                 self->diag_peak_.load());
    }
    // 注销 tap（返回后无新回调）→ 关诊断 → SUMMARY
    Application::GetInstance().GetAudioService().SetInputTap(nullptr);
    self->diag_active_.store(false);
    const uint32_t samples = self->diag_samples_.load();
    ESP_LOGI(TAG, "[RECTAP] SUMMARY frames=%u samples=%u (%.1fs @16k) peak=%d —— "
                  "旁路取数生效，audio_input 链路无阻塞",
             static_cast<unsigned>(self->diag_frames_.load()),
             static_cast<unsigned>(samples),
             static_cast<double>(samples) / 16000.0,
             self->diag_peak_.load());
    vTaskDelete(nullptr);
}

// 播放任务：WAV PCM → 声道/采样率转换 → codec->OutputData。
// 与番茄钟白噪音同模式（pomodoro_manager.cc WhiteNoiseTask 先例）：
// 语音会话让路暂停 + SetExternalPlaybackActive 防省电定时器关输出。
void RecorderManager::PlaybackTask(void* arg) {
    // v1.5 缺陷 #5：vTaskDeleteWithCaps(nullptr) 不返栈，必须先用内层作用域析构
    // path / pcm / out / resampled / rate_cvt / sd_lease，消除每次回放泄漏 3.2KB+。
    {
        std::unique_ptr<std::string> path(static_cast<std::string*>(arg));
        auto& app = Application::GetInstance();
        auto& audio_svc = app.GetAudioService();
        auto* codec = Board::GetInstance().GetAudioCodec();
        auto* self = &RecorderManager::getInstance();

        // 工单 51（审计 D-04）：回放期持 SD I/O 租约（与重挂载互斥）。
        std::unique_ptr<SdcardManager::IoLease> sd_lease =
            std::make_unique<SdcardManager::IoLease>();
        if (!sd_lease->ok()) {
            sd_lease.reset();
            {
                // 工单 62 / 审计 D-03：状态提交 + 句柄归还同锁（进度成员同临界区清理）
                std::unique_lock<std::mutex> lk = self->lifecycle_.Lock();
                self->lifecycle_.FinalizeLocked(lk, xTaskGetCurrentTaskHandle());
                self->play_index_.store(-1);
            }
            self->setMessage("SD 卡重挂载进行中，请稍后再播");
            goto exit_task;
        }

        FILE* fp = std::fopen(path->c_str(), "rb");
        if (fp == nullptr) {
            sd_lease.reset();
            {
                std::unique_lock<std::mutex> lk = self->lifecycle_.Lock();
                self->lifecycle_.FinalizeLocked(lk, xTaskGetCurrentTaskHandle());
                self->play_index_.store(-1);
            }
            self->setMessage(std::string("打开文件失败：") + *path);
            goto exit_task;
        }
        char head[RecorderModel::kWavHeaderSize];
        const auto info = (std::fread(head, 1, sizeof(head), fp) == sizeof(head))
                              ? RecorderModel::ParseWavHeader(head, sizeof(head))
                              : RecorderModel::WavHeaderInfo{};
        if (!info.valid || info.bits_per_sample != 16 || info.channels < 1 || info.channels > 2) {
            std::fclose(fp);
            sd_lease.reset();  // 工单 51：文件关闭即还租约
            {
                std::unique_lock<std::mutex> lk = self->lifecycle_.Lock();
                self->lifecycle_.FinalizeLocked(lk, xTaskGetCurrentTaskHandle());
                self->play_index_.store(-1);
            }
            self->setMessage("文件格式不支持（需 16bit PCM WAV）");
            goto exit_task;
        }

        // 工单 34②：重采样器 RAII（任务级一次 open，原"创建失败降级直出"语义保留）
        rlcd_media::PcmRateConverter rate_cvt;
        if (static_cast<int>(info.sample_rate) != codec->output_sample_rate()) {
            // channel = codec 输出声道数：重采样发生在声道转换之后（pomodoro 白噪音同款顺序）
            if (!rate_cvt.Ensure(static_cast<int>(info.sample_rate), codec->output_sample_rate(),
                                 codec->output_channels())) {
                // 降级：不重采样直接输出（音调偏差好过无声）
                ESP_LOGW(TAG, "重采样器创建失败，按原采样率输出");
            }
        }

        // 工单 34②：让路输出门（原 output_enabled_here 标志；Acquire = 原任务开头
        // SetActive(true) + 未开则开 + 置位 true 的逐调用等价体）
        // 工单 62 / 审计 D-02：持有位改共享输出租约（三站点同一注册表，最后释放
        // 者才停 codec + 清 external——回放结束不踩白噪音/音乐活跃源）
        rlcd_media::PlaybackOutputGate gate(rlcd_media::SharedOutputLease(audio_svc, *codec));
        gate.Acquire();

        constexpr size_t kSamplesPerRead = 1600;  // 100ms @16kHz
        std::vector<int16_t> pcm(kSamplesPerRead * info.channels);
        std::vector<int16_t> out;
        std::vector<int16_t> ch_buf;
        std::vector<int16_t> resampled;
        uint32_t remaining = info.data_size;

        while (!self->play_stop_.load() && remaining > 0) {
            // 语音会话让路（pomodoro 白噪音互斥策略同款）：让出 I2S 输出，轮询等待
            //（工单 34②：谓词收敛 rlcd_media::InVoiceSession，判定集合逐字一致）
            const DeviceState ds = app.GetDeviceState();
            const bool in_voice = rlcd_media::InVoiceSession(ds);
            if (in_voice) {
                gate.Release();
                vTaskDelay(pdMS_TO_TICKS(120));
                continue;
            }
            gate.AcquireIfOff();

            const size_t want_samples = std::min<size_t>(
                kSamplesPerRead * info.channels,
                (remaining / sizeof(int16_t)) / info.channels * info.channels);
            const size_t got = std::fread(pcm.data(), sizeof(int16_t), want_samples, fp);
            if (got == 0) {
                break;  // EOF/读错
            }
            remaining -= static_cast<uint32_t>(got * sizeof(int16_t));
            self->play_pos_ms_.store(
                self->play_pos_ms_.load() +
                static_cast<uint32_t>(got / info.channels * 1000 / info.sample_rate));

            out.assign(pcm.begin(), pcm.begin() + got);
            // 工单 70 + v1.5 缺陷 #3：回放侧纯软件数字增益（12.0x / +21.58 dB）+ C¹ 软拐点限幅；
            // 落在声道转换与重采样之前（ceiling=30500 预留重采样滤波器防过冲余量），
            // ES7210 硬件 mic PGA 与 SD 卡原始 WAV 保持原样不动。
            rlcd_media::ApplyPlaybackGain(out.data(), out.size());
            // 声道转换（文件 mono → codec stereo 时复制；stereo → mono 时混音）
            const int codec_channels = codec->output_channels();
            if (static_cast<int>(info.channels) == 2 && codec_channels == 1) {
                rlcd_media::StereoToMono(out, ch_buf);
                out.swap(ch_buf);
            } else if (static_cast<int>(info.channels) == 1 && codec_channels == 2) {
                rlcd_media::MonoToStereo(out, ch_buf);
                out.swap(ch_buf);
            }
            // 重采样到 codec 输出率（16k → 24k；v1.5 缺陷 #5：EOF 残帧先零填充到
            // kSamplesPerRead 满块再重采样，随后按比例裁回真实长度，既彻底规避
            // esp_audio_effects v1.2.1 缩块越界，又保持尾段滤波器连续无咔哒声）。
            if (rate_cvt.ready() && !out.empty()) {
                const uint32_t valid_frames =
                    static_cast<uint32_t>(out.size() / static_cast<size_t>(codec_channels));
                uint32_t padded_frames = valid_frames;
                if (valid_frames < kSamplesPerRead) {
                    padded_frames = static_cast<uint32_t>(kSamplesPerRead);
                    out.resize(static_cast<size_t>(padded_frames) *
                               static_cast<size_t>(codec_channels),
                               0);
                }
                const uint32_t max_out = rate_cvt.MaxOutSamples(padded_frames);
                resampled.resize(static_cast<size_t>(max_out) *
                                 static_cast<size_t>(codec_channels));
                const uint32_t actual =
                    rate_cvt.Process(out.data(), padded_frames, resampled.data(), max_out);
                const uint32_t trimmed = rlcd_media::TrimPaddedResampleOutput(
                    actual, valid_frames, padded_frames);
                resampled.resize(static_cast<size_t>(trimmed) *
                                 static_cast<size_t>(codec_channels));
                out.swap(resampled);
            }
            if (!out.empty()) {
                codec->OutputData(out);
            }
        }

        std::fclose(fp);
        sd_lease.reset();      // 工单 51：文件关闭即还租约
        rate_cvt.Close();      // 显式关闭
        gate.ReleaseForced();  // 形态 F：租约归还（最后释放者停 codec + 清 external）
        const bool stopped = self->play_stop_.load();
        {
            // 工单 62 / 审计 D-03：IDLE 提交 + 进度清零 + 句柄归还同锁
            std::unique_lock<std::mutex> lk = self->lifecycle_.Lock();
            self->lifecycle_.FinalizeLocked(lk, xTaskGetCurrentTaskHandle());
            self->play_index_.store(-1);
            self->play_total_ms_.store(0);
            self->play_pos_ms_.store(0);
        }
        self->setMessage(stopped ? "已停止播放" : "播放结束");
        // 工单 37 取证（常设）：栈余量 = uxTaskGetStackHighWaterMark（历史最小剩余
        // 字节），回放路径栈需求的实测观测点。
        ESP_LOGI(TAG, "播放任务退出（stopped=%d 栈余量=%uB）", static_cast<int>(stopped),
                 static_cast<unsigned>(uxTaskGetStackHighWaterMark(nullptr)));
    }
exit_task:
    vTaskDeleteWithCaps(nullptr);  // 工单 37/38：PSRAM 栈任务配对删除
}
