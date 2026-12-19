#ifndef RLCD_UI_APPS_POMODORO_MODEL_H
#define RLCD_UI_APPS_POMODORO_MODEL_H

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

namespace rlcd_ui {

// 番茄钟状态（工单 13）。数值与设备侧 PomodoroManager::State 逐一对齐
// （IDLE=0 / COUNTING=1 / PAUSED=2），真机桥接层可安全 static_cast。
enum class PomodoroState : uint8_t {
    kIdle = 0,      // 空闲（未启动）
    kCounting = 1,  // 倒计时中
    kPaused = 2,    // 已暂停
};

// 状态快照：PomodoroSource::GetSnapshot() 的返回值（页面渲染的唯一数据入口）。
struct PomodoroSnapshot {
    PomodoroState state = PomodoroState::kIdle;
    int remaining_seconds = 0;        // 剩余秒（空闲态为 0）
    int total_seconds = 0;            // 本轮总秒（空闲态为 0）
    int minutes = 25;                 // 运行中 = 本轮设定；空闲 = 上次/待启动设定
    bool white_noise_enabled = true;  // 白噪音是否启用（本轮设定或待启动设定）
};

// 番茄钟页的抽象数据源（工单 13，宿主绑定；对位 MenuPage 注入 PageRegistry 的模式）：
// - 真机 = ui/host/device_services.cc 的 DevicePomodoro()（桥接 PomodoroManager +
//   SdcardManager，倒计时/白噪音/结束提醒业务内核不动）；
// - 模拟器 = sim/core/mock_services 的 MockPomodoro（Mock 时钟驱动，可加速走查全流程）。
//
// 线程契约：GetSnapshot 任意线程可调（实现用原子/缓存快照，永不阻塞）；
// Start/Stop/TogglePause 由页面在 UI 线程调用、MCP 工具在协议线程调用（与旧行为一致，
// 实现自身保证线程安全）；SetOnFinished 的回调在实现侧线程触发（真机 = 倒计时任务），
// 接收方只允许置原子标志或投递，禁止直接触 UI/LVGL。
class PomodoroSource {
public:
    virtual ~PomodoroSource() = default;
    virtual PomodoroSnapshot GetSnapshot() = 0;
    // 启动倒计时（已在运行时由实现先停再启，与 PomodoroManager::start 行为一致）
    virtual bool Start(int minutes, bool white_noise) = 0;
    virtual void Stop() = 0;
    virtual void TogglePause() = 0;
    // 白噪音是否可用（SD 卡已挂载且有可播文件）。含文件系统 IO，
    // 只允许低频调用（页面进入/启动时缓存），不得每帧轮询。
    virtual bool WhiteNoiseAvailable() = 0;
    // 倒计时自然结束（走到 0）回调；手动 Stop 不触发。
    virtual void SetOnFinished(std::function<void()> callback) = 0;
};

// 番茄钟页纯逻辑视图模型（硬件无关、宿主可测；渲染在 apps/pomodoro_page.cc）。
// 倒计时格式化 / 进度 / 状态文案映射全部收敛在此，文案与迁移前
// （pomodoro_manager.cc / data_update_task.cc 旧轮询块）保持一致。
class PomodoroModel {
public:
    // 预设分钟档位（页内短按循环切换）；持久化 NVS ns="pomodoro" key="minutes"
    static constexpr int kMinutesPresets[] = {15, 25, 45, 60};
    static constexpr size_t kMinutesPresetCount = 4;
    static constexpr int kDefaultMinutes = 25;

    // "MM:SS"（与旧 getRemainingTimeStr 同款 %02d:%02d；>99 分钟自然扩位，
    // 120 分钟档 = "120:00"；负值钳到 "00:00"）
    static std::string FormatCountdown(int seconds);
    // 进度千分比 [0,1000] = (total-remaining)/total；total<=0 返回 0，越界钳位
    static int ProgressPermille(int remaining_seconds, int total_seconds);
    // 下一分钟档（循环；不在档位上时取第一个大于当前值的档，超过最大档回绕首档）
    static int NextPresetMinutes(int current_minutes);
    // 设定分钟钳位 [1,120]（与 MCP 工具 self.pomodoro.start 参数范围一致）
    static int ClampMinutes(int minutes);

    // ===== 文案映射 =====
    // 主状态行：空闲="番茄钟 · 准备就绪" / 倒计时="专注中" / 暂停="已暂停"
    static const char* StateText(PomodoroState state);
    // 底部卡左侧短文案：运行态="专注"/"暂停"；空闲态跟随 AI（对话中="对话"，否则"待命"）
    static const char* CardEmotion(PomodoroState state, bool chat_active);
    // 底部卡右侧文案：运行态沿用旧 data_update_task 覆盖文案 + 白噪音降级提示；
    // 空闲态显示 AI 对话状态或启动提示
    static std::string CardStatus(const PomodoroSnapshot& snap, bool noise_available,
                                  bool chat_active);
    // 设定信息行（进度条下方）：空闲="设定 N 分钟 · 白噪音开/关/不可用（无SD卡）"；
    // 运行/暂停="共 N 分钟 · 白噪音播放中/已关/不可用"
    static std::string InfoText(const PomodoroSnapshot& snap, bool noise_available);

    // ===== 自然结束提醒（屏幕侧） =====
    // 页面收到 PomodoroSource 结束回调后显示横幅 kFinishedBannerMs 毫秒
    static constexpr uint32_t kFinishedBannerMs = 8000;
    static const char* FinishedStateText();   // 主状态行文案
    static const char* FinishedCardStatus();  // 底部卡文案
};

}  // namespace rlcd_ui

#endif  // RLCD_UI_APPS_POMODORO_MODEL_H
