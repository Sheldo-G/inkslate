// 备忘 App 实现（工单 43）。契约见 memo_page.h 头注释。
//
// 数据源 = AppContext::memo（MemoStore 服务）：真机 NvsMemoStore（NVS
// ns="memo"），模拟器 MockMemo。250ms 轮询重读 + 签名比较（语音/Web 页/
// 串口三入口的后台变更自动上屏，无需逐口接线失效通知；store List() 是
// 互斥缓存快照，只读纪律 §2.2）。
#include "ui/apps/memo_page.h"

#include <cstdio>

#include "ui/apps/memo_model.h"

LV_FONT_DECLARE(font_uni16_global);  // 工单 47 R2：全局 Unifont

namespace rlcd_ui {
namespace {

const std::string kEmptyRow;

// 行反白（选中/待删闪烁）：白底黑字整行（1-bit 统一视觉语义）
void SetRowInverted(lv_obj_t* row, bool inverted) {
    lv_obj_set_style_bg_opa(row, inverted ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    lv_obj_set_style_text_color(row, inverted ? lv_color_black() : lv_color_white(), 0);
}

}  // namespace

// 构造时绑定删除节奏回调（数据/视觉动作在页面，节奏判定在组件——§2.5 集成模式。
// 工单 43 R2 批注 1：待删引导只由底部提示行承载——RefreshRows 内按
// rhythm_.pending() 切 DeleteRhythm::kPendingHint / kHintText，行内状态行
// 不再重复节奏文案。）
MemoPage::MemoPage(const AppContext& ctx) : ctx_(ctx), chrome_(ctx) {
    rhythm_.on_enter_pending = [this] {
        RefreshRows();  // 开始闪烁选中行 + 提示行切待删文案
    };
    rhythm_.on_cancel = [this] {
        SetStatus("");
        RefreshRows();  // 停止闪烁 + 提示行回切
    };
    rhythm_.on_confirm = [this] { DeleteSelected(); };  // 真删
    rhythm_.can_enter = [this] { return !items_.empty(); };  // 空列表闸门拒绝
}

void MemoPage::Build(lv_obj_t* parent) {
    root_ = lv_obj_create(parent);
    lv_obj_set_size(root_, 400, 300);
    lv_obj_set_pos(root_, 0, 0);
    lv_obj_set_style_bg_opa(root_, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(root_, lv_color_black(), 0);
    lv_obj_set_style_border_width(root_, 0, 0);
    lv_obj_set_style_pad_all(root_, 0, 0);
    lv_obj_remove_flag(root_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(root_, LV_OBJ_FLAG_HIDDEN);

    // 8 行全量列表（kMaxItems 上限 = 行数上限，零滚动窗口逻辑）
    for (size_t i = 0; i < kVisibleRows; ++i) {
        lv_obj_t* row = lv_label_create(root_);
        lv_obj_set_style_text_font(row, &font_uni16_global, 0);
        lv_obj_set_style_text_color(row, lv_color_white(), 0);
        lv_obj_set_size(row, 384, kRowH - 4);
        lv_obj_set_pos(row, 8, kRowY0 + static_cast<int>(i) * kRowH);
        lv_label_set_long_mode(row, LV_LABEL_LONG_CLIP);
        lv_label_set_text(row, "");
        lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);
        lv_obj_set_style_bg_color(row, lv_color_white(), 0);
        lv_obj_set_style_pad_hor(row, 4, 0);
        lv_obj_remove_flag(row, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(row, LV_OBJ_FLAG_HIDDEN);
        rows_[i] = row;
    }

    // 空态引导（两键打不了字：新增走语音/Web）
    empty_label_ = lv_label_create(root_);
    lv_obj_set_style_text_font(empty_label_, &font_uni16_global, 0);
    lv_obj_set_style_text_color(empty_label_, lv_color_white(), 0);
    lv_obj_set_size(empty_label_, 384, 64);
    lv_obj_set_pos(empty_label_, 8, 90);
    lv_obj_set_style_text_align(empty_label_, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(empty_label_, LV_LABEL_LONG_WRAP);
    lv_label_set_text(empty_label_, "暂无备忘\n语音说 记一下买牛奶\n或在 Web 配置页添加");
    lv_obj_add_flag(empty_label_, LV_OBJ_FLAG_HIDDEN);

    // 状态行（待删提示 / 操作结果文案）
    status_label_ = lv_label_create(root_);
    lv_obj_set_style_text_font(status_label_, &font_uni16_global, 0);
    lv_obj_set_style_text_color(status_label_, lv_color_white(), 0);
    lv_obj_set_size(status_label_, 384, 20);
    lv_obj_set_pos(status_label_, 8, 240);
    lv_label_set_long_mode(status_label_, LV_LABEL_LONG_CLIP);
    lv_label_set_text(status_label_, "");

    // PageChrome（工单 46）：反色状态栏中区 = "备忘 · N 条" + 5×7 提示行
    chrome_.SetCenterMode(PageChrome::Center::kCustom);
    chrome_.Build(root_, kPageId, kSem);

    poll_timer_.Create(&MemoPage::PollTimerCb, kPollPeriodMs, this);  // 建后即暂停
}

void MemoPage::OnEnter() {
    if (root_ == nullptr) {
        return;
    }
    lv_obj_remove_flag(root_, LV_OBJ_FLAG_HIDDEN);
    signature_.clear();  // 强制重读（离开期间语音/Web 可能已变更）
    Reload();
    chrome_.Refresh();   // 中区条数首帧即现（不等 1Hz）
    poll_timer_.OnEnter();
}

void MemoPage::OnLeave() {
    if (root_ != nullptr) {
        lv_obj_add_flag(root_, LV_OBJ_FLAG_HIDDEN);
    }
    poll_timer_.OnLeave();
    rhythm_.Reset();
}

bool MemoPage::Destroy() {
    poll_timer_.Destroy();
    rhythm_.Reset();
    chrome_.Destroy();
    if (root_ != nullptr) {
        lv_obj_delete(root_);
        root_ = nullptr;
    }
    for (size_t i = 0; i < kVisibleRows; ++i) {
        rows_[i] = nullptr;
        row_cache_[i].clear();
        row_inv_cache_[i] = false;
    }
    empty_label_ = nullptr;
    status_label_ = nullptr;
    signature_.clear();
    status_text_.clear();
    center_cache_.clear();
    return true;
}

bool MemoPage::OnKey(const KeyEvent& key) {
    // 删除节奏优先（§2.5 统一节奏；待删态其它语义键 = 取消并放行）
    if (rhythm_.OnKey(key, NowMs())) {
        return true;
    }
    if (items_.empty()) {
        return false;  // 空列表：短按无意义，长按/双击走全局兜底
    }
    if (key.action == KeyAction::kShortPress) {
        if (key.key == Key::kBoot) {
            selected_ = (selected_ + 1) % items_.size();  // 下一项（环绕）
            RefreshRows();
            return true;
        }
        if (key.key == Key::kUser) {
            selected_ = (selected_ + items_.size() - 1) % items_.size();  // 上一项
            RefreshRows();
            return true;
        }
    }
    if (key.action == KeyAction::kDoubleClick && key.key == Key::kUser) {
        ToggleDoneSelected();  // KEY 双击 = 完成勾选切换（工单 43 备忘 App 键位）
        return true;
    }
    return false;  // KEY 长按（删除节奏已由 rhythm_ 消费）之外的长按/双击 → 全局兜底
}

void MemoPage::OnRedraw() {
    rhythm_.Tick(NowMs());   // 4s 待删超时兜底（1Hz；250ms 轮询为主）
    chrome_.Refresh();       // 反色状态栏三区（中区条数 10s 电量缓存同款纪律）
    Reload();                // 后台变更（语音/串口/Web）分钟级兜底同步
}

void MemoPage::Reload() {
    // 重读 store（互斥缓存快照）+ 签名比较：内容/完成态/条数任一变化才刷行
    std::vector<MemoItem> items;
    if (ctx_.memo != nullptr && ctx_.memo->Ready()) {
        items = ctx_.memo->List();
    }
    std::string sig = std::to_string(items.size()) + "|";
    for (const MemoItem& item : items) {
        sig += item.done ? "x" : "-";
        sig += item.content;
        sig += "|";
    }
    if (sig == signature_) {
        return;  // 未变：零重排（250ms 轮询安全）
    }
    signature_ = sig;
    items_ = std::move(items);
    if (selected_ >= items_.size()) {
        selected_ = items_.empty() ? 0 : items_.size() - 1;  // 越界截断
    }

    // 状态栏中区条数（变化才写）
    char center[32];
    std::snprintf(center, sizeof(center), "备忘 · %d 条", static_cast<int>(items_.size()));
    if (center_cache_ != center) {
        center_cache_ = center;
        chrome_.SetCenterText(center_cache_.c_str());
    }
    RefreshRows();
}

void MemoPage::RefreshRows() {
    if (root_ == nullptr) {
        return;
    }
    const bool empty = items_.empty();
    if (empty_label_ != nullptr) {
        if (empty) {
            lv_obj_remove_flag(empty_label_, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(empty_label_, LV_OBJ_FLAG_HIDDEN);
        }
    }
    const bool blink = rhythm_.BlinkVisible(NowMs());
    for (size_t i = 0; i < kVisibleRows; ++i) {
        if (rows_[i] == nullptr) {
            continue;
        }
        if (i >= items_.size()) {
            if (!row_cache_[i].empty()) {
                row_cache_[i].clear();
                lv_label_set_text(rows_[i], "");
            }
            lv_obj_add_flag(rows_[i], LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        lv_obj_remove_flag(rows_[i], LV_OBJ_FLAG_HIDDEN);
        // 行文本："[x]/[ ] 内容"（MemoModel 单一格式化实现；预算 44 字节 ≈ 行宽）
        const std::string text = MemoModel::FormatAppLine(items_[i], 44);
        if (row_cache_[i] != text) {
            row_cache_[i] = text;
            lv_label_set_text(rows_[i], text.c_str());
        }
        // 反白 = 选中行；待删态闪烁（250ms 半周期，§2.5）
        bool inverted = (i == selected_);
        if (rhythm_.pending() && i == selected_) {
            inverted = blink;
        }
        if (row_inv_cache_[i] != inverted) {
            row_inv_cache_[i] = inverted;
            SetRowInverted(rows_[i], inverted);
        }
    }
    // 底部提示行：待删态切节奏语义（工单 43 R2 批注 1：引导只靠提示行；
    // 工单 54：语义标签同源——待删态长按 KEY 文字牌 = "DELETE"）
    chrome_.SetKeySemantics(kPageId, rhythm_.pending() ? DeleteRhythm::kPendingSem : kSem);
}

void MemoPage::SetStatus(const std::string& text) {
    if (status_text_ == text) {
        return;
    }
    status_text_ = text;
    if (status_label_ != nullptr) {
        lv_label_set_text(status_label_, status_text_.c_str());
    }
}

void MemoPage::ToggleDoneSelected() {
    if (ctx_.memo == nullptr || selected_ >= items_.size()) {
        return;
    }
    const bool now_done = !items_[selected_].done;
    if (ctx_.memo->SetDone(selected_, now_done)) {
        SetStatus(now_done ? "已完成（再双击可撤销）" : "已恢复为未完成");
        signature_.clear();  // 强制重读
        Reload();
    } else {
        SetStatus("操作失败，请重试");
    }
}

void MemoPage::DeleteSelected() {
    if (ctx_.memo == nullptr || selected_ >= items_.size()) {
        return;
    }
    const std::string content = items_[selected_].content;
    if (ctx_.memo->RemoveAt(selected_)) {
        SetStatus("已删除: " + content);
        signature_.clear();
        Reload();
    } else {
        SetStatus("删除失败，请重试");
    }
}

uint32_t MemoPage::NowMs() const {
    return ctx_.clock != nullptr ? ctx_.clock->Millis() : 0;
}

const std::string& MemoPage::row_text(size_t i) const {
    return i < kVisibleRows ? row_cache_[i] : kEmptyRow;
}

bool MemoPage::row_inverted(size_t i) const {
    return i < kVisibleRows && row_inv_cache_[i];
}

void MemoPage::PollTimerCb(lv_timer_t* timer) {
    auto* self = static_cast<MemoPage*>(lv_timer_get_user_data(timer));
    if (self == nullptr || self->root_ == nullptr ||
        lv_obj_has_flag(self->root_, LV_OBJ_FLAG_HIDDEN)) {
        return;
    }
    self->rhythm_.Tick(self->NowMs());  // 待删超时精确判定（§2.5）
    self->chrome_.Refresh();            // 中区条数随轮询同步（电量 10s 缓存内置）
    self->Reload();                     // 后台变更（语音/Web）自动上屏
    self->RefreshRows();                // 闪烁相位刷新
}

}  // namespace rlcd_ui
