// 主页中央区组合实现（工单 43）。契约见 home_combination.h 头注释。
//
// 组合 1（dashboard）几何 = Combo1Geometry 两档（空闲/对话）：控件 Build 一次
// 建齐，mode 切换只重摆位置/尺寸/显隐（零创建销毁，工单 25/33 纪律）；文本
// "变化才写"（1-bit 屏脏区即整屏推送，避免无谓刷新）。
#include "ui/apps/home_combination.h"

#include <cstdio>
#include <cstring>

LV_FONT_DECLARE(font_uni16_global);  // 工单 47 R2：全局 Unifont

namespace rlcd_ui {
namespace {

// 中央区容器顶（屏幕绝对坐标；组合内控件坐标 = Combo1Geometry 绝对值 - kRegionTop）
constexpr int kRegionTop = HomeGeometry::kChatBandH + 1;  // = 22

int Rel(int abs_y) { return abs_y - kRegionTop; }

// 右列行样式基件（黑底白字 16px；反白态由 SetRowInverted 切换）
lv_obj_t* MakeRowLabel(lv_obj_t* parent, int w) {
    lv_obj_t* label = lv_label_create(parent);
    lv_obj_set_style_text_font(label, &font_uni16_global, 0);
    lv_obj_set_style_text_color(label, lv_color_white(), 0);
    lv_obj_set_size(label, w, Combo1Geometry::kRowH);
    lv_label_set_long_mode(label, LV_LABEL_LONG_CLIP);
    lv_label_set_text(label, "");
    lv_obj_set_style_bg_opa(label, LV_OPA_TRANSP, 0);
    lv_obj_set_style_pad_hor(label, 2, 0);
    lv_obj_remove_flag(label, LV_OBJ_FLAG_CLICKABLE);
    return label;
}

// imminent 反白（月历/日视图同款 1-bit 视觉语义：白底黑字整行）
void SetRowInverted(lv_obj_t* label, bool inverted) {
    lv_obj_set_style_bg_opa(label, inverted ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_color(label, lv_color_white(), 0);
    lv_obj_set_style_text_color(label, inverted ? lv_color_black() : lv_color_white(), 0);
}

const std::string kEmptyStr;

}  // namespace

// ==================== 注册表 ====================

bool HomeCombinationRegistry::Register(HomeCombination* combo) {
    if (combo == nullptr || combo->Id() == nullptr) {
        return false;
    }
    if (Find(combo->Id()) != nullptr) {
        return false;  // id 去重：首个胜出（PageRegistry 同款纪律）
    }
    combos_.push_back(combo);
    return true;
}

HomeCombination* HomeCombinationRegistry::Find(const char* id) const {
    if (id == nullptr) {
        return nullptr;
    }
    for (HomeCombination* combo : combos_) {
        if (combo != nullptr && std::strcmp(combo->Id(), id) == 0) {
            return combo;
        }
    }
    return nullptr;
}

HomeCombination* HomeCombinationRegistry::At(size_t index) const {
    return index < combos_.size() ? combos_[index] : nullptr;
}

// ==================== 组合 1（dashboard） ====================

void HomeComboDashboard::Build(lv_obj_t* region) {
    if (region == nullptr) {
        return;
    }
    region_ = region;

    // ---- 左列：头像（FaceView 控件池）+ 状态/情绪文本 + 对话文字滚动区 ----
    // （R4：左右列分区改由主页终选圆角细框承载，组合内竖分隔线已拆除）
    face_.Build(region_, 0, 0, HomeGeometry::kFaceSmall);

    status_label_ = lv_label_create(region_);
    lv_obj_set_style_text_font(status_label_, &font_uni16_global, 0);
    lv_obj_set_style_text_color(status_label_, lv_color_white(), 0);
    lv_obj_set_size(status_label_, 78, 20);
    lv_label_set_long_mode(status_label_, LV_LABEL_LONG_CLIP);
    lv_label_set_text(status_label_, "");

    emotion_label_ = lv_label_create(region_);
    lv_obj_set_style_text_font(emotion_label_, &font_uni16_global, 0);
    lv_obj_set_style_text_color(emotion_label_, lv_color_white(), 0);
    lv_obj_set_size(emotion_label_, 78, 20);
    lv_label_set_long_mode(emotion_label_, LV_LABEL_LONG_CLIP);
    lv_label_set_text(emotion_label_, "");

    transcript_cont_ = lv_obj_create(region_);
    lv_obj_set_style_bg_opa(transcript_cont_, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(transcript_cont_, 0, 0);
    lv_obj_set_style_pad_all(transcript_cont_, 2, 0);
    lv_obj_set_style_text_color(transcript_cont_, lv_color_white(), 0);
    lv_obj_set_scrollbar_mode(transcript_cont_, LV_SCROLLBAR_MODE_OFF);
    lv_obj_add_flag(transcript_cont_, LV_OBJ_FLAG_SCROLLABLE);

    transcript_label_ = lv_label_create(transcript_cont_);
    lv_obj_set_style_text_font(transcript_label_, &font_uni16_global, 0);
    lv_obj_set_style_text_color(transcript_label_, lv_color_white(), 0);
    lv_obj_set_width(transcript_label_, HomeGeometry::kLeftW - 14);
    lv_label_set_long_mode(transcript_label_, LV_LABEL_LONG_WRAP);
    lv_label_set_text(transcript_label_, "");

    // ---- 右列：日程（表头 + 3 行池 + 空态）+ 备忘（表头 + 5 行池 + 汇总） ----
    const int rw = HomeGeometry::kRightW - 6;
    sched_header_ = MakeRowLabel(region_, rw);
    lv_label_set_text(sched_header_, "日程");
    for (size_t i = 0; i < Combo1Geometry::kScheduleRows; ++i) {
        sched_rows_[i] = MakeRowLabel(region_, rw);
    }
    sched_empty_ = MakeRowLabel(region_, rw);
    lv_label_set_text(sched_empty_, "· 暂无日程");

    memo_header_ = MakeRowLabel(region_, rw);
    lv_label_set_text(memo_header_, "备忘");
    for (size_t i = 0; i < Combo1Geometry::kMemoRowsChat; ++i) {
        memo_rows_[i] = MakeRowLabel(region_, rw);
    }
    memo_overflow_ = MakeRowLabel(region_, rw);

    // 初始显隐基线（空闲语义：日程行/备忘行/汇总由 Update 按数据点亮；
    // 空态占位默认可见——last_* 缓存与之一致，防首帧漏切换）
    for (size_t i = 0; i < Combo1Geometry::kScheduleRows; ++i) {
        lv_obj_add_flag(sched_rows_[i], LV_OBJ_FLAG_HIDDEN);
    }
    for (size_t i = 0; i < Combo1Geometry::kMemoRowsChat; ++i) {
        lv_obj_add_flag(memo_rows_[i], LV_OBJ_FLAG_HIDDEN);
    }
    lv_obj_add_flag(memo_overflow_, LV_OBJ_FLAG_HIDDEN);
    last_memo_overflow_text_.clear();
    lv_obj_remove_flag(sched_empty_, LV_OBJ_FLAG_HIDDEN);

    ApplyGeometry(chat_mode_);
}

void HomeComboDashboard::Destroy() {
    // 对象树随页面 root 级联销毁；只复位指针 + 清"变化才写"缓存（工单 23 契约）
    face_.Destroy();
    region_ = nullptr;
    status_label_ = nullptr;
    emotion_label_ = nullptr;
    transcript_cont_ = nullptr;
    transcript_label_ = nullptr;
    sched_header_ = nullptr;
    for (size_t i = 0; i < Combo1Geometry::kScheduleRows; ++i) {
        sched_rows_[i] = nullptr;
    }
    sched_empty_ = nullptr;
    memo_header_ = nullptr;
    for (size_t i = 0; i < Combo1Geometry::kMemoRowsChat; ++i) {
        memo_rows_[i] = nullptr;
    }
    memo_overflow_ = nullptr;
    last_status_.clear();
    last_emotion_text_.clear();
    last_transcript_.clear();
    for (size_t i = 0; i < Combo1Geometry::kScheduleRows; ++i) {
        last_sched_[i].clear();
        last_sched_imm_[i] = false;
    }
    last_sched_empty_ = true;
    for (size_t i = 0; i < Combo1Geometry::kMemoRowsChat; ++i) {
        last_memo_[i].clear();
    }
    last_memo_overflow_text_.clear();
    follow_bottom_ = true;
}

void HomeComboDashboard::ApplyGeometry(bool chat_mode) {
    if (region_ == nullptr) {
        return;
    }
    // 左列：头像两尺寸（空闲 64 居中 / 对话 96 顶置）
    face_.SetBox(Combo1Geometry::FaceX(chat_mode), Rel(Combo1Geometry::FaceY(chat_mode)),
                 chat_mode ? HomeGeometry::kFaceBig : HomeGeometry::kFaceSmall);

    // 左列对话态文本（空闲态隐藏——"空闲态=小头像无文字"）
    const bool text_visible = chat_mode;
    lv_obj_set_pos(status_label_, Combo1Geometry::StatusTextX(),
                   Rel(Combo1Geometry::StatusTextY(chat_mode)));
    lv_obj_set_pos(emotion_label_, Combo1Geometry::StatusTextX(),
                   Rel(Combo1Geometry::EmotionTextY(chat_mode)));
    if (text_visible) {
        lv_obj_remove_flag(status_label_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(emotion_label_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(transcript_cont_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_size(transcript_cont_, HomeGeometry::kLeftW - 8,
                        Combo1Geometry::kTranscriptH);
        lv_obj_set_pos(transcript_cont_, 4, Rel(Combo1Geometry::TranscriptY(chat_mode)));
        lv_obj_set_width(transcript_label_, HomeGeometry::kLeftW - 14);
    } else {
        lv_obj_add_flag(status_label_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(emotion_label_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(transcript_cont_, LV_OBJ_FLAG_HIDDEN);
    }

    // 右列：表头/行池按 mode 档位重摆（行高恒 18，位置随中央区顶平移）
    const int rx = HomeGeometry::kRightX + 2;
    lv_obj_set_pos(sched_header_, rx, Rel(Combo1Geometry::ScheduleHeaderY(chat_mode)));
    lv_obj_set_pos(sched_empty_, rx, Rel(Combo1Geometry::ScheduleRowY(chat_mode, 0)));
    for (size_t i = 0; i < Combo1Geometry::kScheduleRows; ++i) {
        lv_obj_set_pos(sched_rows_[i], rx, Rel(Combo1Geometry::ScheduleRowY(chat_mode, i)));
    }
    lv_obj_set_pos(memo_header_, rx, Rel(Combo1Geometry::MemoHeaderY(chat_mode)));
    const size_t memo_visible = chat_mode ? Combo1Geometry::kMemoRowsChat
                                          : Combo1Geometry::kMemoRowsIdle;
    for (size_t i = 0; i < Combo1Geometry::kMemoRowsChat; ++i) {
        lv_obj_set_pos(memo_rows_[i], rx, Rel(Combo1Geometry::MemoRowY(chat_mode, i)));
        if (i >= memo_visible) {
            lv_obj_add_flag(memo_rows_[i], LV_OBJ_FLAG_HIDDEN);  // 空闲态多余行隐藏
        }
        // 可见行由 RefreshRight 按内容显隐
    }
    lv_obj_set_pos(memo_overflow_, rx, Rel(Combo1Geometry::MemoOverflowY(chat_mode)));
}

void HomeComboDashboard::Update(const HomeCenterData& data) {
    if (region_ == nullptr) {
        return;
    }
    const bool chat_mode = (data.mode == HomeCenterMode::kChat);
    if (chat_mode != chat_mode_) {
        chat_mode_ = chat_mode;
        ApplyGeometry(chat_mode);
    }
    RefreshLeft(data);
    RefreshRight(data);
}

void HomeComboDashboard::RefreshLeft(const HomeCenterData& data) {
    // 头像表情（两态同一体系；FaceView 内部"变化才写"）
    face_.SetEmotion(data.emotion.c_str());

    // 文本三件（空闲态隐藏但仍同步缓存/label：隐藏对象写入不产生脏区刷新，
    // 保证观测面 transcript() 与回对话态首帧文本正确）
    if (data.status_text != last_status_) {
        last_status_ = data.status_text;
        lv_label_set_text(status_label_, last_status_.c_str());
    }
    if (data.emotion_text != last_emotion_text_) {
        last_emotion_text_ = data.emotion_text;
        lv_label_set_text(emotion_label_, last_emotion_text_.c_str());
    }
    if (data.transcript != last_transcript_) {
        last_transcript_ = data.transcript;
        lv_label_set_text(transcript_label_, last_transcript_.c_str());
        if (follow_bottom_) {
            lv_obj_scroll_to_y(transcript_cont_, LV_COORD_MAX, LV_ANIM_OFF);
        }
    } else if (follow_bottom_ && chat_mode_) {
        lv_obj_scroll_to_y(transcript_cont_, LV_COORD_MAX, LV_ANIM_OFF);
    }
}

void HomeComboDashboard::RefreshRight(const HomeCenterData& data) {
    // ---- 日程（最近 3 条；imminent 整行反白——月历同款视觉语义） ----
    if (data.schedule_empty != last_sched_empty_) {
        last_sched_empty_ = data.schedule_empty;
        if (data.schedule_empty) {
            lv_obj_remove_flag(sched_empty_, LV_OBJ_FLAG_HIDDEN);
            for (size_t i = 0; i < Combo1Geometry::kScheduleRows; ++i) {
                lv_obj_add_flag(sched_rows_[i], LV_OBJ_FLAG_HIDDEN);
            }
        } else {
            lv_obj_add_flag(sched_empty_, LV_OBJ_FLAG_HIDDEN);
        }
    }
    for (size_t i = 0; i < Combo1Geometry::kScheduleRows; ++i) {
        if (data.schedule_empty) {
            break;
        }
        const bool row_used = !data.schedule_lines[i].empty();
        if (data.schedule_lines[i] != last_sched_[i]) {
            last_sched_[i] = data.schedule_lines[i];
            lv_label_set_text(sched_rows_[i], last_sched_[i].c_str());
        }
        if (data.schedule_imminent[i] != last_sched_imm_[i]) {
            last_sched_imm_[i] = data.schedule_imminent[i];
            SetRowInverted(sched_rows_[i], data.schedule_imminent[i]);
        }
        if (row_used) {
            lv_obj_remove_flag(sched_rows_[i], LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(sched_rows_[i], LV_OBJ_FLAG_HIDDEN);
        }
    }

    // ---- 备忘（未完成项；行数随 mode，溢出 "+N" 汇总） ----
    const size_t rows = chat_mode_ ? Combo1Geometry::kMemoRowsChat
                                   : Combo1Geometry::kMemoRowsIdle;
    for (size_t i = 0; i < Combo1Geometry::kMemoRowsChat; ++i) {
        const std::string text = (i < rows && i < data.memo_lines.size())
                                     ? data.memo_lines[i]
                                     : std::string();
        if (text != last_memo_[i]) {
            last_memo_[i] = text;
            lv_label_set_text(memo_rows_[i], last_memo_[i].c_str());
        }
        const bool visible = (i < rows) && !text.empty();
        if (visible) {
            lv_obj_remove_flag(memo_rows_[i], LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(memo_rows_[i], LV_OBJ_FLAG_HIDDEN);
        }
    }
    // 汇总行：溢出 "+N 条"；全空 → 空态引导（备忘新增走语音/Web，两键打不了字）
    std::string summary;
    if (data.memo_lines.empty() && data.memo_overflow == 0) {
        summary = "· 暂无 (语音添加)";
    } else if (data.memo_overflow > 0) {
        // 同层 memo_page.cc 已用 snprintf 格式化，这里不再手写十进制拼接
        char overflow_buf[16];
        std::snprintf(overflow_buf, sizeof(overflow_buf), "+%u 条",
                      static_cast<unsigned>(data.memo_overflow));
        summary = overflow_buf;
    }
    if (summary != last_memo_overflow_text_) {
        last_memo_overflow_text_ = summary;
        lv_label_set_text(memo_overflow_, last_memo_overflow_text_.c_str());
        if (summary.empty()) {
            lv_obj_add_flag(memo_overflow_, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_remove_flag(memo_overflow_, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

void HomeComboDashboard::ScrollPage(int delta_px) {
    if (transcript_cont_ == nullptr || !chat_mode_) {
        return;
    }
    // chat_page 同款绝对定位翻页（scroll_by 符号约定反直觉，踩坑记录同源）
    lv_obj_update_layout(transcript_cont_);
    int32_t target = lv_obj_get_scroll_top(transcript_cont_) + delta_px;
    if (target < 0) {
        target = 0;
    }
    lv_obj_scroll_to_y(transcript_cont_, target, LV_ANIM_OFF);
    lv_obj_update_layout(transcript_cont_);
    follow_bottom_ = (lv_obj_get_scroll_bottom(transcript_cont_) <= 2);
}

int HomeComboDashboard::scroll_top() const {
    if (transcript_cont_ == nullptr) {
        return 0;
    }
    return lv_obj_get_scroll_top(transcript_cont_);
}

const std::string& HomeComboDashboard::schedule_line(size_t i) const {
    return i < Combo1Geometry::kScheduleRows ? last_sched_[i] : kEmptyStr;
}

const std::string& HomeComboDashboard::memo_line(size_t i) const {
    return i < Combo1Geometry::kMemoRowsChat ? last_memo_[i] : kEmptyStr;
}

}  // namespace rlcd_ui
