// AI 对话页（工单 06）。硬件无关：只 include framework + <lvgl.h>。
//
// 数据源 = AppContext::chat（ChatFeed 服务）——真机由板级 Display 子类的
// SetChatMessage/SetEmotion 桥接推入 + Application 状态机；模拟器由 MockChatFeed
// 脚本化注入。页面以 250ms lv_timer 轮询快照（OnEnter 恢复/OnLeave 暂停），
// 回调在 lv_timer_handler 内执行（真机=lvgl_port 持锁任务；模拟器=Step），
// 页面绝不自锁、绝不跨线程碰 LVGL（框架契约，见 ui/README §2.2）。
//
// 长文本策略（400×300 单色）：ChatViewModel::ComposeTranscript 做"保尾滚动窗口"
// （预算内丢最旧、单条超预算头部截断加 …、UTF-8 边界安全）；新文本到达时若处于
// 跟随态则自动贴底，BOOT 短按上翻退出跟随、KEY 短按下翻、翻到底自动恢复跟随。
#include "ui/apps/chat_page.h"

#include <cstdio>

#include "ui/apps/chat_model.h"

LV_FONT_DECLARE(font_puhui_16_4);

namespace rlcd_ui {
namespace {
// 布局常量（400×300）
constexpr int kEmojiX = 10, kEmojiY = 12, kEmojiWH = 96;  // 32px 图 ×3 放大
constexpr int kStatusX = 118, kStatusY = 16;
constexpr int kEmotionX = 120, kEmotionY = 74;
constexpr int kTransX = 8, kTransY = 116, kTransW = 384, kTransH = 152;
constexpr int kHintY = 274;
}  // namespace

void ChatPage::Build(lv_obj_t* parent) {
    root_ = lv_obj_create(parent);
    lv_obj_set_size(root_, 400, 300);
    lv_obj_set_pos(root_, 0, 0);
    lv_obj_set_style_bg_opa(root_, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(root_, lv_color_black(), 0);
    lv_obj_set_style_border_width(root_, 0, 0);
    lv_obj_set_style_pad_all(root_, 0, 0);
    lv_obj_remove_flag(root_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(root_, LV_OBJ_FLAG_HIDDEN);

    // 大表情（沿用 xiaozhi 21 种情绪资产）：32px 图 ×3 放大到 96×96。
    // 缩放轴心设左上角（默认是图心，会把图甩出屏幕）；关抗锯齿 = 最近邻放大，
    // 1-bit 阈值管线下边缘干脆，且省 S3 SW 渲染开销。
    emoji_img_ = lv_image_create(root_);
    lv_obj_set_pos(emoji_img_, kEmojiX, kEmojiY);
    lv_image_set_pivot(emoji_img_, 0, 0);
    lv_image_set_scale(emoji_img_, 256 * 3);  // 256 = 1.0x
    lv_image_set_antialias(emoji_img_, false);
    lv_obj_add_flag(emoji_img_, LV_OBJ_FLAG_HIDDEN);  // 有图才显示（ApplyEmoji）

    // 状态文字（待机/聆听/思考/播报）。
    // 字体用全字库的 font_puhui_16_4 + transform ×3（≈48px 视觉）：板级
    // alibaba_puhui_48 是稀疏子集（缺"机"等字，待机态会出豆腐块），16px
    // 字体 7415 汉字全覆盖；缩放经 1-bit 阈值管线验收（浏览器走查证据）。
    status_label_ = lv_label_create(root_);
    lv_obj_set_style_text_font(status_label_, &font_puhui_16_4, 0);
    lv_obj_set_style_text_color(status_label_, lv_color_white(), 0);
    lv_obj_set_style_transform_scale(status_label_, 256 * 3, 0);
    lv_obj_set_style_transform_pivot_x(status_label_, 0, 0);
    lv_obj_set_style_transform_pivot_y(status_label_, 0, 0);
    lv_obj_set_pos(status_label_, kStatusX, kStatusY);
    lv_label_set_text(status_label_, "待机");

    // 情绪中文（16px，表情下方）
    emotion_label_ = lv_label_create(root_);
    lv_obj_set_style_text_font(emotion_label_, &font_puhui_16_4, 0);
    lv_obj_set_style_text_color(emotion_label_, lv_color_white(), 0);
    lv_obj_set_pos(emotion_label_, kEmotionX, kEmotionY);
    lv_label_set_text(emotion_label_, "");

    // 转录滚动容器：黑色、可滚、隐藏滚动条（1-bit 屏上滚动条无意义）
    transcript_cont_ = lv_obj_create(root_);
    lv_obj_set_size(transcript_cont_, kTransW, kTransH);
    lv_obj_set_pos(transcript_cont_, kTransX, kTransY);
    lv_obj_set_style_bg_opa(transcript_cont_, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(transcript_cont_, lv_color_black(), 0);
    lv_obj_set_style_border_width(transcript_cont_, 1, 0);
    lv_obj_set_style_border_color(transcript_cont_, lv_color_white(), 0);
    lv_obj_set_style_pad_all(transcript_cont_, 6, 0);
    lv_obj_set_style_text_color(transcript_cont_, lv_color_white(), 0);
    lv_obj_set_scrollbar_mode(transcript_cont_, LV_SCROLLBAR_MODE_OFF);
    lv_obj_add_flag(transcript_cont_, LV_OBJ_FLAG_SCROLLABLE);

    transcript_label_ = lv_label_create(transcript_cont_);
    lv_obj_set_style_text_font(transcript_label_, &font_puhui_16_4, 0);
    lv_obj_set_style_text_color(transcript_label_, lv_color_white(), 0);
    lv_obj_set_width(transcript_label_, kTransW - 16);
    lv_label_set_long_mode(transcript_label_, LV_LABEL_LONG_WRAP);
    lv_label_set_text(transcript_label_, "");

    // 底部键位提示
    lv_obj_t* hint = lv_label_create(root_);
    lv_obj_set_style_text_font(hint, &font_puhui_16_4, 0);
    lv_obj_set_style_text_color(hint, lv_color_white(), 0);
    lv_obj_set_pos(hint, kTransX, kHintY);
    lv_label_set_text(hint, "双击=对话/打断  短按=翻页  长按=回主菜单");

    // 数据轮询定时器（同 listdemo 闪烁定时器模式；样板收敛见 page_tick_timer.h）
    poll_timer_.Create(&ChatPage::PollTimerCb, kPollPeriodMs, this);  // 建后即暂停
}

void ChatPage::OnEnter() {
    if (root_ == nullptr) {
        return;  // 框架保证 Build 先于 OnEnter；防御式判空
    }
    lv_obj_remove_flag(root_, LV_OBJ_FLAG_HIDDEN);
    follow_bottom_ = true;
    poll_timer_.OnEnter();
    Refresh();
}

void ChatPage::OnLeave() {
    if (root_ != nullptr) {
        lv_obj_add_flag(root_, LV_OBJ_FLAG_HIDDEN);
    }
    poll_timer_.OnLeave();
}

// 工单 23 常驻内存预算：销毁对象树 + 删除轮询定时器（Build 可重入：重建会再建）。
// last_* 是"变化才写"渲染缓存，必须一并清空——否则重建后 Refresh 比对旧缓存
// 全部跳过写入，新 label 停留在 Build 初始文本（空白/占位）→ 花屏级回归。
bool ChatPage::Destroy() {
    poll_timer_.Destroy();
    if (root_ != nullptr) {
        lv_obj_delete(root_);
        root_ = nullptr;
    }
    emoji_img_ = nullptr;
    status_label_ = nullptr;
    emotion_label_ = nullptr;
    transcript_cont_ = nullptr;
    transcript_label_ = nullptr;
    last_status_.clear();
    last_emotion_.clear();
    last_transcript_.clear();
    return true;
}

bool ChatPage::OnKey(const KeyEvent& key) {
    // 只消费短按翻页；BOOT 长按（返回）/ BOOT 双击（对话/打断）留给全局兜底。
    if (key.action != KeyAction::kShortPress) {
        return false;
    }
    if (key.key == Key::kBoot) {
        ScrollPage(-kScrollPagePx);  // 上翻（看更早内容）
        return true;
    }
    if (key.key == Key::kUser) {
        ScrollPage(+kScrollPagePx);  // 下翻（回到底部恢复跟随）
        return true;
    }
    return false;
}

void ChatPage::OnRedraw() {
    Refresh();  // 1Hz 兜底刷新（轮询定时器为主，此为宿主周期心跳保底）
}

void ChatPage::ScrollPage(int delta_px) {
    if (transcript_cont_ == nullptr) {
        return;
    }
    // delta_px 以 scroll_top 位移定义：负=上翻（看更早内容），正=下翻（回最新）。
    // 用 scroll_to_y 绝对定位（内部 bounded 自动夹取范围），不用 scroll_by——
    // LVGL 的 scroll_by 符号约定与直觉相反（负 dy 反而向下），踩坑记录。
    // LV_ANIM_OFF：反射屏整屏刷新本来就慢（~百 ms 级），位移动画无收益，
    // 且立即落位才能让"是否回到底部"判定确定性成立。
    lv_obj_update_layout(transcript_cont_);
    int32_t target = lv_obj_get_scroll_top(transcript_cont_) + delta_px;
    if (target < 0) {
        target = 0;
    }
    lv_obj_scroll_to_y(transcript_cont_, target, LV_ANIM_OFF);
    lv_obj_update_layout(transcript_cont_);
    // 翻到底部（scroll_bottom≈0）恢复贴底跟随，否则退出跟随
    follow_bottom_ = (lv_obj_get_scroll_bottom(transcript_cont_) <= 2);
}

void ChatPage::ApplyEmoji(const std::string& emotion) {
    if (emoji_img_ == nullptr) {
        return;
    }
    const void* dsc = (ctx_.chat != nullptr) ? ctx_.chat->GetEmotionImage(emotion.c_str())
                                             : nullptr;
    if (dsc != nullptr) {
        lv_image_set_src(emoji_img_, dsc);
        lv_obj_remove_flag(emoji_img_, LV_OBJ_FLAG_HIDDEN);
    } else {
        // 无图（未知情绪 / 未接资产）：隐藏图区，情绪中文文字仍在
        lv_obj_add_flag(emoji_img_, LV_OBJ_FLAG_HIDDEN);
    }
}

void ChatPage::Refresh() {
    if (root_ == nullptr) {
        return;
    }
    ChatState state = ChatState::kIdle;
    std::string emotion = "neutral";
    std::vector<ChatMessage> messages;
    if (ctx_.chat != nullptr) {
        state = ctx_.chat->GetState();
        emotion = ctx_.chat->GetEmotion();
        messages = ctx_.chat->GetMessages();
    }

    // 状态文字
    std::string status = ChatViewModel::StateText(state);
    if (status != last_status_) {
        lv_label_set_text(status_label_, status.c_str());
        last_status_ = status;
    }

    // 情绪（图 + 中文）
    if (emotion != last_emotion_) {
        ApplyEmoji(emotion);
        lv_label_set_text(emotion_label_, ChatViewModel::EmotionText(emotion.c_str()));
        last_emotion_ = emotion;
    }

    // 转录（保尾窗口 + 截断）
    std::string transcript = ChatViewModel::ComposeTranscript(messages, kTranscriptBudgetBytes);
    if (transcript.empty()) {
        // 空转录占位提示（待机引导；不用引号字符——16px 字体字形覆盖保守）
        transcript = (state == ChatState::kIdle)
                         ? "双击 BOOT 或说 小智小智 开始对话"
                         : "";
    }
    if (transcript != last_transcript_) {
        lv_label_set_text(transcript_label_, transcript.c_str());
        last_transcript_ = transcript;
        if (follow_bottom_) {
            lv_obj_scroll_to_y(transcript_cont_, LV_COORD_MAX, LV_ANIM_OFF);
        }
    } else if (follow_bottom_) {
        // 内容未变但可能因窗口尺寸变化需要贴底
        lv_obj_scroll_to_y(transcript_cont_, LV_COORD_MAX, LV_ANIM_OFF);
    }
}

int ChatPage::scroll_top() const {
    if (transcript_cont_ == nullptr) {
        return 0;
    }
    return lv_obj_get_scroll_top(transcript_cont_);
}

void ChatPage::PollTimerCb(lv_timer_t* timer) {
    auto* self = static_cast<ChatPage*>(lv_timer_get_user_data(timer));
    if (self != nullptr && self->root_ != nullptr &&
        !lv_obj_has_flag(self->root_, LV_OBJ_FLAG_HIDDEN)) {
        self->Refresh();
    }
}

}  // namespace rlcd_ui
