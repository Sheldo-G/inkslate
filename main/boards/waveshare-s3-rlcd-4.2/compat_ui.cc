// 基类兼容占位层 + 全局低电量弹窗（工单 14 contract）
//
// legacy 天气站页（weather_ui.cc）拆除后，基类 LcdDisplay/LvglDisplay 的
// 成员控件占位改由本文件建立：
// - xiaozhi 核心（application.cc）会无条件调用 SetStatus/ShowNotification/
//   SetTheme 等基类方法，这些方法直接解引用 status_label_/notification_label_
//   等成员。CustomLcdDisplay 虽重写了 SetChatMessage/SetEmotion/
//   UpdateStatusBar/SetTheme，但 SetStatus/ShowNotification 仍走基类实现，
//   必须有合法的非空 LVGL 对象兜底。
// - 屏幕信息统一由框架页面呈现（对话页/设置页），基类占位控件挂进
//   永久隐藏的 compat_root_：基类 SetStatus/ShowNotification 会解除
//   placeholder 自身的 HIDDEN 标志，但父容器隐藏保证永不渲染。
// - 低电量弹窗是唯一例外：挂屏幕根层并在框架初始化后置顶
//   （见 custom_lcd_display.cc 构造末尾），浮于全部框架页面之上——
//   修复 contract 前弹窗挂在天气页内、框架页面激活期间不可见的缺陷。
//   弹窗的显隐判定与提示音在 data_update_task.cc（放电 <20% 弹出，
//   回升 ≥25% 或充电隐藏）。

#include "custom_lcd_display.h"
#include <esp_log.h>

// 小智自带字体（低电量弹窗文案用，7415 常用汉字）
LV_FONT_DECLARE(font_uni16_global);  // ticket 47 R2

static const char *TAG = "CompatUI";

void CustomLcdDisplay::SetupCompatUI() {
    DisplayLockGuard lock(this);

    lv_obj_t *root = lv_screen_active();
    lv_obj_set_style_bg_color(root, lv_color_black(), 0);

    // ===== 基类占位容器：永久隐藏 =====
    compat_root_ = lv_obj_create(root);
    lv_obj_set_size(compat_root_, 400, 300);
    lv_obj_set_pos(compat_root_, 0, 0);
    lv_obj_set_style_border_width(compat_root_, 0, 0);
    lv_obj_set_style_pad_all(compat_root_, 0, 0);
    lv_obj_remove_flag(compat_root_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(compat_root_, LV_OBJ_FLAG_HIDDEN);

    // container_ 是基类 SetTheme 会操作的控件（本板已重写跳过，仍需非空兜底）
    container_ = lv_obj_create(compat_root_);
    lv_obj_set_size(container_, 1, 1);
    lv_obj_add_flag(container_, LV_OBJ_FLAG_HIDDEN);

    network_label_ = lv_label_create(compat_root_);
    lv_label_set_text(network_label_, "");
    lv_obj_add_flag(network_label_, LV_OBJ_FLAG_HIDDEN);

    battery_label_ = lv_label_create(compat_root_);
    lv_label_set_text(battery_label_, "");
    lv_obj_add_flag(battery_label_, LV_OBJ_FLAG_HIDDEN);

    status_label_ = lv_label_create(compat_root_);
    lv_label_set_text(status_label_, "");
    lv_obj_add_flag(status_label_, LV_OBJ_FLAG_HIDDEN);

    notification_label_ = lv_label_create(compat_root_);
    lv_label_set_text(notification_label_, "");
    lv_obj_add_flag(notification_label_, LV_OBJ_FLAG_HIDDEN);

    mute_label_ = lv_label_create(compat_root_);
    lv_label_set_text(mute_label_, "");
    lv_obj_add_flag(mute_label_, LV_OBJ_FLAG_HIDDEN);

    // emoji 占位（SetEmotion 已重写，不走基类，但成员须非空兜底）
    emoji_label_ = lv_label_create(compat_root_);
    lv_label_set_text(emoji_label_, "");
    lv_obj_add_flag(emoji_label_, LV_OBJ_FLAG_HIDDEN);

    emoji_image_ = lv_img_create(compat_root_);
    lv_obj_add_flag(emoji_image_, LV_OBJ_FLAG_HIDDEN);

    // chat_message_label_ 基类对话字幕占位（SetChatMessage 已重写走 ChatFeed
    // 桥接 + 音乐页标签，此指针仅作基类成员非空兜底）
    chat_message_label_ = lv_label_create(compat_root_);
    lv_label_set_text(chat_message_label_, "");
    lv_obj_add_flag(chat_message_label_, LV_OBJ_FLAG_HIDDEN);

    // ===== 全局低电量弹窗（屏幕根层，构造末尾由 lv_obj_move_foreground 置顶）=====
    low_battery_popup_ = lv_obj_create(root);
    lv_obj_set_scrollbar_mode(low_battery_popup_, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_size(low_battery_popup_, 320, 42);
    lv_obj_align(low_battery_popup_, LV_ALIGN_BOTTOM_MID, 0, -10);
    lv_obj_set_style_bg_color(low_battery_popup_, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(low_battery_popup_, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(low_battery_popup_, 2, 0);
    lv_obj_set_style_border_color(low_battery_popup_, lv_color_black(), 0);
    lv_obj_set_style_radius(low_battery_popup_, 12, 0);
    lv_obj_set_style_pad_all(low_battery_popup_, 6, 0);
    lv_obj_remove_flag(low_battery_popup_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(low_battery_popup_, LV_OBJ_FLAG_HIDDEN);
    low_battery_label_ = lv_label_create(low_battery_popup_);
    lv_obj_set_style_text_font(low_battery_label_, &font_uni16_global, 0);
    lv_obj_set_style_text_color(low_battery_label_, lv_color_black(), 0);
    lv_obj_set_style_text_align(low_battery_label_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_width(low_battery_label_, 300);
    lv_obj_center(low_battery_label_);
    lv_label_set_text(low_battery_label_, "电量低，请尽快充电");

    ESP_LOGI(TAG, "基类占位 + 低电量弹窗创建完成");
}
