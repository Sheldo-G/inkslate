#include "ui/framework/confirm_modal_model.h"

#include <utility>

namespace rlcd_ui {

bool ConfirmModalModel::Open(ConfirmRequest request) {
    if (open_) {
        return false;  // 重入守卫：保留当前弹窗，不覆盖
    }
    if (request.confirm_hint.empty()) {
        request.confirm_hint = kDefaultConfirmHint;
    }
    if (request.cancel_hint.empty()) {
        request.cancel_hint = kDefaultCancelHint;
    }
    request_ = std::move(request);
    remaining_seconds_ = request_.timeout_seconds;
    open_ = true;
    return true;
}

ConfirmModalModel::KeyOutcome ConfirmModalModel::HandleKey(
    const KeyEvent& key, std::function<void()>* out_callback) {
    if (!open_) {
        return KeyOutcome::kIgnored;
    }
    if (key.action == KeyAction::kShortPress && key.key == Key::kUser) {
        auto cb = std::move(request_.on_confirm);
        open_ = false;
        remaining_seconds_ = 0;
        request_ = ConfirmRequest{};
        if (out_callback != nullptr) {
            *out_callback = std::move(cb);
        }
        return KeyOutcome::kConfirmed;
    }
    if (key.action == KeyAction::kShortPress && key.key == Key::kBoot) {
        auto cb = std::move(request_.on_cancel);
        open_ = false;
        remaining_seconds_ = 0;
        request_ = ConfirmRequest{};
        if (out_callback != nullptr) {
            *out_callback = std::move(cb);
        }
        return KeyOutcome::kCancelled;
    }
    return KeyOutcome::kConsumed;
}

bool ConfirmModalModel::OnTickSecond(std::function<void()>* out_callback) {
    if (!open_ || request_.timeout_seconds == 0) {
        return false;
    }
    if (remaining_seconds_ > 1) {
        --remaining_seconds_;
        return false;
    }
    auto cb = std::move(request_.on_cancel);
    open_ = false;
    remaining_seconds_ = 0;
    request_ = ConfirmRequest{};
    if (out_callback != nullptr) {
        *out_callback = std::move(cb);
    }
    return true;
}

void ConfirmModalModel::Dismiss(std::function<void()>* out_callback) {
    if (!open_) {
        return;
    }
    auto cb = std::move(request_.on_cancel);
    open_ = false;
    remaining_seconds_ = 0;
    request_ = ConfirmRequest{};
    if (out_callback != nullptr) {
        *out_callback = std::move(cb);
    }
}

WebCfgStartDecision DecideWebCfgStart(WebCfgTriggerSource source, bool dialogue_active) {
    (void)dialogue_active;
    switch (source) {
        case WebCfgTriggerSource::kSerialCli:
            return WebCfgStartDecision::kStartDirectly;
        case WebCfgTriggerSource::kUiManual:
        case WebCfgTriggerSource::kVoiceMcp:
        default:
            return WebCfgStartDecision::kShowConfirmModal;
    }
}

ConfirmRequest MakeWebCfgConfirmRequest(bool dialogue_active,
                                        std::function<void()> on_confirm,
                                        std::function<void()> on_cancel) {
    ConfirmRequest req;
    req.title = "开启网页配置？";
    if (dialogue_active) {
        req.body = "将结束当前语音对话并暂停语音唤醒，开启局域网配置服务。";
    } else {
        req.body = "将暂停语音唤醒，开启局域网配置服务。关闭服务后自动恢复唤醒。";
    }
    req.confirm_hint = ConfirmModalModel::kDefaultConfirmHint;
    req.cancel_hint = ConfirmModalModel::kDefaultCancelHint;
    req.timeout_seconds = ConfirmModalModel::kDefaultTimeoutSeconds;
    req.on_confirm = std::move(on_confirm);
    req.on_cancel = std::move(on_cancel);
    return req;
}

}  // namespace rlcd_ui
