#ifndef RLCD_UI_APPS_RECORDER_MODEL_H
#define RLCD_UI_APPS_RECORDER_MODEL_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace rlcd_ui {

// 录音机状态（工单 16）。数值与设备侧 RecorderManager 状态逐一对齐
// （IDLE=0 / RECORDING=1 / PAUSED=2 / PLAYING=3），真机桥接层可安全 static_cast。
enum class RecorderState : uint8_t {
    kIdle = 0,       // 空闲（未录音、未播放）
    kRecording = 1,  // 录音中
    kPaused = 2,     // 录音暂停——AI 对话激活期间自动让路（工单 16 决策：暂停而非拒录，
                     // 唤醒词是硬验收，对话期间不写数据、结束后自动续录）
    kPlaying = 3,    // 回放录音中
};

// 录音文件条目（列表页一行）。duration 由数据段字节数换算（16kHz/16bit/mono）。
struct RecordingEntry {
    std::string name;               // 文件名（rec_0001.wav）
    uint32_t size_bytes = 0;        // 文件总大小（含 44 字节 WAV 头）
    uint32_t duration_seconds = 0;  // 时长（整秒，向下取整）
};

// 状态快照：RecorderSource::GetSnapshot() 的返回值（页面渲染的唯一数据入口）。
struct RecorderSnapshot {
    RecorderState state = RecorderState::kIdle;
    uint32_t elapsed_ms = 0;    // 录音中=已录时长；播放中=播放进度；空闲=0
    uint32_t total_ms = 0;      // 播放中=文件总时长；录音中=0（上限见 kMaxRecordingMs）
    int level = 0;              // 麦克风电平 0..100（仅录音态有意义，暂停/空闲=0）
    int track_index = -1;       // 正在播放的列表下标（-1 = 无）
    std::string message;        // 最近一次操作结果/错误文案（页面状态行，空=无提示）
    bool sd_available = false;  // SD 卡挂载缓存（Start/List 时刷新，页面不直接探测）
};

// 录音机页的抽象数据源（工单 16，对位工单 13 PomodoroSource 模式）：
// - 真机 = ui/host/device_services.cc 的 DeviceRecorder()（桥接 managers/
//   recorder_manager：音频旁路采集 / WAV 落盘 / codec 回放）；
// - 模拟器 = sim/core/mock_services 的 MockRecorder（Mock 时钟驱动 + 本地
//   临时目录落盘，宿主可验证 WAV 头/时长正确性）。
//
// 线程契约：GetSnapshot 任意线程可调（实现用原子/缓存快照，永不阻塞）；
// StartRecording/StopRecording/Play*/Stop* 由页面在 UI 线程调用（实现自身保证
// 与采集/写盘/回放任务的线程安全）；ListRecordings/DeleteRecording 含文件 IO，
// 只允许低频调用（页面进入 / 录音停止 / 删除后刷新），不得每帧轮询。
class RecorderSource {
public:
    virtual ~RecorderSource() = default;
    virtual RecorderSnapshot GetSnapshot() = 0;
    // 开始录音；false = 拒绝（无卡/空间不足/序号满员/正在录音或播放），
    // message 收屏显原因。录音全程与唤醒词共存（旁路取数不抢占）。
    virtual bool StartRecording(std::string* message) = 0;
    // 停止并收尾保存（幂等；未录音时无操作）。
    virtual void StopRecording() = 0;
    // /sdcard/record/*.wav 按文件名升序。含目录扫描 + stat IO，低频调用。
    virtual std::vector<RecordingEntry> ListRecordings() = 0;
    // 按 ListRecordings() 的顺序下标删除；播放中的条目拒绝删除。
    virtual bool DeleteRecording(size_t index) = 0;
    // 回放（WAV PCM → codec 输出）；录音中拒绝。false 时 message 语义同 Start。
    virtual bool PlayRecording(size_t index, std::string* message) = 0;
    virtual void StopPlayback() = 0;
};

// 录音机页纯逻辑视图模型（硬件无关、宿主可测；渲染在 apps/recorder_page.cc）。
// WAV 头 / 序号 / 空间守卫 / 时长上限 / 格式化全部收敛在此。
class RecorderModel {
public:
    // ===== WAV/PCM 格式契约（工单 16：16kHz / 16bit / mono） =====
    static constexpr uint32_t kSampleRate = 16000;
    static constexpr uint16_t kChannels = 1;
    static constexpr uint16_t kBitsPerSample = 16;
    static constexpr uint32_t kWavHeaderSize = 44;
    static constexpr uint32_t kBytesPerSecond = kSampleRate * kChannels * kBitsPerSample / 8;

    // ===== 守卫阈值 =====
    static constexpr uint64_t kMinFreeBytes = 2ull * 1024 * 1024;  // 空间 <2MB 拒录
    static constexpr uint32_t kMaxRecordingMs = 10u * 60 * 1000;   // 单条 10 分钟强制收尾
    static constexpr int kMaxFileIndex = 9999;                     // rec_NNNN 序号上界

    // RIFF/WAV 头（44 字节，小端，PCM）。data_size = 数据段字节数；
    // 录音开始时以 0 写占位头，收尾时按实际字节数回填（BuildWavHeader 再写一次）。
    static std::string BuildWavHeader(uint32_t data_size);

    struct WavHeaderInfo {
        bool valid = false;         // 魔数/长度/PCM 校验全过才 true
        uint32_t sample_rate = 0;
        uint16_t channels = 0;
        uint16_t bits_per_sample = 0;
        uint32_t data_size = 0;
    };
    // 解析前 44 字节；len<44 / 非 RIFF-WAVE / fmt 非 PCM(1) → valid=false。
    static WavHeaderInfo ParseWavHeader(const void* bytes, size_t len);

    // ===== 序号滚动 =====
    // 取既有文件名（rec_NNNN.wav）最大序号 +1；空列表=1；非录音名忽略；
    // 1..9999 全占满 = -1（拒绝新录音）。空洞不复用（删除后不回填，避免混淆）。
    static int NextFileIndex(const std::vector<std::string>& existing_names);
    static std::string FormatFileName(int index);  // "rec_0001.wav"（index 钳位 [1,9999]）

    // ===== 时长/大小换算（16kHz/16bit/mono = 32000 B/s；整数截断） =====
    static uint32_t DataSizeFromDurationMs(uint64_t ms);
    static uint32_t DurationMsFromDataSize(uint64_t data_size);

    // ===== 守卫判定 =====
    static bool HasSpace(uint64_t free_bytes);            // >= kMinFreeBytes
    static bool ReachedTimeCap(uint32_t elapsed_ms);      // >= kMaxRecordingMs

    // ===== 格式化 =====
    static std::string FormatDuration(uint32_t total_seconds);  // "MM:SS"；≥1h "H:MM:SS"
    static std::string FormatSize(uint32_t bytes);  // "512B" / "850KB" / "2.7MB" / "18MB"
    static int LevelSegments(int level, int segments);  // 电平条段数，四舍五入+钳位

    // ===== 文案映射 =====
    // 空闲="空闲" / 录音="录音中" / 暂停="已暂停（对话中）" / 播放="播放中"
    static const char* StateText(RecorderState state);
};

}  // namespace rlcd_ui

#endif  // RLCD_UI_APPS_RECORDER_MODEL_H
