#ifndef __RECORDER_MANAGER_H__
#define __RECORDER_MANAGER_H__

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "sdcard_manager.h"             // SD I/O 租约（工单 51：录音期与重挂载互斥）
#include "lifecycle_handoff.h"          // 工单 62 / 审计 D-03：状态提交+句柄归还同锁 seam
#include "ui/apps/recorder_model.h"  // WAV 头/序号/守卫/格式化（宿主可测纯逻辑，契约唯一实现）

// 录音机业务内核（工单 16，单例；对位 PomodoroManager 的角色）。
//
// 采集 = AudioService 麦克风旁路 tap（audio_service.h SetInputTap，与
// CONFIG_USE_AUDIO_DEBUGGER 同一观测点模式）：tap 在 audio_input 任务里把
// 16kHz PCM 复制进本 manager 的 PSRAM 环形缓冲（SPSC，memcpy 级），写盘在
// 独立低优先级任务——不抢占 I2S 读、不阻塞音频链路，唤醒词/AFE 处理器数据
// 供给完全不变（工单 16 硬验收：录音全程"你好小智"仍可唤醒）。
// **绝不另开 codec->InputData 读任务**（会与 AudioInputTask 抢 I2S，探索笔记 03 §6）。
//
// 落盘 = /sdcard/record/rec_NNNN.wav（RIFF/WAV PCM 16k/16bit/mono，44 字节头
// 占位开写、收尾回填实际大小）。守卫：SD 未挂载/空间 <2MB/序号满员拒录；
// 单条 10 分钟强制收尾保存；写盘失败/中途空间耗尽自动收尾（优雅降级）。
//
// 录音中进入 AI 对话的策略（工单 16 决策 = 暂停而非拒绝；唤醒词是硬验收，
// 对话不可能也不应被拒）：设备态非 idle（Connecting/Listening/Speaking）期间
// 丢弃旁路数据不落盘（走时冻结），回 idle 自动续录——文件仍是连续合法 WAV。
//
// 回放 = 独立任务读 WAV PCM → esp_ae_rate_cvt 重采样到 codec 输出率 →
// codec->OutputData（与番茄钟白噪音同模式，不走 AudioService 播放队列）；
// 语音会话期间让路暂停（pomodoro_manager.cc 互斥策略同款先例）；
// 播放期间 SetExternalPlaybackActive(true) 防省电定时器关输出。
// 与工单 15 音乐 App 的互不干扰：两侧都只在语音态让路 + OutputData 内部
// data_if_mutex_ 串行化 I2S 写，本页 OnLeave 即停回放，不长期占总线。
//
// 线程模型：
// - 命令入口（start/stop/list/delete/play，UI 线程或串口任务）；
// - tap 回调（audio_input 任务，优先级 8）：只做环形缓冲写入 + 电平计算；
// - writer 任务（优先级 3）：drain → fwrite → 守卫判定 → 收尾；
// - playback 任务（优先级 2）：读文件 → 重采样 → OutputData。
// stopRecording 同步等待 writer 任务退出（对位 PomodoroManager::stop 的
// stopWhiteNoise 等待模式，上界 ~3s），返回后文件已收尾、状态已 IDLE。
class RecorderManager {
public:
    // 数值与 rlcd_ui::RecorderState 逐一对齐（device_services 桥接 static_cast，
    // 两侧均有静态断言）
    enum State : uint8_t {
        IDLE = 0,
        RECORDING = 1,
        PAUSED = 2,   // 派生态：RECORDING + 语音会话中（getState 合成，不单独存储）
        PLAYING = 3,
    };

    static RecorderManager& getInstance() {
        static RecorderManager instance;
        return instance;
    }

    // ===== 录音 =====
    // 守卫链：未挂载 → 空间 <2MB → 忙碌 → 序号满员 → 内存不足；拒绝原因收 message
    bool startRecording(std::string* message);
    // 停止并收尾保存（幂等；未录音时无操作）。同步等待 writer 任务退出（<=3s）。
    void stopRecording();

    // ===== 列表 / 删除 =====
    std::vector<rlcd_ui::RecordingEntry> listRecordings();  // 文件名升序（含 IO，低频调用）
    bool deleteRecording(size_t index);                     // 按 listRecordings() 下标

    // ===== 回放 =====
    bool playRecording(size_t index, std::string* message);
    void stopPlayback();

    // ===== 旁路自诊断（工单 16 无卡真机验收入口，串口 rec tap） =====
    // 注册与录音完全相同的 tap（RecorderManager::OnAudioInput）但不落盘：
    // 每秒一行 [RECTAP] 日志（帧数/样本数/峰值），结束打 SUMMARY。用于在
    // 无 SD 卡时证明旁路取数生效且 audio_input 任务不被阻塞——期间可并行
    // voicetrig/唤醒验证会话链路完好（旁路是纯观察者，不抢占数据供给）。
    bool startDiagCapture(int seconds, std::string* message);

    // ===== 状态快照（UI 桥接读；全部原子/互斥，任意线程可调、永不阻塞） =====
    State getState() const;              // RECORDING + 语音会话中 → PAUSED
    uint32_t getElapsedMs() const;       // 录音已落盘时长（暂停期间冻结）
    int getLevel() const;                // 麦克风电平 0..100（仅录音态有意义）
    int getPlayingIndex() const;
    uint32_t getPlaybackPosMs() const;
    uint32_t getPlaybackTotalMs() const;
    std::string getLastMessage() const;
    bool isSdAvailable() const;
    uint32_t getDropBytes() const { return drop_bytes_.load(); }  // ring 溢出丢弃（观测）

    // AudioService 旁路 tap 回调（audio_input 任务线程；16kHz PCM，
    // channels==2 时 [mic,ref] 交错，取偶数下标 = 麦克风通道）
    void OnAudioInput(const int16_t* data, size_t samples, int channels);

private:
    RecorderManager() = default;
    ~RecorderManager();
    RecorderManager(const RecorderManager&) = delete;
    RecorderManager& operator=(const RecorderManager&) = delete;

    static void WriterTask(void* arg);
    static void PlaybackTask(void* arg);
    static void DiagTask(void* arg);
    void setMessage(const std::string& message);
    // writer 任务侧收尾：回填 WAV 头 → fclose → 注销 tap → 释放 ring → IDLE
    void FinalizeInTask(const char* result_message, bool error);

    static constexpr const char* TAG = "RecorderMgr";
    static constexpr const char* kRecordDir = "/sdcard/record";
    static constexpr size_t kRingBytes = 96 * 1024;   // 3s @ 32KB/s（PSRAM，工单 16 红线：录音缓冲必须 PSRAM）
    static constexpr size_t kDrainChunk = 8192;       // writer 单次 drain 上限
    static constexpr uint32_t kSpaceCheckBytes = 320000;  // 每落盘 10s 数据复查一次剩余空间
    // writer/playback 任务栈（工单 37 缺陷 2 / 与工单 38 同根因）：首次语音会话后
    // AfeAudioProcessor 常驻，稳态 internal free≈8.5KB、最大连续块实测低至
    // 3456B（evidence/t37/r1_base_RED.log、r3_merged_3rounds.log）——内部栈在
    // 洼地窗必然创建失败（8KB 必败，4KB 也会败）。两任务栈改落 PSRAM：
    // xTaskCreatePinnedToCoreWithCaps + 配对 vTaskDeleteWithCaps（music_player/
    // pomodoro 工单 38 已验证模式）；两任务只做 SD/FATFS I/O、重采样与 I2S 写，
    // 无 flash/NVS 写，PSRAM 栈安全（CONFIG_SPIRAM_ALLOW_STACK_EXTERNAL_MEMORY=y）。
    static constexpr uint32_t kWriterStackBytes = 4096;
    static constexpr uint32_t kPlaybackStackBytes = 8192;

    // 生命周期交接（工单 62 / 审计 D-03）：状态提交与任务句柄槽同锁——
    // writer/playback 任务经同一 state 互斥 = 共享一个句柄槽。收尾
    // FinalizeInTask 的"先暴露 IDLE 后清句柄"窗口与启动的"只据状态重建
    // 成员"重入窗口一并关闭（seam 与不变量见 managers/lifecycle_handoff.h；
    // 热路径 state() 仍为无锁原子读，tap 回调/UI 轮询零开销变化）。
    rlcd_media::LifecycleHandoff lifecycle_{IDLE};

    // SPSC 环形缓冲：生产者 = audio_input 任务（tap），消费者 = writer 任务。
    // head/tail 为单调递增字节计数（实际下标 = pos % kRingBytes），差值运算回绕安全。
    uint8_t* ring_ = nullptr;               // PSRAM；仅录音期间存在（writer 任务释放）
    std::atomic<size_t> ring_head_{0};      // 写位置（仅生产者推进）
    std::atomic<size_t> ring_tail_{0};      // 读位置（仅消费者推进）
    std::atomic<uint32_t> drop_bytes_{0};   // 缓冲满丢弃计数（满 = 写盘跟不上，观测用）

    std::atomic<uint32_t> data_bytes_{0};   // 已落盘数据字节（不含 44 字节头）
    std::atomic<int> level_{0};             // 平滑电平 0..100
    std::atomic<bool> stop_requested_{false};
    std::atomic<bool> voice_paused_{false}; // 语音会话暂停中（writer 任务维护）
    // writer/playback 任务句柄槽已并入 lifecycle_（工单 62 / 审计 D-03）

    // 录音文件（writer 任务独占访问；startRecording 打开写占位头后移交）
    FILE* rec_file_ = nullptr;
    // SD I/O 租约（工单 51 / 审计 D-04）：startRecording 取得（fopen 前），
    // FinalizeInTask fclose 后释放；startRecording 中途失败路径即取即还。
    std::unique_ptr<SdcardManager::IoLease> rec_lease_;
    std::string rec_path_;
    std::string rec_name_;
    uint32_t space_check_accum_ = 0;        // writer 任务私有的空间复查计数

    // 回放
    std::atomic<bool> play_stop_{false};
    std::atomic<int> play_index_{-1};
    std::atomic<uint32_t> play_pos_ms_{0};
    std::atomic<uint32_t> play_total_ms_{0};
    // playback 任务句柄槽已并入 lifecycle_（工单 62 / 审计 D-03）

    // 旁路自诊断（rec tap；不落盘，仅计数，见 startDiagCapture 注释）
    std::atomic<bool> diag_active_{false};
    std::atomic<uint32_t> diag_frames_{0};
    std::atomic<uint32_t> diag_samples_{0};
    std::atomic<int> diag_peak_{0};
    std::atomic<int> diag_seconds_{5};

    mutable std::mutex msg_mutex_;
    std::string message_;
};

#endif  // __RECORDER_MANAGER_H__
