// PageChrome 实现（工单 46）。组件契约/几何/集成模式见 page_chrome.h 头注释。
//
// 反色状态栏取样式基准 = 主菜单状态栏（menu_page.cc RefreshStatusBar，工单 35），
// 配色整体反转（黑底白字 → 白底黑字）。三区数据同源、"文本变化才写"、电量 10s
// 页面侧缓存、WiFi/电池图标档位变化才换 src——全部沿用主菜单已验证的刷新纪律。
// 字体复用固件已链接的 font_uni16_global（状态栏）+ font_hint_5x7（提示行），体积零增长。
// 图标复用 assets/icons 既有 24×24 RGB565 黑-on-白资产（wifi/wifi_low/wifi_off +
// battery_full/medium/low/charging），天然适配白底反色栏，无需 recolor。
#include "ui/apps/page_chrome.h"

#include <cstdio>
#include <cstring>
#include <math.h>

#include "ui/apps/home_model.h"  // WeekAbbr（全仓唯一星期表，pre-v1.2 清理轮去重）

LV_FONT_DECLARE(font_uni16_global);  // 工单 47 B1：Unifont 全局资产
LV_FONT_DECLARE(font_hint_5x7);

// WiFi 三态图标（24×24 RGB565，黑-on-白；assets/icons，与反色栏白底无缝融合）
LV_IMAGE_DECLARE(ui_img_wifi);
LV_IMAGE_DECLARE(ui_img_wifi_low);
LV_IMAGE_DECLARE(ui_img_wifi_off);
// 电池图标（24×24 RGB565，黑-on-白；charging 内嵌闪电 = 充电态）
LV_IMAGE_DECLARE(ui_img_battery_full);
LV_IMAGE_DECLARE(ui_img_battery_medium);
LV_IMAGE_DECLARE(ui_img_battery_low);
LV_IMAGE_DECLARE(ui_img_battery_charging);

namespace rlcd_ui {
namespace {

// 状态栏三区几何（400px 宽；镜像主菜单状态栏 x 布局，右区扩为 WiFi+电池图标+%）
constexpr int kLeftX = 6, kLeftW = 150;
constexpr int kCenterX = 125, kCenterW = 150;
constexpr int kTextY = 4, kTextH = 16;      // 16px 文字在 24px 栏内垂直居中
constexpr int kWifiX = 298;                  // WiFi 图标 24×24
constexpr int kBattX = 322;                  // 电池图标 24×24
constexpr int kRightX = 348, kRightW = 46;   // 电池 % 文本（右对齐，右缘 394）

// 电池图标档位（batt_icon_rendered_ 的取值；-1=未渲染，触发首次设置）
enum {
    kBattHide = 0,
    kBattLow,
    kBattMedium,
    kBattFull,
    kBattCharging,
};

const lv_image_dsc_t* WifiIconFor(int level) {
    switch (level) {
        case 2: return &ui_img_wifi;       // good
        case 1: return &ui_img_wifi_low;   // 弱信号
        default: return &ui_img_wifi_off;  // off / 未知
    }
}

const lv_image_dsc_t* BattIconFor(int icon) {
    switch (icon) {
        case kBattCharging: return &ui_img_battery_charging;
        case kBattFull: return &ui_img_battery_full;
        case kBattMedium: return &ui_img_battery_medium;
        case kBattLow: return &ui_img_battery_low;
        default: return nullptr;  // kBattHide
    }
}

lv_obj_t* MakeBarLabel(lv_obj_t* parent, int x, int w, lv_text_align_t align) {
    lv_obj_t* label = lv_label_create(parent);
    lv_obj_set_style_text_font(label, &font_uni16_global, 0);
    lv_obj_set_style_text_color(label, lv_color_black(), 0);  // 反色：黑字
    lv_obj_set_size(label, w, kTextH);
    lv_obj_set_pos(label, x, kTextY);
    lv_obj_set_style_text_align(label, align, 0);
    lv_label_set_long_mode(label, LV_LABEL_LONG_CLIP);
    lv_label_set_text(label, "");
    return label;
}

}  // namespace

void PageChrome::Build(lv_obj_t* page_root, const char* hint_text) {
    if (page_root == nullptr) {
        return;
    }
    hint_text_ = hint_text != nullptr ? hint_text : "";

    // ---- 顶部反色状态栏：白底容器（400×kBarH）+ 三区控件 ----
    bar_ = lv_obj_create(page_root);
    lv_obj_set_size(bar_, 400, kBarH);
    lv_obj_set_pos(bar_, 0, 0);
    lv_obj_set_style_bg_opa(bar_, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(bar_, lv_color_white(), 0);  // 反色：白底
    lv_obj_set_style_border_width(bar_, 0, 0);
    lv_obj_set_style_radius(bar_, 0, 0);
    lv_obj_set_style_pad_all(bar_, 0, 0);
    lv_obj_remove_flag(bar_, LV_OBJ_FLAG_SCROLLABLE);

    left_label_ = MakeBarLabel(bar_, kLeftX, kLeftW, LV_TEXT_ALIGN_LEFT);
    center_label_ = MakeBarLabel(bar_, kCenterX, kCenterW, LV_TEXT_ALIGN_CENTER);

    wifi_img_ = lv_image_create(bar_);
    lv_obj_set_pos(wifi_img_, kWifiX, 0);
    batt_img_ = lv_image_create(bar_);
    lv_obj_set_pos(batt_img_, kBattX, 0);

    right_label_ = MakeBarLabel(bar_, kRightX, kRightW, LV_TEXT_ALIGN_RIGHT);

    // ---- 底部提示行（5×7 单像素笔画，白字黑底，贴底居中）----
    hint_label_ = lv_label_create(page_root);
    lv_obj_set_style_text_font(hint_label_, &font_hint_5x7, 0);
    lv_obj_set_style_text_color(hint_label_, lv_color_white(), 0);
    lv_obj_set_size(hint_label_, 400, kHintH);
    lv_obj_set_pos(hint_label_, 0, kHintY);
    lv_obj_set_style_text_align(hint_label_, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(hint_label_, LV_LABEL_LONG_CLIP);
    lv_label_set_text(hint_label_, hint_text_.c_str());

    // ---- 归属行（工单 59 R4，用户二次批注："By QWeather 放屏幕右下角跟快捷键
    // 提示放一行，贴着屏幕下边缘用当前字号"）----
    // 与 hint 同几何（y=kHintY / h=kHintH / font_hint_5x7）→ 字形基线天然对齐；
    // 右对齐盒 x324..394（右缘 6px 边距，ink x328..393）——与头部更新戳/指标格
    // x394 同右缘纪律。全页 hint 串盘点（票 59 Comments）：归属显示页（home 两态
    // 22/34 字符、weather 27 字符）居中 hint 右端 ≤x302，与 ink 左界 x328 零重叠
    // ≥26px；其余页不显示（范围裁决），几何冲突页（recorder list 47 字符右端
    // x341 等 4 页）恰证全局方案不可行。
    attribution_label_ = lv_label_create(page_root);
    lv_obj_set_style_text_font(attribution_label_, &font_hint_5x7, 0);
    lv_obj_set_style_text_color(attribution_label_, lv_color_white(), 0);
    lv_obj_set_size(attribution_label_, 70, kHintH);
    lv_obj_set_pos(attribution_label_, 394 - 70, kHintY);
    lv_obj_set_style_text_align(attribution_label_, LV_TEXT_ALIGN_RIGHT, 0);
    lv_label_set_long_mode(attribution_label_, LV_LABEL_LONG_CLIP);
    lv_label_set_text(attribution_label_, kAttributionText);
    if (!attribution_visible_) {
        lv_obj_add_flag(attribution_label_, LV_OBJ_FLAG_HIDDEN);  // 默认隐藏（门控在页面）
    }

    // 首次全量刷新（Build 后立即呈现，不等下一次 OnRedraw）
    Refresh();
}

void PageChrome::Build(lv_obj_t* page_root, const char* page_id, const KeySemantics& sem) {
    sem_ = sem;
    KeySemanticsBoard::Instance().Publish(page_id, sem);
    const std::string hint = ComposeHintLine(sem);
    Build(page_root, hint.c_str());
}

void PageChrome::Destroy() {
    // 对象树随页面 root 级联销毁；这里只复位指针 + "变化才写"缓存（视图态）。
    // 配置（center_mode_/center_custom_/hint_text_）是逻辑态，跨重建保持。
    bar_ = nullptr;
    left_label_ = nullptr;
    center_label_ = nullptr;
    wifi_img_ = nullptr;
    batt_img_ = nullptr;
    right_label_ = nullptr;
    hint_label_ = nullptr;
    attribution_label_ = nullptr;  // 工单 59 R4：逻辑态 attribution_visible_ 跨重建保持
    left_cache_.clear();
    center_cache_.clear();
    right_cache_.clear();
    wifi_level_rendered_ = -1;
    batt_icon_rendered_ = -1;
    battery_level_ = -2;  // 强制重建后首次 Refresh 重新采样
    charging_ = false;
    last_battery_ms_ = 0;
}

void PageChrome::Refresh() {
    if (bar_ == nullptr) {
        return;
    }
    RefreshLeft();
    RefreshCenter();
    RefreshRight();
}

void PageChrome::SetBarVisible(bool visible) {
    if (bar_ == nullptr) {
        return;
    }
    if (visible) {
        lv_obj_remove_flag(bar_, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(bar_, LV_OBJ_FLAG_HIDDEN);
    }
}

void PageChrome::SetHintVisible(bool visible) {
    if (hint_label_ == nullptr) {
        return;
    }
    if (visible) {
        lv_obj_remove_flag(hint_label_, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(hint_label_, LV_OBJ_FLAG_HIDDEN);
    }
}

void PageChrome::SetAttributionVisible(bool visible) {
    // 逻辑态先行（Build 前调用也生效——Build 按逻辑态挂载）；未变短路：
    // 页面 1Hz Refresh 内重复调用零脏区（"文本不变不写"的显隐版纪律）
    if (attribution_visible_ == visible) {
        return;
    }
    attribution_visible_ = visible;
    if (attribution_label_ != nullptr) {
        if (visible) {
            lv_obj_remove_flag(attribution_label_, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(attribution_label_, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

void PageChrome::SetCenterMode(Center mode) {
    center_mode_ = mode;
    center_cache_.clear();  // 模式切换：强制下次 Refresh 重写中区
}

void PageChrome::SetCenterText(const char* text) {
    std::string t = text != nullptr ? text : "";
    if (center_custom_ == t) {
        return;  // 未变：不制造脏区（多视图页每帧调用安全）
    }
    center_custom_ = t;
    if (center_mode_ == Center::kCustom) {
        center_cache_.clear();  // 自定义文案变更：强制下次 Refresh 重写中区
    }
}

void PageChrome::SetHintText(const char* text) {
    std::string t = text != nullptr ? text : "";
    if (hint_text_ == t) {
        return;  // 未变：不制造脏区
    }
    hint_text_ = t;
    if (hint_label_ != nullptr) {
        lv_label_set_text(hint_label_, hint_text_.c_str());
    }
}

void PageChrome::SetKeySemantics(const char* page_id, const KeySemantics& sem) {
    sem_ = sem;
    KeySemanticsBoard::Instance().Publish(page_id, sem);  // 文字牌同源消费
    const std::string hint = ComposeHintLine(sem);        // 提示行同源拼装
    SetHintText(hint.c_str());
}

bool PageChrome::bar_visible() const {
    return bar_ != nullptr && !lv_obj_has_flag(bar_, LV_OBJ_FLAG_HIDDEN);
}

bool PageChrome::hint_visible() const {
    return hint_label_ != nullptr && !lv_obj_has_flag(hint_label_, LV_OBJ_FLAG_HIDDEN);
}

void PageChrome::SetLabelIfChanged(lv_obj_t* label, const char* text, std::string* cache) {
    if (label == nullptr) {
        return;
    }
    if (*cache == text) {
        return;  // 文本不变不写 label（1-bit 屏避免无谓脏区 → 整屏推送）
    }
    *cache = text;
    lv_label_set_text(label, text);
}

// 左区：时间+日期（英文/数字；墙钟未同步降级 --:--，menu/music 同款判据）
void PageChrome::RefreshLeft() {
    char buf[48];
    struct tm t;
    if (ctx_.clock != nullptr && ctx_.clock->IsTimeSynced() &&
        ctx_.clock->GetLocalTime(&t)) {
        std::snprintf(buf, sizeof(buf), "%02d:%02d %s %02d", t.tm_hour, t.tm_min,
                      WeekAbbr(t.tm_wday), t.tm_mday);
    } else {
        std::snprintf(buf, sizeof(buf), "--:-- --- --");
    }
    SetLabelIfChanged(left_label_, buf, &left_cache_);
}

// 中区：默认 SHTC3 温湿度（整数拼一位小数，避开浮点 printf 依赖，menu 同款）；
// kCustom 模式渲染页面设置的自定义文案（工单 44：城市+实况）。
void PageChrome::RefreshCenter() {
    char buf[48];
    if (center_mode_ == Center::kCustom) {
        SetLabelIfChanged(center_label_, center_custom_.c_str(), &center_cache_);
        return;
    }
    float temp_c = 0.0f, hum = 0.0f;
    if (ctx_.env != nullptr && ctx_.env->GetTempHumidity(&temp_c, &hum)) {
        const int deci = static_cast<int>(lroundf(temp_c * 10.0f));
        const int ipart = deci / 10;
        int fpart = deci % 10;
        if (fpart < 0) fpart = -fpart;
        std::snprintf(buf, sizeof(buf), "%d.%dC %d%%", ipart, fpart,
                      static_cast<int>(lroundf(hum)));
    } else {
        std::snprintf(buf, sizeof(buf), "--.-C --%%");
    }
    SetLabelIfChanged(center_label_, buf, &center_cache_);
}

// 右区：电池 %（10s 缓存）+ 电池图标（档位/充电）+ WiFi 图标（三态）。
void PageChrome::RefreshRight() {
    // 电量采样（BatteryProvider 契约：10s 页面侧缓存，menu/music 同款模式）
    const uint32_t now = ctx_.clock != nullptr ? ctx_.clock->Millis() : 0;
    if (ctx_.battery != nullptr &&
        (battery_level_ == -2 ||
         static_cast<int32_t>(now - last_battery_ms_) >= 10000)) {
        battery_level_ = ctx_.battery->GetLevelPercent();
        charging_ = ctx_.battery->IsCharging();
        last_battery_ms_ = now;
    }

    // 电池 % 文本
    char buf[16];
    if (battery_level_ >= 0) {
        std::snprintf(buf, sizeof(buf), "%d%%", battery_level_);
    } else {
        buf[0] = '\0';  // 电量未知：留空
    }
    SetLabelIfChanged(right_label_, buf, &right_cache_);

    // 电池图标档位（充电优先；否则按电量分三档；未知隐藏）
    int batt_icon;
    if (charging_) {
        batt_icon = kBattCharging;
    } else if (battery_level_ < 0) {
        batt_icon = kBattHide;
    } else if (battery_level_ >= 70) {
        batt_icon = kBattFull;
    } else if (battery_level_ >= 40) {
        batt_icon = kBattMedium;
    } else {
        batt_icon = kBattLow;
    }
    if (batt_img_ != nullptr && batt_icon != batt_icon_rendered_) {
        batt_icon_rendered_ = batt_icon;
        const lv_image_dsc_t* src = BattIconFor(batt_icon);
        if (src != nullptr) {
            lv_image_set_src(batt_img_, src);
            lv_obj_remove_flag(batt_img_, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(batt_img_, LV_OBJ_FLAG_HIDDEN);
        }
    }

    // WiFi 图标（三态：off/low/good；档位变化才换 src）
    int level = 2;  // 缺服务时乐观显示满格（与 SystemControl::IsWifiConnected 默认一致）
    if (ctx_.system != nullptr) {
        switch (ctx_.system->GetWifiLevel()) {
            case WifiLevel::kOff: level = 0; break;
            case WifiLevel::kLow: level = 1; break;
            case WifiLevel::kGood:
            default: level = 2; break;
        }
    }
    if (wifi_img_ != nullptr && level != wifi_level_rendered_) {
        wifi_level_rendered_ = level;
        lv_image_set_src(wifi_img_, WifiIconFor(level));
    }
}

}  // namespace rlcd_ui
