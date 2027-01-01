#ifndef RLCD_UI_FRAMEWORK_KEY_STATE_MACHINE_H
#define RLCD_UI_FRAMEWORK_KEY_STATE_MACHINE_H

#include <cstdint>
#include <functional>

#include "ui/framework/key_event.h"

namespace rlcd_ui {

// 按键状态机（工单 03 为模拟器首写，工单 04 移入 framework 成为设备/模拟器同源实现）：
// 把原始按下/松开事件转换为 spec 终稿语义事件。
//
// 语义（真机 ui/host 与模拟器 sim/core 共用本实现，宿主可测）：
// - kPressDown / kRelease：原始事件无条件透传（timestamp = 宿主时钟 ms）；
// - kLongPress：按住到达 long_press_ms 即触发（双键统一 550，2026-12-19 用户调优两轮
//   终值；原 BOOT 800 / KEY 700），一次按住只发一次；
// - kShortPress：一律松手判定，且未命中长按/双击 —— 松手后等待 double_click_window_ms，
//   窗口期满无第二击才发（因此短按相对松手有窗口大小的延迟，与真机 iot_button 行为一致）；
// - kDoubleClick：双击窗口内第二击**按下**即发；该序列两击均不再发短按，
//   第二击即使长按也不发长按（双击已终结序列）；三连击 = 双击 + 独立短按。
//
// 纯逻辑、无 LVGL/平台依赖：时间由调用方以 now_ms 传入（Tick 驱动定时器；
// 真机 = ui_host 的按需 esp_timer，模拟器 = 主循环 Step），
// 宿主断言测试可完全确定性地跑边界（sim/tests/test_sim_core.cc）。
class KeyStateMachine {
public:
    struct Config {
        uint32_t long_press_ms = 550;         // 双键统一 550（2026-12-19 用户调优两轮终值）
        uint32_t double_click_window_ms = 400;  // 双击窗口（松手→第二击按下）
    };
    using Callback = std::function<void(const KeyEvent&)>;

    KeyStateMachine(Key key, const Config& config, Callback callback)
        : key_(key), config_(config), callback_(std::move(callback)) {}

    void OnRawPressDown(uint32_t now_ms);
    void OnRawRelease(uint32_t now_ms);
    void Tick(uint32_t now_ms);

    // 工单 63（触摸滑动收回）：取消进行中的按住序列。仅 kDown 且长按未触发
    // 时有效——补发原始 kRelease 透传（凸起回弹/节奏组件收到与物理抬指同款
    // 原始事件对），但**不产生任何语义事件**（无短按待判定残留），回 kIdle
    // 返回 true。长按已触发（语义已被消费）/ PendingShort / DoubleClickDone /
    // Idle 均返回 false 且状态零改动。按键路径从不调用本方法——既有按钮语义
    // 零变化（t54 全量回归钉死）。
    bool CancelPendingHold(uint32_t now_ms);

    // 是否完全空闲（无进行中的按住/待判定序列）。
    // 真机宿主用它做 Tick 定时器的按需启停（无按键序列时零唤醒）。
    bool IsIdle() const { return phase_ == Phase::kIdle; }

private:
    void Emit(KeyAction action, uint32_t timestamp_ms);

    enum class Phase : uint8_t {
        kIdle,            // 未按住、无待判定短按
        kDown,            // 按住中
        kPendingShort,    // 已松手（未长按），等双击窗口期满
        kDoubleClickDone, // 双击已成立，第二击按住中/刚松手
    };

    Key key_;
    Config config_;
    Callback callback_;

    Phase phase_ = Phase::kIdle;
    uint32_t down_at_ = 0;     // 当前按住的按下时刻
    uint32_t release_at_ = 0;  // PendingShort 的松手时刻
    bool long_fired_ = false;  // 当前按住已触发过长按
};

}  // namespace rlcd_ui

#endif  // RLCD_UI_FRAMEWORK_KEY_STATE_MACHINE_H
