// 录音机页（工单 16）。布局与键位契约见 recorder_page.h 头注释；
// WAV 头/序号/守卫/格式化全部在 recorder_model.cc（宿主可测，断言见
// ui/tests/test_framework.cc 工单 16 节、渲染快照断言见 sim/tests/test_sim_render.cc）。
//
// 字体复用固件已链接的字体（体积零增长）：
// - alibaba_black_64：录音走时数字（番茄钟页同款，symbols 0-9 : -）
// - font_uni16_global：GB2312 一级∪UI 补字（工单 47 全局资产）
#include "ui/apps/recorder_page.h"

#include <cstdio>
#include <cstring>

LV_FONT_DECLARE(alibaba_black_64);
LV_FONT_DECLARE(font_uni16_global);  // 工单 47 R2：全局 Unifont

namespace rlcd_ui {
namespace {

constexpr int kScrW = 400;
constexpr int kScrH = 300;
constexpr int kRowH = 24;
constexpr int kRowX = 20;
constexpr int kRowW = 360;
constexpr int kFirstRowY = 32;

lv_obj_t* MakeLabel(lv_obj_t* parent, const lv_font_t* font, const char* text) {
    lv_obj_t* label = lv_label_create(parent);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, lv_color_white(), 0);
    lv_label_set_text(label, text);
    return label;
}

}  // namespace

RecorderPage::RecorderPage(const AppContext& ctx, RecorderSource* source)
    : ctx_(ctx), source_(source), chrome_(ctx) {
    BindRhythm();
}

void RecorderPage::BindRhythm() {
    // DeleteRhythm 统一节奏（工单 04 组件，spec 终稿）：长按 KEY 进待删（行闪烁）
    // → 再长按 KEY 真删 → BOOT 短按取消 → 4s 自动取消。闸门：仅文件行可进待删
    //（动作行的 KEY 长按 = 开始录音，归页面语义）。
    rhythm_.on_enter_pending = [this] { Refresh(); };
    rhythm_.on_cancel = [this] { Refresh(); };
    rhythm_.on_confirm = [this] { DeleteSelected(); };
    rhythm_.can_enter = [this] {
        return selected_ >= 1 && selected_ - 1 < static_cast<int>(entries_.size());
    };
}

void RecorderPage::Build(lv_obj_t* parent) {
    // 视图可见性不变量（工单 37 缺陷 1）：Build 建立"列表可见/录音隐藏"的控件
    // 默认态，rec_view_ 差分位必须同步复位——否则录音中驱逐重建后 stale true
    // 使 Refresh 的差分判定（want != rec_view_）跳过可见性恢复，录音视图永不
    // 再显示（用户只见空列表，manager 侧录音照常进行）。对位 MusicPage OnEnter
    // 的视图重仲裁先例：视图态随控件树重建，绝不跨 Destroy 沿用。
    rec_view_ = false;
    root_ = lv_obj_create(parent);
    lv_obj_set_size(root_, kScrW, kScrH);
    lv_obj_set_pos(root_, 0, 0);
    lv_obj_set_style_bg_opa(root_, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(root_, lv_color_black(), 0);
    lv_obj_set_style_border_width(root_, 0, 0);
    lv_obj_set_style_pad_all(root_, 0, 0);
    lv_obj_set_style_radius(root_, 0, 0);
    lv_obj_remove_flag(root_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(root_, LV_OBJ_FLAG_HIDDEN);

    // ===== 列表视图容器 =====
    list_root_ = lv_obj_create(root_);
    lv_obj_set_size(list_root_, kScrW, kScrH);
    lv_obj_set_pos(list_root_, 0, 0);
    lv_obj_set_style_bg_opa(list_root_, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(list_root_, 0, 0);
    lv_obj_set_style_pad_all(list_root_, 0, 0);
    lv_obj_remove_flag(list_root_, LV_OBJ_FLAG_SCROLLABLE);

    // 动作行 + 6 文件行（行高 24；选中行反白，listdemo 同款视觉）
    // 工单 46：标题"录音机"迁到 PageChrome 状态栏中区，顶带让位反色状态栏。
    for (int i = 0; i < kMaxRows; ++i) {
        lv_obj_t* label = lv_label_create(list_root_);
        lv_obj_set_style_text_font(label, &font_uni16_global, 0);
        lv_obj_set_size(label, kRowW, kRowH);
        lv_obj_set_pos(label, kRowX, kFirstRowY + kRowH * i);
        lv_obj_set_style_pad_hor(label, 6, 0);
        lv_obj_set_style_pad_ver(label, 3, 0);
        lv_obj_set_style_radius(label, 4, 0);
        lv_label_set_long_mode(label, LV_LABEL_LONG_CLIP);
        lv_label_set_text(label, "");
        row_labels_[i] = label;
    }

    status_label_ = MakeLabel(list_root_, &font_uni16_global, " ");
    lv_obj_set_size(status_label_, 380, 20);
    lv_obj_set_pos(status_label_, 10, 204);
    lv_label_set_long_mode(status_label_, LV_LABEL_LONG_CLIP);

    // ===== 录音视图容器（初始隐藏；状态行/提示与列表视图各持一份） =====
    rec_root_ = lv_obj_create(root_);
    lv_obj_set_size(rec_root_, kScrW, kScrH);
    lv_obj_set_pos(rec_root_, 0, 0);
    lv_obj_set_style_bg_opa(rec_root_, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(rec_root_, 0, 0);
    lv_obj_set_style_pad_all(rec_root_, 0, 0);
    lv_obj_remove_flag(rec_root_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(rec_root_, LV_OBJ_FLAG_HIDDEN);

    rec_state_label_ = MakeLabel(rec_root_, &font_uni16_global, "录音中");
    lv_obj_set_width(rec_state_label_, kScrW);
    lv_obj_set_style_text_align(rec_state_label_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(rec_state_label_, 0, 36);

    rec_rec_label_ = MakeLabel(rec_root_, &font_uni16_global, "REC");
    lv_obj_set_pos(rec_rec_label_, 30, 70);

    rec_time_label_ = MakeLabel(rec_root_, &alibaba_black_64, "00:00");
    lv_obj_set_width(rec_time_label_, kScrW);
    lv_obj_set_style_text_align(rec_time_label_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(rec_time_label_, 0, 84);

    rec_cap_label_ = MakeLabel(rec_root_, &font_uni16_global, "上限 10:00 · 到时自动保存");
    lv_obj_set_width(rec_cap_label_, kScrW);
    lv_obj_set_style_text_align(rec_cap_label_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(rec_cap_label_, 0, 160);

    // 电平条：白描边黑轨 + 白填充（1-bit 屏上即空心条内白色段伸缩）
    rec_level_bar_ = lv_bar_create(rec_root_);
    lv_obj_set_size(rec_level_bar_, 320, 16);
    lv_obj_set_pos(rec_level_bar_, 40, 182);
    lv_bar_set_range(rec_level_bar_, 0, 100);
    lv_bar_set_value(rec_level_bar_, 0, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(rec_level_bar_, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(rec_level_bar_, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(rec_level_bar_, 1, 0);
    lv_obj_set_style_border_color(rec_level_bar_, lv_color_white(), 0);
    lv_obj_set_style_radius(rec_level_bar_, 2, 0);
    lv_obj_set_style_pad_all(rec_level_bar_, 2, 0);
    lv_obj_set_style_bg_color(rec_level_bar_, lv_color_white(), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(rec_level_bar_, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_radius(rec_level_bar_, 1, LV_PART_INDICATOR);

    rec_status_label_ = MakeLabel(rec_root_, &font_uni16_global, " ");
    lv_obj_set_size(rec_status_label_, 380, 20);
    lv_obj_set_pos(rec_status_label_, 10, 204);
    lv_label_set_long_mode(rec_status_label_, LV_LABEL_LONG_CLIP);

    // 250ms 页内定时器：REC/待删闪烁 + 走时/电平/播放进度（OnEnter 恢复）。
    // 回调在 lv_timer_handler 内执行（真机 = lvgl_port 持锁任务），页面不自锁。
    tick_timer_.Create(&RecorderPage::TickTimerCb, kTickPeriodMs, this);  // 建后即暂停

    // 工单 46：反色状态栏（中区="录音机"）+ 5×7 提示行（随视图切换，见 Refresh）。
    // 最后构建：盖在 list_root_/rec_root_ 两棵全屏透明视图子树之上。
    chrome_.SetCenterMode(PageChrome::Center::kCustom);
    chrome_.SetCenterText("录音机");
    chrome_.Build(root_, kPageId, kSemList);
}

void RecorderPage::OnEnter() {
    if (root_ == nullptr) {
        return;  // 框架保证 Build 先于 OnEnter；防御式判空
    }
    lv_obj_remove_flag(root_, LV_OBJ_FLAG_HIDDEN);
    ReloadList();  // 低频 IO：进页刷新文件列表（含后台录音期间新增的条目）
    tick_timer_.OnEnter();
    Refresh();
    // 进场自检日志（工单 37，对位 MenuPage "enter:" 先例）：view=逻辑视图位，
    // visible=录音子树实际可见性——两者必须一致；不一致 = 跨驱逐重建的视图
    // 可见性映射缺陷签名（串口复现脚本 scripts/t37_repro.py 断言此行）。
    const int visible =
        (rec_root_ != nullptr && !lv_obj_has_flag(rec_root_, LV_OBJ_FLAG_HIDDEN)) ? 1 : 0;
    UiLogf(ctx_.log, LogLevel::kInfo, "RecorderPage", "enter: view=%d visible=%d entries=%u",
           rec_view_ ? 1 : 0, visible, static_cast<unsigned>(entries_.size()));
}

void RecorderPage::OnLeave() {
    if (root_ != nullptr) {
        lv_obj_add_flag(root_, LV_OBJ_FLAG_HIDDEN);
    }
    tick_timer_.OnLeave();
    rhythm_.Reset();  // 离开页面静默退出待删态（不触发回调画已隐藏控件）
    // 决策（工单 16）：回放随页面退出而停止；录音是后台业务态（source/manager
    // 持有），离开页面继续录——ChatFlow 自动进对话页时录音仅被暂停策略接管。
    if (source_ != nullptr) {
        const RecorderSnapshot snap = source_->GetSnapshot();
        if (snap.state == RecorderState::kPlaying) {
            source_->StopPlayback();
        }
    }
}

// 工单 23 常驻内存预算：销毁两棵视图子树（root_ 级联）+ tick 定时器；
// entries_/selected_ 是逻辑状态（初始化在构造函数），跨销毁重建保持。
bool RecorderPage::Destroy() {
    tick_timer_.Destroy();
    if (root_ != nullptr) {
        lv_obj_delete(root_);  // 级联销毁 list_root_/rec_root_ 及全部控件
        root_ = nullptr;
    }
    list_root_ = nullptr;
    rec_root_ = nullptr;
    for (lv_obj_t*& row : row_labels_) {
        row = nullptr;
    }
    status_label_ = nullptr;
    rec_state_label_ = nullptr;
    rec_rec_label_ = nullptr;
    rec_time_label_ = nullptr;
    rec_cap_label_ = nullptr;
    rec_level_bar_ = nullptr;
    rec_status_label_ = nullptr;
    chrome_.Destroy();
    last_level_ = -1;  // 清"变化才写"缓存（重建后首帧必须全量写）
    return true;
}

bool RecorderPage::OnKey(const KeyEvent& key) {
    const uint32_t now = NowMs();

    // ===== 录音视图：仅 KEY 长按（停止并保存）本页消费 =====
    // BOOT 长按（回主菜单）/ BOOT 双击（对话→自动暂停录音）走全局兜底。
    if (rec_view_) {
        if (key.key == Key::kUser && key.action == KeyAction::kLongPress) {
            StopAndSave();
            return true;
        }
        return false;
    }

    // ===== 列表视图 =====
    // 删除节奏优先：文件行的进待删/确认/BOOT 短按取消都被节奏消费；
    // 动作行经 can_enter 闸门拒绝，落到下面的页面语义（开始录音）。
    if (rhythm_.OnKey(key, now)) {
        return true;
    }

    const int rows = 1 + static_cast<int>(entries_.size());
    if (key.action == KeyAction::kShortPress) {
        if (key.key == Key::kBoot) {
            selected_ = (selected_ + 1) % rows;  // 下一项（环绕）
            Refresh();
            return true;
        }
        if (key.key == Key::kUser) {
            selected_ = (selected_ + rows - 1) % rows;  // 上一项
            Refresh();
            return true;
        }
    }
    if (key.key == Key::kUser && key.action == KeyAction::kLongPress && selected_ == 0) {
        StartRecordingAction();  // 动作行：开始录音（文件行已被节奏消费）
        return true;
    }
    if (key.key == Key::kUser && key.action == KeyAction::kDoubleClick) {
        TogglePlayback();  // 播放/停止播放选中文件（KEY 双击框架原为预留）
        return true;
    }
    // BOOT 长按（返回）/ BOOT 双击（AI 对话）/ 原始事件：不消费 → 全局兜底。
    return false;
}

void RecorderPage::OnRedraw() {
    const uint32_t now = NowMs();
    rhythm_.Tick(now);  // 4s 超时兜底（250ms 定时器在待删态更快 Tick，这里保底）
    Refresh();
}

void RecorderPage::StartRecordingAction() {
    std::string message;
    if (source_ != nullptr) {
        // false = 被拒（无卡/空间不足/序号满/忙碌），原因进快照 message → 状态行
        source_->StartRecording(&message);
    }
    Refresh();  // 成功 → 快照 kRecording → 切录音视图；失败 → 列表状态行提示
}

void RecorderPage::StopAndSave() {
    if (source_ != nullptr) {
        source_->StopRecording();
    }
    Refresh();  // 快照回 idle → 切回列表视图（ReloadList 带出新条目）
}

void RecorderPage::TogglePlayback() {
    if (source_ == nullptr) {
        return;
    }
    const RecorderSnapshot snap = source_->GetSnapshot();
    if (snap.state == RecorderState::kPlaying) {
        source_->StopPlayback();
    } else if (snap.state == RecorderState::kIdle && selected_ >= 1 &&
               selected_ - 1 < static_cast<int>(entries_.size())) {
        std::string message;
        source_->PlayRecording(static_cast<size_t>(selected_ - 1), &message);
    }
    Refresh();
}

void RecorderPage::DeleteSelected() {
    if (source_ != nullptr && selected_ >= 1 &&
        selected_ - 1 < static_cast<int>(entries_.size())) {
        source_->DeleteRecording(static_cast<size_t>(selected_ - 1));
    }
    ReloadList();
    const int rows = 1 + static_cast<int>(entries_.size());
    if (selected_ >= rows) {
        selected_ = rows - 1;  // 删的是尾部行时选中位回退（动作行保底 0）
    }
    Refresh();
}

void RecorderPage::ReloadList() {
    if (source_ == nullptr) {
        entries_.clear();
        return;
    }
    entries_ = source_->ListRecordings();  // 低频 IO（进页/收尾/删除后）
}

void RecorderPage::Refresh() {
    if (root_ == nullptr || source_ == nullptr) {
        return;
    }
    const RecorderSnapshot snap = source_->GetSnapshot();

    // 视图切换：录音/暂停 → 录音视图；空闲/播放 → 列表视图。
    // 上限自动收尾（source 侧 Tick 判定）会让快照回 idle → 自动切回列表。
    const bool want_rec_view =
        (snap.state == RecorderState::kRecording || snap.state == RecorderState::kPaused);
    if (want_rec_view != rec_view_) {
        rec_view_ = want_rec_view;
        if (list_root_ != nullptr) {
            if (rec_view_) {
                lv_obj_add_flag(list_root_, LV_OBJ_FLAG_HIDDEN);
            } else {
                lv_obj_remove_flag(list_root_, LV_OBJ_FLAG_HIDDEN);
            }
        }
        if (rec_root_ != nullptr) {
            if (rec_view_) {
                lv_obj_remove_flag(rec_root_, LV_OBJ_FLAG_HIDDEN);
            } else {
                lv_obj_add_flag(rec_root_, LV_OBJ_FLAG_HIDDEN);
            }
        }
        if (!rec_view_) {
            ReloadList();  // 录音收尾回列表：带出新条目
            last_level_ = -1;
        }
    }

    if (rec_view_) {
        RefreshRecording(snap);
        chrome_.SetKeySemantics(kPageId, kSemRec);
    } else {
        RefreshList(snap);
        // 工单 43 R2/54：待删态提示行+文字牌切节奏语义（250ms 轮询自动回切）
        chrome_.SetKeySemantics(kPageId,
                                rhythm_.pending() ? DeleteRhythm::kPendingSem : kSemList);
    }
    chrome_.Refresh();  // 工单 46：状态栏三区刷新（时间/中区标题/WiFi+电量）
}

void RecorderPage::RefreshList(const RecorderSnapshot& snap) {
    if (list_root_ == nullptr) {
        return;
    }
    char buf[128];

    // 工单 46：状态栏中区 = 标题 + 条目数（"录音机 · N 条"）
    std::snprintf(buf, sizeof(buf), "录音机 · %u 条", static_cast<unsigned>(entries_.size()));
    chrome_.SetCenterText(buf);

    // 文件行滚动窗口：选中行保持可见
    const int file_sel = selected_ - 1;
    if (file_sel >= 0) {
        if (file_sel < window_start_) {
            window_start_ = file_sel;
        } else if (file_sel >= window_start_ + kFileRows) {
            window_start_ = file_sel - kFileRows + 1;
        }
    }
    if (window_start_ < 0) {
        window_start_ = 0;
    }

    const uint32_t now = NowMs();
    const bool blink_on = rhythm_.BlinkVisible(now);
    for (int i = 0; i < kMaxRows; ++i) {
        lv_obj_t* label = row_labels_[i];
        if (label == nullptr) {
            continue;
        }
        bool invert = false;
        if (i == 0) {
            // 动作行：录音忙碌时置文案（不可用态由 StartRecording 拒绝并提示）
            std::snprintf(buf, sizeof(buf), "%s 开始录音", selected_ == 0 ? ">" : " ");
            invert = (selected_ == 0) && (!rhythm_.pending() || blink_on);
        } else {
            const int idx = window_start_ + (i - 1);
            if (idx >= static_cast<int>(entries_.size())) {
                SetLabelIfChanged(label, "");
                lv_obj_set_style_bg_opa(label, LV_OPA_TRANSP, 0);
                continue;
            }
            const RecordingEntry& e = entries_[static_cast<size_t>(idx)];
            std::snprintf(buf, sizeof(buf), "%s %s %s %s",
                          (selected_ == i) ? ">" : " ", e.name.c_str(),
                          RecorderModel::FormatDuration(e.duration_seconds).c_str(),
                          RecorderModel::FormatSize(e.size_bytes).c_str());
            invert = (selected_ == i) && (!rhythm_.pending() || blink_on);
        }
        SetLabelIfChanged(label, buf);
        // 选中行反白；待删态随闪烁相位交替（1-bit 屏上即行闪烁，listdemo 同款）
        lv_obj_set_style_bg_opa(label, invert ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_set_style_bg_color(label, lv_color_white(), 0);
        lv_obj_set_style_text_color(label, invert ? lv_color_black() : lv_color_white(), 0);
    }

    // 状态行优先级：播放进度 > 最近消息 > 空列表/无卡引导
    //（工单 43 R2：待删提示改由底部提示行承载，行内不再重复节奏文案）
    if (snap.state == RecorderState::kPlaying &&
               snap.track_index >= 0 &&
               snap.track_index < static_cast<int>(entries_.size())) {
        const RecordingEntry& e = entries_[static_cast<size_t>(snap.track_index)];
        std::string line = std::string("播放 ") + e.name + " " +
                           RecorderModel::FormatDuration(snap.elapsed_ms / 1000) + "/" +
                           RecorderModel::FormatDuration(snap.total_ms / 1000) +
                           "  KEY双击=停止";
        SetLabelIfChanged(status_label_, line.c_str());
    } else if (!snap.message.empty()) {
        SetLabelIfChanged(status_label_, snap.message.c_str());
    } else if (entries_.empty()) {
        SetLabelIfChanged(status_label_,
                          snap.sd_available ? "暂无录音 · KEY长按开始" : "无 SD 卡 · 无法录音");
    } else if (!snap.sd_available) {
        SetLabelIfChanged(status_label_, "无 SD 卡 · 无法录音");
    } else {
        SetLabelIfChanged(status_label_, " ");
    }
}

void RecorderPage::RefreshRecording(const RecorderSnapshot& snap) {
    if (rec_root_ == nullptr) {
        return;
    }
    SetLabelIfChanged(rec_state_label_, RecorderModel::StateText(snap.state));

    // REC 闪烁标：录音态 250ms 隐现；暂停态常显 "||"（对话中让路的视觉提示）
    if (rec_rec_label_ != nullptr) {
        if (snap.state == RecorderState::kPaused) {
            SetLabelIfChanged(rec_rec_label_, "HOLD");
            lv_obj_remove_flag(rec_rec_label_, LV_OBJ_FLAG_HIDDEN);
        } else {
            SetLabelIfChanged(rec_rec_label_, "REC");
            if (blink_on_) {
                lv_obj_remove_flag(rec_rec_label_, LV_OBJ_FLAG_HIDDEN);
            } else {
                lv_obj_add_flag(rec_rec_label_, LV_OBJ_FLAG_HIDDEN);
            }
        }
    }

    char buf[32];
    std::snprintf(buf, sizeof(buf), "%s",
                  RecorderModel::FormatDuration(snap.elapsed_ms / 1000).c_str());
    SetLabelIfChanged(rec_time_label_, buf);

    // 电平条（变化才写；暂停/空闲归零）
    if (rec_level_bar_ != nullptr) {
        int level = snap.level;
        if (level < 0) level = 0;
        if (level > 100) level = 100;
        if (level != last_level_) {
            last_level_ = level;
            lv_bar_set_value(rec_level_bar_, level, LV_ANIM_OFF);
        }
    }

    if (!snap.message.empty()) {
        SetLabelIfChanged(rec_status_label_, snap.message.c_str());
    } else {
        SetLabelIfChanged(rec_status_label_, " ");
    }
}

void RecorderPage::SetLabelIfChanged(lv_obj_t* label, const char* text) {
    if (label == nullptr || text == nullptr) {
        return;
    }
    if (std::strcmp(lv_label_get_text(label), text) == 0) {
        return;  // 值未变不触碰控件——避免无谓脏区 → 1-bit 整屏推送
    }
    lv_label_set_text(label, text);
}

uint32_t RecorderPage::NowMs() const {
    return ctx_.clock != nullptr ? ctx_.clock->Millis() : 0;
}

void RecorderPage::TickTimerCb(lv_timer_t* timer) {
    auto* self = static_cast<RecorderPage*>(lv_timer_get_user_data(timer));
    if (self == nullptr || self->root_ == nullptr) {
        return;
    }
    self->blink_on_ = !self->blink_on_;         // REC/待删闪烁相位（250ms 半周期）
    self->rhythm_.Tick(self->NowMs());          // 待删 4s 超时精确判定
    self->Refresh();                            // 走时/电平/播放进度/视图切换
}

}  // namespace rlcd_ui
