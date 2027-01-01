#ifndef RLCD_UI_HOST_TOUCH_INPUT_H
#define RLCD_UI_HOST_TOUCH_INPUT_H

// 触摸输入层设备胶水（工单 63；仅 CONFIG_RLCD_BOARD_HAS_TOUCH 板型有实体，
// A 板编译为空壳 = 零开销零行为变化）。
//
// 链路（与按键链路对位，页面零改动）：
//   CST836U 轮询任务（15ms，无 INT 引脚 = BSP 核定纯轮询形态）
//   → esp_lcd_touch 读点（首触点，坐标钳制到显示系）
//   → rlcd_ui::TouchSample → ui_host::PostTouchSample
//   → TouchGestureModel + DispatchTouchEvent（ui/framework 三端同源单一实现：
//      tap/按住/连点 → kUser 同源状态机；滑动 → 收回 + 语义直发 kShortPress）
//   → UiRouter::PostKey → 当前页 OnKey（与实体按键完全同路）。
//
// 用户活动打点：触点按下沿调 CustomLcdDisplay::NotifyUserActivity（与实体键
// 按下沿同款——触摸交互唤醒省电模式）。
#include <driver/i2c_master.h>

#include <functional>

namespace rlcd_ui {
namespace host {

// 初始化触摸输入层（板级构造期调用，仅 caps.touch 板型）：
// 建 CST836U panel_io（共享板级 I2C0 总线句柄，地址 0x15）+ esp_lcd_touch
// 实例（RST/INT=NC 纯轮询）+ 轮询任务（PSRAM 栈，工单 37/38 同款纪律）。
// notify_user_activity = 触点按下沿的用户活动打点回调（板级绑定
// CustomLcdDisplay::NotifyUserActivity，与实体键按下沿同款唤醒省电语义；
// std::function 承载捕获 lambda——首版裸函数指针签名无法接板级 this 捕获，
// B 板矩阵编译当场抓住后改型）。
// 失败返回 false（日志留痕不重试——触摸缺失不影响按键主链路，降级可用）。
bool InitializeTouchInput(i2c_master_bus_handle_t bus,
                          std::function<void()> notify_user_activity);

}  // namespace host
}  // namespace rlcd_ui

#endif  // RLCD_UI_HOST_TOUCH_INPUT_H
