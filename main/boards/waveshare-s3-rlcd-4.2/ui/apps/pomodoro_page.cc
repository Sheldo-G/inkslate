// 番茄钟页（工单 13）。布局与键位契约见 pomodoro_page.h 头注释；
// 文案/进度/格式化映射全部在 pomodoro_model.cc（宿主可测，断言见
// ui/tests/test_framework.cc 第 10 节、渲染快照断言见 sim/tests/test_sim_render.cc 第 9 节）。
//
// 字体复用固件已链接的字体（体积零增长）：
// - alibaba_black_64：倒计时数字（旧番茄钟页同款，symbols 0-9 : -）
// - font_uni16_global：GB2312 一级∪UI 补字（工单 47 全局资产）
#include "ui/apps/pomodoro_page.h"

#include <cstdio>
#include <cstring>

LV_FONT_DECLARE(alibaba_black_64);
LV_FONT_DECLARE(font_uni16_global);  // 工单 47 R2：全局 Unifont

namespace rlcd_ui {
namespace {

// 布局常量（400×300，见头文件布局图）
constexpr int kScrW = 400;
constexpr int kScrH = 300;
constexpr int kPad = 12;

constexpr int kBarX = 32;
constexpr int kBarY = 160;
constexpr int kBarW = 336;
constexpr int kBarH = 12;

constexpr int kCardX = 12;
constexpr int kCardY = 202;
constexpr int kCardW = 376;
constexpr int kCardH = 56;
constexpr int kCardEmotionW = 56;

lv_obj_t* MakeLabel(lv_obj_t* parent, const lv_font_t* font, lv_color_t color,
                    const char* text) {
    lv_obj_t* label = lv_label_create(parent);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, color, 0);
    lv_label_set_text(label, text);
    return label;
}

// 居中整行标签（状态行/信息行/键位提示同款）
lv_obj_t* MakeCenterLine(lv_obj_t* parent, int y, const char* text) {
    lv_obj_t* label = MakeLabel(parent, &font_uni16_global, lv_color_white(), text);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_width(label, kScrW);
    lv_obj_align(label, LV_ALIGN_TOP_MID, 0, y);
    return label;
}

}  // namespace

PomodoroPage::PomodoroPage(const AppContext& ctx, PomodoroSource* source)
    : ctx_(ctx), source_(source), chrome_(ctx) {
    if (source_ != nullptr) {
        // 自然结束回调：真机侧在倒计时任务线程触发（Mock 侧在 UI 线程）——
        // 只置原子标志，UI 侧 Refresh 轮询消费，跨线程零 LVGL 触碰（框架契约）。
        source_->SetOnFinished([this] { finished_flag_.store(true); });
    }
}

void PomodoroPage::Build(lv_obj_t* parent) {
    // 页面根容器：全屏黑底、不可滚动；初始 HIDDEN（可见性约定见 page.h）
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

    // ===== 状态行 =====
    // 工单 46：顶带（标题/墙钟/电量）由 PageChrome 反色状态栏取代——标题"番茄钟"
    // 迁到状态栏中区（SetCenterMode kCustom），时间/电量/WiFi 由 chrome 统一呈现。
    state_label_ = MakeCenterLine(root_, 42, PomodoroModel::StateText(PomodoroState::kIdle));

    // ===== 大倒计时（居中） =====
    countdown_label_ = MakeLabel(root_, &alibaba_black_64, lv_color_white(), "25:00");
    lv_obj_set_style_text_align(countdown_label_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(countdown_label_, LV_ALIGN_CENTER, 0, -40);

    // ===== 进度条（旧番茄钟页同款样式：白轨 + 黑填充） =====
    progress_bar_ = lv_bar_create(root_);
    lv_obj_set_size(progress_bar_, kBarW, kBarH);
    lv_obj_set_pos(progress_bar_, kBarX, kBarY);
    lv_bar_set_range(progress_bar_, 0, 1000);
    lv_bar_set_value(progress_bar_, 0, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(progress_bar_, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(progress_bar_, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(progress_bar_, 1, 0);
    lv_obj_set_style_border_color(progress_bar_, lv_color_white(), 0);
    lv_obj_set_style_radius(progress_bar_, 6, 0);
    lv_obj_set_style_pad_all(progress_bar_, 2, 0);
    lv_obj_set_style_bg_color(progress_bar_, lv_color_black(), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(progress_bar_, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_radius(progress_bar_, 4, LV_PART_INDICATOR);

    // ===== 设定信息行 =====
    info_label_ = MakeCenterLine(root_, 180, "");

    // ===== AI 状态卡（白底黑字，hello 卡片/旧番茄钟卡同风格） =====
    lv_obj_t* card = lv_obj_create(root_);
    lv_obj_set_size(card, kCardW, kCardH);
    lv_obj_set_pos(card, kCardX, kCardY);
    lv_obj_set_style_bg_color(card, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(card, 2, 0);
    lv_obj_set_style_border_color(card, lv_color_black(), 0);
    lv_obj_set_style_radius(card, 16, 0);
    lv_obj_set_style_pad_all(card, 0, 0);
    lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_clip_corner(card, true, 0);

    card_emotion_label_ = MakeLabel(card, &font_uni16_global, lv_color_black(), "待命");
    lv_obj_set_style_text_align(card_emotion_label_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_width(card_emotion_label_, kCardEmotionW);
    lv_label_set_long_mode(card_emotion_label_, LV_LABEL_LONG_WRAP);
    lv_obj_align(card_emotion_label_, LV_ALIGN_LEFT_MID, 4, 0);

    lv_obj_t* divider = lv_obj_create(card);
    lv_obj_set_size(divider, 2, kCardH - 20);
    lv_obj_set_style_bg_color(divider, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(divider, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(divider, 0, 0);
    lv_obj_set_style_radius(divider, 1, 0);
    lv_obj_align(divider, LV_ALIGN_LEFT_MID, kCardEmotionW + 10, 0);
    lv_obj_remove_flag(divider, LV_OBJ_FLAG_SCROLLABLE);

    card_status_label_ = MakeLabel(card, &font_uni16_global, lv_color_black(), "");
    lv_obj_set_width(card_status_label_, kCardW - kCardEmotionW - 30);
    lv_label_set_long_mode(card_status_label_, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_line_space(card_status_label_, 3, 0);
    lv_obj_align(card_status_label_, LV_ALIGN_LEFT_MID, kCardEmotionW + 18, 0);

    // ===== 键位提示行由 PageChrome 承载（随状态动态切换文案，见 Refresh）=====

    // 页内刷新定时器（listdemo 闪烁定时器同款模式）：OnEnter 恢复 / OnLeave 暂停。
    // 回调在 lv_timer_handler 内执行（真机 = lvgl_port 持锁任务；模拟器 = Step），
    // 页面不自锁（框架契约）。
    tick_timer_.Create(&PomodoroPage::TickTimerCb, kTickPeriodMs, this);  // 建后即暂停

    // 工单 46：反色状态栏（中区 = "番茄钟"标题）+ 5×7 提示行（最后构建盖在内容上）
    chrome_.SetCenterMode(PageChrome::Center::kCustom);
    chrome_.SetCenterText("番茄钟");
    chrome_.Build(root_, kPageId, kSemIdle);
}

void PomodoroPage::OnEnter() {
    if (root_ == nullptr) {
        return;  // 框架保证 Build 先于 OnEnter；防御式判空
    }
    lv_obj_remove_flag(root_, LV_OBJ_FLAG_HIDDEN);
    LoadSettings();
    if (source_ != nullptr) {
        noise_available_ = source_->WhiteNoiseAvailable();  // 含文件 IO，仅进页时刷新
    }
    tick_timer_.OnEnter();
    Refresh();
}

void PomodoroPage::OnLeave() {
    if (root_ != nullptr) {
        lv_obj_add_flag(root_, LV_OBJ_FLAG_HIDDEN);
    }
    tick_timer_.OnLeave();
}

// 工单 23 常驻内存预算：销毁对象树 + 删除 tick 定时器（Build 可重入：重建会再建）。
// 倒计时业务态在 PomodoroSource（真机 PomodoroManager），不受视图销毁影响；
// 控件文本缓存走 SetLabelIfChanged 现读控件，重建后天然自洽，无陈旧缓存问题。
bool PomodoroPage::Destroy() {
    tick_timer_.Destroy();
    if (root_ != nullptr) {
        lv_obj_delete(root_);
        root_ = nullptr;
    }
    state_label_ = nullptr;
    countdown_label_ = nullptr;
    progress_bar_ = nullptr;
    info_label_ = nullptr;
    card_emotion_label_ = nullptr;
    card_status_label_ = nullptr;
    chrome_.Destroy();
    return true;
}

bool PomodoroPage::OnKey(const KeyEvent& key) {
    PomodoroSnapshot snap;
    if (source_ != nullptr) {
        snap = source_->GetSnapshot();
    }

    if (key.action == KeyAction::kShortPress) {
        if (key.key == Key::kBoot) {
            if (snap.state == PomodoroState::kIdle) {
                // 空闲：BOOT 短按 = 分钟档循环（NVS 持久化）
                sel_minutes_ = PomodoroModel::NextPresetMinutes(sel_minutes_);
                SaveSettings();
            } else if (source_ != nullptr) {
                // 运行/暂停：BOOT 短按 = 暂停/恢复
                source_->TogglePause();
            }
            Refresh();
            return true;
        }
        if (key.key == Key::kUser && snap.state == PomodoroState::kIdle) {
            // 空闲：KEY 短按 = 白噪音开关（运行态不消费，避免误触停白噪音）
            noise_on_ = !noise_on_;
            SaveSettings();
            Refresh();
            return true;
        }
        return false;  // KEY 短按（运行态）预留不消费
    }

    if (key.action == KeyAction::kLongPress && key.key == Key::kUser) {
        if (snap.state == PomodoroState::kIdle) {
            StartSelected();  // KEY 长按 = 启动（与菜单"KEY 长按=进入"同语义族）
        } else if (source_ != nullptr) {
            source_->Stop();  // KEY 长按 = 停止（手动停止不触发结束横幅）
            banner_active_ = false;
        }
        Refresh();
        return true;
    }

    // BOOT 长按（返回）/ BOOT 双击（AI 对话）/ KEY 双击（预留）/ 原始事件：
    // 不消费 → 路由全局兜底或静默丢弃（工单 04 契约）。
    return false;
}

void PomodoroPage::OnRedraw() {
    Refresh();
}

void PomodoroPage::StartSelected() {
    if (source_ == nullptr) {
        return;
    }
    const int minutes = PomodoroModel::ClampMinutes(sel_minutes_);
    source_->Start(minutes, noise_on_);
    noise_available_ = source_->WhiteNoiseAvailable();
    banner_active_ = false;  // 新一轮开始，结束横幅退场
}

void PomodoroPage::Refresh() {
    if (root_ == nullptr) {
        return;
    }
    PomodoroSnapshot snap;
    if (source_ != nullptr) {
        snap = source_->GetSnapshot();  // Mock 侧在 Tick 里触发自然结束回调
    }
    ConsumeFinishedFlag();  // 快照后消费：到点当帧即显示横幅

    const bool chat_active = (ctx_.audio != nullptr) && ctx_.audio->IsChatActive();

    // 空闲态展示"待启动设定"（页面自持的分钟档/白噪音开关）
    PomodoroSnapshot view = snap;
    if (snap.state == PomodoroState::kIdle) {
        view.minutes = sel_minutes_;
        view.white_noise_enabled = noise_on_;
        view.remaining_seconds = sel_minutes_ * 60;  // 倒计时预览 "25:00"
        view.total_seconds = sel_minutes_ * 60;
    }

    // 状态行（结束横幅优先）
    SetLabelIfChanged(state_label_, banner_active_ ? PomodoroModel::FinishedStateText()
                                                   : PomodoroModel::StateText(view.state));

    // 大倒计时 + 进度条（值变化才写控件）
    const std::string countdown =
        banner_active_ ? "00:00" : PomodoroModel::FormatCountdown(view.remaining_seconds);
    SetLabelIfChanged(countdown_label_, countdown.c_str());

    const int progress = banner_active_
                             ? 1000
                             : PomodoroModel::ProgressPermille(view.remaining_seconds,
                                                               view.total_seconds);
    if (lv_bar_get_value(progress_bar_) != progress) {
        lv_bar_set_value(progress_bar_, progress, LV_ANIM_OFF);
    }

    // 设定信息 / AI 状态卡 / 键位提示
    const std::string info = PomodoroModel::InfoText(view, noise_available_);
    SetLabelIfChanged(info_label_, info.c_str());
    SetLabelIfChanged(card_emotion_label_,
                      banner_active_ ? "完成"
                                     : PomodoroModel::CardEmotion(view.state, chat_active));
    const std::string card_status =
        banner_active_ ? PomodoroModel::FinishedCardStatus()
                       : PomodoroModel::CardStatus(view, noise_available_, chat_active);
    SetLabelIfChanged(card_status_label_, card_status.c_str());
    // 工单 46：提示行随状态切换（空闲=选分钟/白噪音/启动；运行=暂停/停止）
    chrome_.SetKeySemantics(kPageId,
                            view.state == PomodoroState::kIdle ? kSemIdle : kSemRun);
    chrome_.Refresh();  // 状态栏三区刷新（时间/标题/WiFi+电量）
}

void PomodoroPage::ConsumeFinishedFlag() {
    if (finished_flag_.exchange(false)) {
        banner_active_ = true;
        banner_start_ms_ = NowMs();
    }
    if (banner_active_ &&
        NowMs() - banner_start_ms_ >= PomodoroModel::kFinishedBannerMs) {
        banner_active_ = false;  // 超时自动消除（uint32 回绕安全：无符号差值）
    }
}

void PomodoroPage::LoadSettings() {
    if (ctx_.settings == nullptr) {
        return;
    }
    sel_minutes_ = PomodoroModel::ClampMinutes(
        ctx_.settings->GetInt(kSettingsNs, kMinutesKey, PomodoroModel::kDefaultMinutes));
    noise_on_ = ctx_.settings->GetBool(kSettingsNs, kNoiseKey, true);
}

void PomodoroPage::SaveSettings() {
    if (ctx_.settings == nullptr) {
        return;
    }
    ctx_.settings->SetInt(kSettingsNs, kMinutesKey, sel_minutes_);
    ctx_.settings->SetBool(kSettingsNs, kNoiseKey, noise_on_);
}

void PomodoroPage::SetLabelIfChanged(lv_obj_t* label, const char* text) {
    if (label == nullptr || text == nullptr) {
        return;
    }
    if (std::strcmp(lv_label_get_text(label), text) == 0) {
        return;  // 值未变：不制造脏区（1-bit 屏每脏区一次整屏推送）
    }
    lv_label_set_text(label, text);
}

uint32_t PomodoroPage::NowMs() const {
    return ctx_.clock != nullptr ? ctx_.clock->Millis() : 0;
}

void PomodoroPage::TickTimerCb(lv_timer_t* timer) {
    auto* self = static_cast<PomodoroPage*>(lv_timer_get_user_data(timer));
    if (self == nullptr || self->root_ == nullptr) {
        return;
    }
    self->Refresh();  // 工单 46：Refresh 内已含 chrome_.Refresh()（状态栏刷新）
}

}  // namespace rlcd_ui
