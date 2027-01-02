#ifndef RLCD_UI_HOST_UI_HOST_H
#define RLCD_UI_HOST_UI_HOST_H

// 真机宿主壳（工单 02 建立，工单 04 接入按键状态机）：
// 组装"服务绑定 + 页面注册表 + 路由"，并桥接 CustomLcdDisplay /
// Application::Schedule / 板级按键 / 控制面（MCP 工具 + 串口命令）。
// 本文件允许依赖板级类型；框架（ui/framework）与页面（ui/apps）绝不 include 它。
//
// 锁与线程模型（spec 约定）：
// - PostRawKey/RequestRedraw/NavigateTo 等投递入口任意线程可调；
// - 实际执行由 executor 经 Application::Schedule 回主循环，并持
//   DisplayLockGuard 后才调 UiRouter::Execute*（"调用方持锁"模型）；
// - 框架与页面内部绝不加锁。
//
// 按键链路（工单 04 同源状态机，工单 14 单路径化）：
//   iot_button 原始按下/松开（板级 .cc）→ PostRawKey → KeyStateMachine
//   （ui/framework，双键统一 550ms 长按（2026-12-19 用户调优两轮终值）/ 双击 400ms / 松手短按）
//   → 语义 KeyEvent → UiRouter::PostKey → 当前页面 OnKey → 未消费走全局兜底
//   （BOOT 长按=回主菜单，BOOT 双击=开始/停止 AI 对话）。
//   状态机 Tick 由按需启动的 esp_timer（10ms）驱动，无按键序列时零唤醒。
//   这是按键语义事件的唯一来源（legacy iot_button 语义回调双路径已随
//   天气站一并拆除；开机默认主菜单，框架常驻激活）。
#include <cstdint>

#include "ui/framework/confirm_modal_model.h"  // 工单 72：框架级确认浮框投递接口
#include "ui/framework/key_event.h"
#include "ui/framework/touch_gesture_model.h"  // 工单 63：TouchSample/手势模型（分发契约单一实现）

class CustomLcdDisplay;

namespace rlcd_ui {

class UiRouter;

namespace host {

// 初始化框架（幂等，仅第一次生效）。由 CustomLcdDisplay 构造末尾调用：
// 创建全屏 root 容器、注入真机服务、注册内置 App（含 legacy 音乐页过渡
// 包装）、启动控制面（MCP self.ui.* 工具 + 串口命令，见 ui/host/control_plane.h），
// 最后开机默认导航到主菜单（工单 14 contract：主菜单即设备门面页，
// 返回栈空时退出框架也统一回主菜单）。
void Initialize(CustomLcdDisplay* display);

// 框架路由（Initialize 前返回 nullptr）。控制面（MCP/串口）用同一入口。
UiRouter* Router();

// 板级按键原始事件统一入口（任意线程，通常在 iot_button 回调线程）：
// 喂给同源 KeyStateMachine；产出的语义事件自动投递给路由
// （按键语义事件的唯一来源，见文件头按键链路说明）。
// pressed = true 对应按下（BUTTON_PRESS_DOWN），false 对应松开（BUTTON_PRESS_UP）。
void PostRawKey(Key key, bool pressed);

// 工单 63（触摸输入层）：触摸样本统一入口（触摸轮询任务线程调用）。host 内
// 单一实现：TouchGestureModel（与模拟器/宿主测试同源）→ DispatchTouchEvent
//（分发契约单一实现：tap/按住/连点喂 kUser 同源状态机——短按/长按 550/双击
// 400 全部既有参数；滑动收回按住序列后语义直发 kShortPress，绕过状态机 =
// 导航滑动永不并入双击）。语义事件来源自本票起 = 状态机 + 触摸滑动直发
// 两路，均在 host 内单点投递给路由，形态完全同款。
void PostTouchSample(const TouchSample& sample);

// DataUpdateTask 周期调用（1Hz / 省电 0.2Hz）：有框架页面激活时投递重绘。
void RequestRedraw();

// 工单 72：跨线程向 UI 线程投递框架级确认浮框（供 MCP 等非 UI 入口调用）。
// 若当前已有弹窗打开（原子判重）或宿主未初始化，直接返回 false 不覆盖原弹窗。
bool PostShowConfirm(ConfirmRequest request);

}  // namespace host
}  // namespace rlcd_ui

#endif  // RLCD_UI_HOST_UI_HOST_H
