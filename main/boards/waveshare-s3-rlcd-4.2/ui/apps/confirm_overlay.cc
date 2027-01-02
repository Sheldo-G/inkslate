// 框架级二次确认模态覆盖层实现（工单 72）。
// 400×300 1-bit 反射屏高对比度居中浮框：双框外轮廓适配任意页面底色。
#include "ui/apps/confirm_overlay.h"

#include <cstdio>
#include <utility>

LV_FONT_DECLARE(font_uni16_global);

namespace rlcd_ui {
namespace {

constexpr int kOuterX = 33;
constexpr int kOuterY = 53;
constexpr int kOuterW = 334;
constexpr int kOuterH = 194;
constexpr int kCardW = 324;
constexpr int kCardH = 184;

}  // namespace

ConfirmOverlay::~ConfirmOverlay() {
    if (root_ != nullptr) {
        lv_obj_delete(root_);
        root_ = nullptr;
        title_label_ = nullptr;
        countdown_label_ = nullptr;
        body_label_ = nullptr;
        confirm_label_ = nullptr;
        cancel_label_ = nullptr;
    }
}

void ConfirmOverlay::Build(lv_obj_t* screen) {
    if (screen == nullptr || root_ != nullptr) {
        return;
    }

    // 居中双框外层（白描边 + 黑间隙 + 内白卡：黑底与白底页面均可清晰辨识）
    root_ = lv_obj_create(screen);
    lv_obj_set_size(root_, kOuterW, kOuterH);
    lv_obj_set_pos(root_, kOuterX, kOuterY);
    lv_obj_set_style_bg_opa(root_, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(root_, lv_color_black(), 0);
    lv_obj_set_style_border_color(root_, lv_color_white(), 0);
    lv_obj_set_style_border_width(root_, 2, 0);
    lv_obj_set_style_radius(root_, 0, 0);
    lv_obj_set_style_pad_all(root_, 3, 0);
    lv_obj_remove_flag(root_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(root_, LV_OBJ_FLAG_CLICKABLE);

    // 内层白底卡片
    lv_obj_t* card = lv_obj_create(root_);
    lv_obj_set_size(card, kCardW, kCardH);
    lv_obj_set_pos(card, 0, 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(card, lv_color_white(), 0);
    lv_obj_set_style_border_width(card, 0, 0);
    lv_obj_set_style_radius(card, 0, 0);
    lv_obj_set_style_pad_all(card, 0, 0);
    lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(card, LV_OBJ_FLAG_CLICKABLE);

    // 顶部反色黑标题栏（324×34）
    lv_obj_t* header = lv_obj_create(card);
    lv_obj_set_size(header, kCardW, 34);
    lv_obj_set_pos(header, 0, 0);
    lv_obj_set_style_bg_opa(header, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(header, lv_color_black(), 0);
    lv_obj_set_style_border_width(header, 0, 0);
    lv_obj_set_style_radius(header, 0, 0);
    lv_obj_set_style_pad_all(header, 0, 0);
    lv_obj_remove_flag(header, LV_OBJ_FLAG_SCROLLABLE);

    title_label_ = lv_label_create(header);
    lv_obj_set_style_text_font(title_label_, &font_uni16_global, 0);
    lv_obj_set_style_text_color(title_label_, lv_color_white(), 0);
    lv_obj_set_size(title_label_, 248, 22);
    lv_obj_set_pos(title_label_, 12, 8);
    lv_label_set_long_mode(title_label_, LV_LABEL_LONG_CLIP);
    lv_label_set_text(title_label_, "");

    countdown_label_ = lv_label_create(header);
    lv_obj_set_style_text_font(countdown_label_, &font_uni16_global, 0);
    lv_obj_set_style_text_color(countdown_label_, lv_color_white(), 0);
    lv_obj_set_style_text_align(countdown_label_, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_size(countdown_label_, 52, 22);
    lv_obj_set_pos(countdown_label_, 260, 8);
    lv_label_set_text(countdown_label_, "");

    // 正文摘要区（支持多行自动换行，留足 3~4 行 Unifont 16px 空间）
    body_label_ = lv_label_create(card);
    lv_obj_set_style_text_font(body_label_, &font_uni16_global, 0);
    lv_obj_set_style_text_color(body_label_, lv_color_black(), 0);
    lv_obj_set_style_text_line_space(body_label_, 4, 0);
    lv_obj_set_size(body_label_, 296, 86);
    lv_obj_set_pos(body_label_, 14, 46);
    lv_label_set_long_mode(body_label_, LV_LABEL_LONG_WRAP);
    lv_label_set_text(body_label_, "");

    // 底部分割线
    lv_obj_t* divider = lv_obj_create(card);
    lv_obj_set_size(divider, 300, 1);
    lv_obj_set_pos(divider, 12, 138);
    lv_obj_set_style_bg_opa(divider, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(divider, lv_color_black(), 0);
    lv_obj_set_style_border_width(divider, 0, 0);
    lv_obj_set_style_pad_all(divider, 0, 0);
    lv_obj_remove_flag(divider, LV_OBJ_FLAG_SCROLLABLE);

    // 左按键胶囊（主操作：黑底白字 = KEY 确认）
    lv_obj_t* confirm_pill = lv_obj_create(card);
    lv_obj_set_size(confirm_pill, 142, 28);
    lv_obj_set_pos(confirm_pill, 14, 146);
    lv_obj_set_style_bg_opa(confirm_pill, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(confirm_pill, lv_color_black(), 0);
    lv_obj_set_style_border_width(confirm_pill, 0, 0);
    lv_obj_set_style_radius(confirm_pill, 0, 0);
    lv_obj_set_style_pad_all(confirm_pill, 0, 0);
    lv_obj_remove_flag(confirm_pill, LV_OBJ_FLAG_SCROLLABLE);

    confirm_label_ = lv_label_create(confirm_pill);
    lv_obj_set_style_text_font(confirm_label_, &font_uni16_global, 0);
    lv_obj_set_style_text_color(confirm_label_, lv_color_white(), 0);
    lv_obj_set_style_text_align(confirm_label_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_size(confirm_label_, 142, 20);
    lv_obj_set_pos(confirm_label_, 0, 5);
    lv_label_set_long_mode(confirm_label_, LV_LABEL_LONG_CLIP);
    lv_label_set_text(confirm_label_, "");

    // 右按键胶囊（次操作：白底黑框黑字 = BOOT 取消）
    lv_obj_t* cancel_pill = lv_obj_create(card);
    lv_obj_set_size(cancel_pill, 142, 28);
    lv_obj_set_pos(cancel_pill, 168, 146);
    lv_obj_set_style_bg_opa(cancel_pill, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(cancel_pill, lv_color_white(), 0);
    lv_obj_set_style_border_color(cancel_pill, lv_color_black(), 0);
    lv_obj_set_style_border_width(cancel_pill, 2, 0);
    lv_obj_set_style_radius(cancel_pill, 0, 0);
    lv_obj_set_style_pad_all(cancel_pill, 0, 0);
    lv_obj_remove_flag(cancel_pill, LV_OBJ_FLAG_SCROLLABLE);

    cancel_label_ = lv_label_create(cancel_pill);
    lv_obj_set_style_text_font(cancel_label_, &font_uni16_global, 0);
    lv_obj_set_style_text_color(cancel_label_, lv_color_black(), 0);
    lv_obj_set_style_text_align(cancel_label_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_size(cancel_label_, 138, 20);
    lv_obj_set_pos(cancel_label_, 0, 3);
    lv_label_set_long_mode(cancel_label_, LV_LABEL_LONG_CLIP);
    lv_label_set_text(cancel_label_, "");

    lv_obj_add_flag(root_, LV_OBJ_FLAG_HIDDEN);
    visible_ = false;
}

bool ConfirmOverlay::ShowConfirm(ConfirmRequest request) {
    if (!model_.Open(std::move(request))) {
        return false;
    }
    open_atomic_.store(true, std::memory_order_release);
    ApplyVisibleState();
    return true;
}

bool ConfirmOverlay::OnModalKey(const KeyEvent& key) {
    std::function<void()> cb;
    const auto outcome = model_.HandleKey(key, &cb);
    if (outcome == ConfirmModalModel::KeyOutcome::kIgnored) {
        return false;
    }
    if (outcome == ConfirmModalModel::KeyOutcome::kConfirmed ||
        outcome == ConfirmModalModel::KeyOutcome::kCancelled) {
        HideVisual();
        if (cb) {
            cb();
        }
    }
    return true;
}

void ConfirmOverlay::OnModalTick() {
    if (!model_.IsOpen()) {
        return;
    }
    std::function<void()> cb;
    if (model_.OnTickSecond(&cb)) {
        HideVisual();
        if (cb) {
            cb();
        }
        return;
    }
    UpdateCountdownLabel();
}

void ConfirmOverlay::ApplyVisibleState() {
    const auto& req = model_.request();
    title_text_ = req.title;
    body_text_ = req.body;
    last_countdown_text_.clear();
    if (root_ == nullptr) {
        visible_ = true;
        return;
    }
    lv_label_set_text(title_label_, title_text_.c_str());
    lv_label_set_text(body_label_, body_text_.c_str());
    lv_label_set_text(confirm_label_, req.confirm_hint.c_str());
    lv_label_set_text(cancel_label_, req.cancel_hint.c_str());
    UpdateCountdownLabel();
    lv_obj_remove_flag(root_, LV_OBJ_FLAG_HIDDEN);
    visible_ = true;
}

void ConfirmOverlay::UpdateCountdownLabel() {
    if (countdown_label_ == nullptr) {
        return;
    }
    std::string text;
    if (model_.IsOpen() && model_.request().timeout_seconds > 0) {
        char buf[16];
        std::snprintf(buf, sizeof(buf), "%us",
                      static_cast<unsigned>(model_.remaining_seconds()));
        text = buf;
    }
    if (text == last_countdown_text_) {
        return;
    }
    last_countdown_text_ = text;
    lv_label_set_text(countdown_label_, text.c_str());
}

void ConfirmOverlay::HideVisual() {
    open_atomic_.store(false, std::memory_order_release);
    visible_ = false;
    title_text_.clear();
    body_text_.clear();
    last_countdown_text_.clear();
    if (root_ != nullptr) {
        lv_obj_add_flag(root_, LV_OBJ_FLAG_HIDDEN);
    }
}

}  // namespace rlcd_ui
