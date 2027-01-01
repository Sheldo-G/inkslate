#ifndef RLCD_UI_APPS_LABEL_UTIL_H
#define RLCD_UI_APPS_LABEL_UTIL_H

// LVGL 标签/行样式共享小件（工单 51 延后项 2：跨页拷贝收敛为单一实现）。
//
// 收敛来源（语义逐位保持）：
// - SetLabelIfChanged：page_chrome.cc PageChrome::SetLabelIfChanged（外部缓存版，
//   const char*）≈ home_page.cc SetTextIfChanged（std::string 版）——"文本变化
//   才写"纪律的单一实现（1-bit 反射屏脏区即整屏推送，避免无谓刷新）。
//   注：menu/music/pomodoro/recorder/pics 各页另有"现读控件文本"变体
//   （lv_label_get_text 比较、无外部缓存），机制不同不在本次收敛范围。
// - SetRowInverted：memo_page.cc（选中/待删闪烁行反白）与 home_combination.cc
//   （imminent 日程行反白）两份拷贝——统一为显式白底版（memo 原版依赖主题
//   默认 bg_color=白，显式化后渲染逐位一致，sim 基线截图核证）。
#include <lvgl.h>

#include <cstring>
#include <string>

namespace rlcd_ui {

// "文本变化才写"（外部缓存版）：text 与 *cache 相同则不触碰控件。
// cache 由持有方管理生命周期（页面视图态，Destroy 时随页面复位清空）。
inline void SetLabelIfChanged(lv_obj_t* label, const char* text, std::string* cache) {
    if (label == nullptr || cache == nullptr || text == nullptr) {
        return;
    }
    if (*cache == text) {
        return;  // 文本不变不写 label（1-bit 屏避免无谓脏区 → 整屏推送）
    }
    *cache = text;
    lv_label_set_text(label, text);
}

inline void SetLabelIfChanged(lv_obj_t* label, const std::string& text,
                              std::string* cache) {
    SetLabelIfChanged(label, text.c_str(), cache);
}

// "文本变化才写"（现读控件版，免外部缓存）：与控件当前文本逐字节相同则不触碰。
inline void SetLabelTextIfChanged(lv_obj_t* label, const char* text) {
    if (label == nullptr || text == nullptr) {
        return;
    }
    const char* cur = lv_label_get_text(label);
    if (cur != nullptr && std::strcmp(cur, text) == 0) {
        return;
    }
    lv_label_set_text(label, text);
}

// "可见性变化才写"（工单 69）：LVGL 9 中 add/remove LV_OBJ_FLAG_HIDDEN 无条件写
// 可能触发脏区失效，仅在当前标志与目标不一致时触碰控件。
inline void SetObjVisibleIfChanged(lv_obj_t* obj, bool visible) {
    if (obj == nullptr) {
        return;
    }
    const bool hidden = lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN);
    if (visible && hidden) {
        lv_obj_remove_flag(obj, LV_OBJ_FLAG_HIDDEN);
    } else if (!visible && !hidden) {
        lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
    }
}

// "图像源变化才写"（工单 69）：同一图标描述符指针不重复 lv_image_set_src。
inline void SetImageSrcIfChanged(lv_obj_t* img, const void* src) {
    if (img == nullptr || lv_image_get_src(img) == src) {
        return;
    }
    lv_image_set_src(img, src);
}

// 行反白（选中/待删闪烁/imminent 共用 1-bit 视觉语义）：白底黑字整行。
// 工单 69 同值短路：若背景透明度与字色已一致（且反白时背景已为白），不写样式，
// 消除 250ms/1Hz 周期刷新对 1-bit 屏的稳态空闲整帧推送。
inline void SetRowInverted(lv_obj_t* row, bool inverted) {
    if (row == nullptr) {
        return;
    }
    const lv_opa_t want_opa = inverted ? LV_OPA_COVER : LV_OPA_TRANSP;
    const lv_color_t want_fg = inverted ? lv_color_black() : lv_color_white();
    const lv_color_t want_bg = lv_color_white();
    if (lv_obj_get_style_bg_opa(row, LV_PART_MAIN) == want_opa &&
        lv_color_eq(lv_obj_get_style_text_color(row, LV_PART_MAIN), want_fg) &&
        (!inverted || lv_color_eq(lv_obj_get_style_bg_color(row, LV_PART_MAIN), want_bg))) {
        return;
    }
    lv_obj_set_style_bg_opa(row, want_opa, 0);
    lv_obj_set_style_bg_color(row, want_bg, 0);
    lv_obj_set_style_text_color(row, want_fg, 0);
}

}  // namespace rlcd_ui

#endif  // RLCD_UI_APPS_LABEL_UTIL_H
