#ifndef RLCD_UI_APPS_CONFIRM_OVERLAY_H
#define RLCD_UI_APPS_CONFIRM_OVERLAY_H

#include <lvgl.h>

#include <atomic>
#include <cstdint>
#include <string>

#include "ui/framework/confirm_modal_model.h"

namespace rlcd_ui {

// 框架级二次确认模态覆盖层（工单 72；apps 层，可被工单 61 远端配对复用）。
//
// 层叠：Build(lv_screen_active()) 挂在 ui_root 之后、KeyFeedbackOverlay 之前，
// 任何页面切换/重建期间均居中浮于所有页面之上；400×300 1-bit 双框高对比度布局
//（黑外框+白描边+白底卡+反色黑标题栏），在黑底与白底页面上均清晰可辨。
//
// 接线：宿主将本实例同时注册为 UiRouter::SetModalInterceptor 与 AppContext::confirm。
class ConfirmOverlay : public ConfirmPresenter, public ModalInterceptor {
public:
    ConfirmOverlay() = default;
    ~ConfirmOverlay() override;

    ConfirmOverlay(const ConfirmOverlay&) = delete;
    ConfirmOverlay& operator=(const ConfirmOverlay&) = delete;

    // 挂接到 screen（通常为 lv_screen_active()）；初始隐藏，零脏区开销。
    void Build(lv_obj_t* screen);

    // ===== ConfirmPresenter =====
    bool ShowConfirm(ConfirmRequest request) override;
    bool IsConfirmOpen() const override {
        return open_atomic_.load(std::memory_order_acquire);
    }

    // ===== ModalInterceptor =====
    bool IsModalOpen() const override { return model_.IsOpen(); }
    bool OnModalKey(const KeyEvent& key) override;
    void OnModalTick() override;

    // 观测（模拟器渲染测试断言用）
    const std::string& title_text() const { return title_text_; }
    const std::string& body_text() const { return body_text_; }
    uint32_t remaining_seconds() const { return model_.remaining_seconds(); }
    bool visible() const { return visible_; }

private:
    void ApplyVisibleState();
    void UpdateCountdownLabel();
    void HideVisual();

    ConfirmModalModel model_;
    std::atomic<bool> open_atomic_{false};
    bool visible_ = false;
    std::string title_text_;
    std::string body_text_;
    std::string last_countdown_text_;

    lv_obj_t* root_ = nullptr;
    lv_obj_t* title_label_ = nullptr;
    lv_obj_t* countdown_label_ = nullptr;
    lv_obj_t* body_label_ = nullptr;
    lv_obj_t* confirm_label_ = nullptr;
    lv_obj_t* cancel_label_ = nullptr;
};

}  // namespace rlcd_ui

#endif  // RLCD_UI_APPS_CONFIRM_OVERLAY_H
