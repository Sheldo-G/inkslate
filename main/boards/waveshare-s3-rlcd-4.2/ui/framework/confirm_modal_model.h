#ifndef RLCD_UI_FRAMEWORK_CONFIRM_MODAL_MODEL_H
#define RLCD_UI_FRAMEWORK_CONFIRM_MODAL_MODEL_H

#include <cstdint>
#include <functional>
#include <string>

#include "ui/framework/key_event.h"

namespace rlcd_ui {

// 框架级二次确认浮框请求（工单 72；可被工单 61 远端配对授权复用）。
// 纯逻辑无 LVGL 依赖：由 ConfirmModalModel 驱动状态机，ConfirmOverlay 渲染。
struct ConfirmRequest {
    std::string title;
    std::string body;
    std::string confirm_hint;  // 空则取 ConfirmModalModel::kDefaultConfirmHint
    std::string cancel_hint;   // 空则取 ConfirmModalModel::kDefaultCancelHint
    uint32_t timeout_seconds = 15;  // 0 = 不自动超时
    std::function<void()> on_confirm;
    std::function<void()> on_cancel;
};

// 页面/宿主通过此抽象发起二次确认（挂在 AppContext::confirm）。
class ConfirmPresenter {
public:
    virtual ~ConfirmPresenter() = default;
    // 在 UI 线程（持显示锁）调用；已有弹窗打开时拒绝重入并返回 false。
    virtual bool ShowConfirm(ConfirmRequest request) = 0;
    // 任意线程可读（实现需保证原子性），用于 MCP 等非 UI 线程快速判重。
    virtual bool IsConfirmOpen() const = 0;
};

// UiRouter 级模态拦截接口：ExecuteKey 优先交给拦截器，消费后不透传给页面
// 或 ApplyGlobalFallback；ExecuteRedraw 1Hz 驱动超时倒计时。
class ModalInterceptor {
public:
    virtual ~ModalInterceptor() = default;
    virtual bool IsModalOpen() const = 0;
    virtual bool OnModalKey(const KeyEvent& key) = 0;
    virtual void OnModalTick() = 0;
};

// 确认浮框纯状态机（宿主测试直接断言）：
// - Open：重入守卫（已打开时返回 false 且不覆盖原请求）
// - HandleKey：打开期吸收全部按键——KEY 短按确认、BOOT 短按取消、其余吞咽
// - OnTickSecond：1Hz 倒计时，归零自动取消并交出 on_cancel（零副作用）
class ConfirmModalModel {
public:
    static constexpr uint32_t kDefaultTimeoutSeconds = 15;
    static constexpr const char* kDefaultConfirmHint = "KEY短按 确认";
    static constexpr const char* kDefaultCancelHint = "BOOT短按 取消";

    enum class KeyOutcome {
        kIgnored,    // 弹窗未打开，未消费
        kConsumed,   // 弹窗已打开，非决策按键被吞咽
        kConfirmed,  // KEY 短按确认，弹窗已关闭
        kCancelled,  // BOOT 短按取消，弹窗已关闭
    };

    bool Open(ConfirmRequest request);
    KeyOutcome HandleKey(const KeyEvent& key, std::function<void()>* out_callback = nullptr);
    bool OnTickSecond(std::function<void()>* out_callback = nullptr);
    void Dismiss(std::function<void()>* out_callback = nullptr);

    bool IsOpen() const { return open_; }
    uint32_t remaining_seconds() const { return remaining_seconds_; }
    const ConfirmRequest& request() const { return request_; }

private:
    bool open_ = false;
    uint32_t remaining_seconds_ = 0;
    ConfirmRequest request_;
};

// WebConfig 启动入口策略（工单 72 单一事实源）：
// - kUiManual：设置页 textcfg / WebConfigPage 启动动作 → 无论 Idle 或对话中均弹窗
// - kVoiceMcp：MCP self.webconfig.open / self.settings.set(textcfg, open) → 仅弹窗
//              不自启、不自动退对话，等播报完成后用户手动按 KEY 确认
// - kSerialCli：串口 webcfg on / selftest → 跳过弹窗直启（仍执行退对话+停唤醒词）
enum class WebCfgTriggerSource {
    kUiManual,
    kVoiceMcp,
    kSerialCli,
};

enum class WebCfgStartDecision {
    kShowConfirmModal,
    kStartDirectly,
};

WebCfgStartDecision DecideWebCfgStart(WebCfgTriggerSource source, bool dialogue_active);

ConfirmRequest MakeWebCfgConfirmRequest(bool dialogue_active,
                                        std::function<void()> on_confirm,
                                        std::function<void()> on_cancel = {});

}  // namespace rlcd_ui

#endif  // RLCD_UI_FRAMEWORK_CONFIRM_MODAL_MODEL_H
