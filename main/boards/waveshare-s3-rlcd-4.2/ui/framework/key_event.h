#ifndef RLCD_UI_FRAMEWORK_KEY_EVENT_H
#define RLCD_UI_FRAMEWORK_KEY_EVENT_H

#include <cstdint>

// 硬件无关的按键事件定义（RLCD 双键：BOOT + KEY）。
//
// 语义事件（ShortPress/LongPress/DoubleClick）由按键状态机产生（工单 04 交付，
// spec 终稿语义）：
// - ShortPress：一律松手时判定，且未命中长按/双击才触发（长按不会先误触发短按）；
// - LongPress：按住到达阈值即触发（双键统一 550ms，2026-12-19 用户调优两轮终值；原 BOOT 800/KEY 700）；
// - DoubleClick：双击窗口内两次点按（BOOT=开始/停止 AI 对话；KEY 预留不绑定）。
// 原始事件（PressDown/Release）由宿主壳从按键驱动直接透传，供需要按压过程的
// 交互使用（如"列表删除节奏"的闪烁确认，见工单 04+）。
//
// 本票（工单 02）只定义事件类型与"按键事件 → 当前页面"的分发通道；
// 真机侧临时由 iot_button 的对应回调映射，工单 04 换成自写状态机后语义不变。
namespace rlcd_ui {

enum class Key : uint8_t {
    kBoot = 0,  // BOOT 键（GPIO0）：短按=下一项/右移；长按=回主菜单（工单 30）；双击=AI 对话
    kUser = 1,  // KEY 键（GPIO18）：短按=上一项/左移；长按=确定/选择；双击预留
};

enum class KeyAction : uint8_t {
    kPressDown,   // 原始事件：按下
    kRelease,     // 原始事件：松开
    kShortPress,  // 语义事件：短按（松手判定）
    kLongPress,   // 语义事件：长按（到达阈值即触发）
    kDoubleClick, // 语义事件：双击
};

struct KeyEvent {
    Key key = Key::kBoot;
    KeyAction action = KeyAction::kShortPress;
    uint32_t timestamp_ms = 0;  // 宿主单调时钟毫秒（ClockProvider::Millis），可回绕
};

}  // namespace rlcd_ui

#endif  // RLCD_UI_FRAMEWORK_KEY_EVENT_H
