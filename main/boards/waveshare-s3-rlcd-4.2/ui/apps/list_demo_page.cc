// 列表删除节奏演示页（工单 04）。布局（400×300 反射屏，黑底白字，选中行反白）：
// ┌────────────────────────────────────┐
// │ 列表演示 · 5 项                      │
// │  ▶ 晨跑 30 分钟   ← 选中行反白       │
// │    买牛奶                            │
// │    写周报                            │
// │    给植物浇水                         │
// │    读一章书                           │
// │ （待删时此行变为节奏提示）              │
// │  BOOT短按=下一项 KEY短按=上一项        │
// │  KEY长按=删除 BOOT长按=回主菜单 双击=对话│
// └────────────────────────────────────┘
// 字体复用固件已链接的 font_uni16_global（体积零增长，与 hello 页同款）。
#include "ui/apps/list_demo_page.h"

#include <cstdio>

#include "ui/framework/key_semantics.h"

LV_FONT_DECLARE(font_uni16_global);  // 工单 47 R2：全局 Unifont

namespace rlcd_ui {
namespace {

// 语义标签（工单 54 单一事实源）：教学示范页保留行内 16px 中文文案，
// 文字牌取词走 KeySemanticsBoard（KEY 长按=删除节奏 / BOOT 长按=回主菜单兜底 /
// BOOT 双击=AI 对话；待删态在 RefreshList 切 kPendingSem）。
constexpr KeySemantics kSem{
    /*lead=*/nullptr, /*boot_long=*/"menu", /*user_long=*/"del",
    /*boot_double=*/"chat", /*user_double=*/nullptr, /*tail=*/nullptr};

}  // namespace

void ListDemoPage::BindRhythm() {
    // DeleteRhythm 回调 = 本页的数据/视觉动作（组件本身纯逻辑，见 framework/delete_rhythm.h）
    rhythm_.on_enter_pending = [this] { RefreshList(); };
    rhythm_.on_cancel = [this] { RefreshList(); };
    rhythm_.on_confirm = [this] { DeleteSelected(); };
    rhythm_.can_enter = [this] { return !items_.empty(); };
}

void ListDemoPage::Build(lv_obj_t* parent) {
    root_ = lv_obj_create(parent);
    lv_obj_set_size(root_, 400, 300);
    lv_obj_set_pos(root_, 0, 0);
    lv_obj_set_style_bg_opa(root_, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(root_, lv_color_black(), 0);
    lv_obj_set_style_border_width(root_, 0, 0);
    lv_obj_set_style_pad_all(root_, 0, 0);
    lv_obj_remove_flag(root_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(root_, LV_OBJ_FLAG_HIDDEN);

    title_label_ = lv_label_create(root_);
    lv_obj_set_style_text_font(title_label_, &font_uni16_global, 0);
    lv_obj_set_style_text_color(title_label_, lv_color_white(), 0);
    lv_obj_set_pos(title_label_, 30, 10);
    lv_label_set_text(title_label_, "列表演示");

    // 固定 5 行槽位：行高 26、间距 2；列表变短时多余槽位清空
    for (int i = 0; i < kMaxRows; ++i) {
        lv_obj_t* label = lv_label_create(root_);
        lv_obj_set_style_text_font(label, &font_uni16_global, 0);
        lv_obj_set_size(label, 340, 26);
        lv_obj_set_pos(label, 30, 40 + 28 * i);
        lv_obj_set_style_pad_hor(label, 6, 0);
        lv_obj_set_style_pad_ver(label, 3, 0);
        lv_obj_set_style_radius(label, 4, 0);
        lv_label_set_long_mode(label, LV_LABEL_LONG_CLIP);
        lv_label_set_text(label, "");
        row_labels_[i] = label;
    }

    status_label_ = lv_label_create(root_);
    lv_obj_set_style_text_font(status_label_, &font_uni16_global, 0);
    lv_obj_set_style_text_color(status_label_, lv_color_white(), 0);
    lv_obj_set_size(status_label_, 380, 20);
    lv_obj_set_pos(status_label_, 10, 190);
    lv_label_set_text(status_label_, " ");

    lv_obj_t* hint1 = lv_label_create(root_);
    lv_obj_set_style_text_font(hint1, &font_uni16_global, 0);
    lv_obj_set_style_text_color(hint1, lv_color_white(), 0);
    lv_obj_set_pos(hint1, 30, 232);
    lv_label_set_text(hint1, "BOOT短按=下一项  KEY短按=上一项");

    lv_obj_t* hint2 = lv_label_create(root_);
    lv_obj_set_style_text_font(hint2, &font_uni16_global, 0);
    lv_obj_set_style_text_color(hint2, lv_color_white(), 0);
    lv_obj_set_pos(hint2, 30, 258);
    lv_label_set_text(hint2, "KEY长按=删除  BOOT长按=回主菜单  双击=对话");

    // 闪烁定时器：半周期 250ms（与 DeleteRhythm::BlinkVisible 相位同源）。
    // 回调在 lv_timer_handler 内执行（真机 = lvgl_port 持锁任务；模拟器 = Step），
    // 页面不自锁（框架契约）。非待删态零画面操作。
    blink_timer_.Create(&ListDemoPage::BlinkTimerCb, DeleteRhythm::kBlinkHalfPeriodMs,
                        this);  // 建后即暂停（PageTickTimer，工单 34）

    // 演示数据不在此初始化：items_/selected_ 是逻辑状态，初始化在构造函数，
    // 跨销毁重建保持（Build 可重入契约，工单 23）。
}

void ListDemoPage::OnEnter() {
    if (root_ == nullptr) {
        return;  // 框架保证 Build 先于 OnEnter；防御式判空
    }
    lv_obj_remove_flag(root_, LV_OBJ_FLAG_HIDDEN);
    blink_timer_.OnEnter();
    RefreshList();
}

void ListDemoPage::OnLeave() {
    if (root_ != nullptr) {
        lv_obj_add_flag(root_, LV_OBJ_FLAG_HIDDEN);
    }
    blink_timer_.OnLeave();
    rhythm_.Reset();  // 离开页面静默退出待删态（不触发回调画已隐藏控件）
}

// 工单 23 常驻内存预算：销毁对象树 + 删除闪烁定时器（Build 可重入：重建会再建）。
// items_/selected_ 是逻辑状态（初始化在构造函数），跨销毁重建保持——
// 重进页面不"复活"已删条目、选中位不跳回。
bool ListDemoPage::Destroy() {
    blink_timer_.Destroy();
    if (root_ != nullptr) {
        lv_obj_delete(root_);
        root_ = nullptr;
    }
    title_label_ = nullptr;
    for (lv_obj_t*& row : row_labels_) {
        row = nullptr;
    }
    status_label_ = nullptr;
    return true;
}

bool ListDemoPage::OnKey(const KeyEvent& key) {
    const uint32_t now = NowMs();

    // 删除节奏优先：进待删/确认/BOOT 短按取消都被节奏消费
    if (rhythm_.OnKey(key, now)) {
        return true;
    }
    // 走到这里：节奏未消费。若节奏刚被其它语义键取消，on_cancel 已刷新画面；
    // 该键继续按页面语义处理（放行）。

    if (key.action == KeyAction::kShortPress && !items_.empty()) {
        const int n = static_cast<int>(items_.size());
        if (key.key == Key::kBoot) {
            selected_ = (selected_ + 1) % n;  // 下一项
            RefreshList();
            return true;
        }
        if (key.key == Key::kUser) {
            selected_ = (selected_ + n - 1) % n;  // 上一项
            RefreshList();
            return true;
        }
        return false;
    }

    // BOOT 长按（返回）/ BOOT 双击（AI 对话）/ KEY 长按（列表空时被闸门拒绝）/
    // KEY 双击（预留）/ 原始事件：不消费 → 路由全局兜底或静默丢弃。
    return false;
}

void ListDemoPage::OnRedraw() {
    const uint32_t now = NowMs();
    rhythm_.Tick(now);  // 4s 超时兜底（闪烁定时器在待删态会更快 Tick，这里保底）
    RefreshList();
}

void ListDemoPage::DeleteSelected() {
    if (items_.empty()) {
        return;
    }
    if (selected_ >= 0 && selected_ < static_cast<int>(items_.size())) {
        items_.erase(items_.begin() + selected_);
    }
    if (selected_ >= static_cast<int>(items_.size())) {
        selected_ = items_.empty() ? 0 : static_cast<int>(items_.size()) - 1;
    }
    RefreshList();
}

void ListDemoPage::RefreshList() {
    if (root_ == nullptr) {
        return;
    }
    const uint32_t now = NowMs();
    // 工单 54：待删态语义切换（长按 KEY 文字牌 "DEL"→"DELETE"，提示同源）
    KeySemanticsBoard::Instance().Publish(
        kPageId, rhythm_.pending() ? DeleteRhythm::kPendingSem : kSem);

    char buf[96];
    std::snprintf(buf, sizeof(buf), "列表演示 · %u 项", static_cast<unsigned>(items_.size()));
    lv_label_set_text(title_label_, buf);

    const bool blink_on = rhythm_.BlinkVisible(now);
    for (int i = 0; i < kMaxRows; ++i) {
        lv_obj_t* label = row_labels_[i];
        if (label == nullptr) {
            continue;
        }
        if (i >= static_cast<int>(items_.size())) {
            lv_label_set_text(label, "");
            lv_obj_set_style_bg_opa(label, LV_OPA_TRANSP, 0);
            continue;
        }
        const bool sel = (i == selected_);
        std::snprintf(buf, sizeof(buf), "%s %s", sel ? ">" : " ", items_[i].c_str());
        lv_label_set_text(label, buf);
        // 选中行反白；待删态随闪烁相位在"反白/正常"间交替（1-bit 屏上即行闪烁）
        const bool invert = sel && (!rhythm_.pending() || blink_on);
        lv_obj_set_style_bg_opa(label, invert ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_set_style_bg_color(label, lv_color_white(), 0);
        lv_obj_set_style_text_color(label, invert ? lv_color_black() : lv_color_white(), 0);
    }

    if (rhythm_.pending()) {
        // 47 R2 B4 审视：修剪孤行换行（旧串 384px 顶满容器宽，"消"落第二行）
        lv_label_set_text(status_label_, "待删：再长按KEY=确认 BOOT=取消 4s自动取消");
    } else if (items_.empty()) {
        lv_label_set_text(status_label_, "列表已空");
    } else {
        lv_label_set_text(status_label_, " ");
    }
}

uint32_t ListDemoPage::NowMs() const {
    return ctx_.clock != nullptr ? ctx_.clock->Millis() : 0;
}

void ListDemoPage::BlinkTimerCb(lv_timer_t* timer) {
    auto* self = static_cast<ListDemoPage*>(lv_timer_get_user_data(timer));
    if (self == nullptr || self->root_ == nullptr || !self->rhythm_.pending()) {
        return;  // 非待删态零操作
    }
    self->rhythm_.Tick(self->NowMs());  // 超时判定比 1Hz OnRedraw 更精确
    self->RefreshList();                // 闪烁相位翻转
}

}  // namespace rlcd_ui
