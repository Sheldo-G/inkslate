// 主菜单页实现（工单 05 契约 + 工单 35 视觉重做）。布局与键位契约见 menu_page.h 头注释。
//
// 弹簧缓动：自写二阶欠阻尼阶跃响应曲线（lv_anim 自定义 path，非 GPL 移植）：
//   s(p) = 1 - e^{-ζθp}·(cos(θ_d·p) + ζ/√(1-ζ²)·sin(θ_d·p))，归一化 s(1)=1
//   ζ=0.5（过冲 ≈18%，一次回弹收敛）、θ=2π×1.3（时长内约 1.3 个自然周期）
// 1-bit 置灰视觉：2×2 棋盘格抖动图块平铺（阈值管线下呈中性灰；半透明混合在
// RGB565→1-bit 阈值化后不可控，故不用 LV_OPA——见工单 05 Comments 记录）。
//
// 工单 35 视觉件：
// - 图标 = scripts/generate_menu_icons.py 生成的 A8 二值掩模（大 64/小 32），
//   渲染色走 image_recolor 样式（lv_draw_sw_img.c A8 快速路径：blend color =
//   recolor，掩模二值 → 阈值管线无灰边）；选中反白卡/置灰棋盘底 = 黑图标；
// - 进度点 = 静态点行图（12 点）+ 当前项胶囊对象；胶囊 x 由滑动条位置连续
//   换算（弹簧过冲也跟随），网格排布整组隐藏；
// - 状态栏三区文本 1Hz OnRedraw 刷新，"文本变化才写"（反射屏全刷慢）；
//   电量按 BatteryProvider 契约 10s 页面侧缓存（music_page 同款模式）；
// - 提示行 = 自制 font_hint_5x7（单像素笔画），文案由 kSem 语义标签拼装（工单 54）。
#include "ui/apps/menu_page.h"

#include <cstdio>
#include <cstring>
#include <math.h>

#include "ui/apps/home_model.h"  // WeekAbbr（全仓唯一星期表，pre-v1.2 清理轮去重）

LV_FONT_DECLARE(font_uni16_global);  // 工单 47 B2：菜单中文项名换 Unifont
LV_FONT_DECLARE(font_hint_5x7);

// 菜单图标（生成脚本产物，勿手改）：12 App + 通用兜底，各双尺寸
LV_IMAGE_DECLARE(ui_img_menu_chat_big);
LV_IMAGE_DECLARE(ui_img_menu_chat_small);
LV_IMAGE_DECLARE(ui_img_menu_weather_big);
LV_IMAGE_DECLARE(ui_img_menu_weather_small);
LV_IMAGE_DECLARE(ui_img_menu_worldclock_big);
LV_IMAGE_DECLARE(ui_img_menu_worldclock_small);
LV_IMAGE_DECLARE(ui_img_menu_calendar_big);
LV_IMAGE_DECLARE(ui_img_menu_calendar_small);
LV_IMAGE_DECLARE(ui_img_menu_music_big);
LV_IMAGE_DECLARE(ui_img_menu_music_small);
LV_IMAGE_DECLARE(ui_img_menu_pomodoro_big);
LV_IMAGE_DECLARE(ui_img_menu_pomodoro_small);
LV_IMAGE_DECLARE(ui_img_menu_recorder_big);
LV_IMAGE_DECLARE(ui_img_menu_recorder_small);
LV_IMAGE_DECLARE(ui_img_menu_pics_big);
LV_IMAGE_DECLARE(ui_img_menu_pics_small);
LV_IMAGE_DECLARE(ui_img_menu_settings_big);
LV_IMAGE_DECLARE(ui_img_menu_settings_small);
LV_IMAGE_DECLARE(ui_img_menu_hello_big);
LV_IMAGE_DECLARE(ui_img_menu_hello_small);
LV_IMAGE_DECLARE(ui_img_menu_listdemo_big);
LV_IMAGE_DECLARE(ui_img_menu_listdemo_small);
LV_IMAGE_DECLARE(ui_img_menu_webcfg_big);
LV_IMAGE_DECLARE(ui_img_menu_webcfg_small);
LV_IMAGE_DECLARE(ui_img_menu_app_big);
LV_IMAGE_DECLARE(ui_img_menu_app_small);
// 状态栏 WiFi 图标 + 滑动进度点行
LV_IMAGE_DECLARE(ui_img_menu_wifi);
LV_IMAGE_DECLARE(ui_img_menu_wifi_off);
LV_IMAGE_DECLARE(ui_img_menu_dots);

namespace rlcd_ui {
namespace {

// ---------- 弹簧曲线（滑动排布动画 path） ----------
constexpr float kSpringZeta = 0.5f;     // 阻尼比：过冲 ≈18%，一次回弹后收敛
constexpr float kSpringCycles = 1.3f;   // 动画时长内的自然周期数

float SpringRaw(float p) {
    const float theta = 6.283185307f * kSpringCycles;  // ωn·T
    const float zd = sqrtf(1.0f - kSpringZeta * kSpringZeta);
    const float decay = expf(-kSpringZeta * theta * p);
    const float phase = zd * theta * p;
    return 1.0f - decay * (cosf(phase) + (kSpringZeta / zd) * sinf(phase));
}

// ---------- 2×2 棋盘抖动图块（RGB565 4×4，平铺后阈值管线呈 50% 灰） ----------
const lv_image_dsc_t* MakeCheckerDsc() {
    static const uint16_t kPx[16] = {
        0xFFFF, 0xFFFF, 0x0000, 0x0000,
        0xFFFF, 0xFFFF, 0x0000, 0x0000,
        0x0000, 0x0000, 0xFFFF, 0xFFFF,
        0x0000, 0x0000, 0xFFFF, 0xFFFF,
    };
    static lv_image_dsc_t dsc = [] {
        lv_image_dsc_t d{};
        d.header.magic = LV_IMAGE_HEADER_MAGIC;
        d.header.cf = LV_COLOR_FORMAT_RGB565;
        d.header.flags = 0;
        d.header.w = 4;
        d.header.h = 4;
        d.header.stride = 8;  // 4px × 2B
        d.header.reserved_2 = 0;
        d.data_size = sizeof(kPx);
        d.data = reinterpret_cast<const uint8_t*>(kPx);
        return d;
    }();
    return &dsc;
}

// ---------- 图标映射表（page_id → 大/小 A8 掩模；未配 → 通用四宫格） ----------
struct MenuIconPair {
    const char* page_id;
    const lv_image_dsc_t* big;
    const lv_image_dsc_t* small;
};

const MenuIconPair kMenuIcons[] = {
    // 工单 43：主页槽位沿用房子图标（工单 35 round2 用户批注改型的"主页房子"
    // 造型，与主页仪表盘语义天然契合）；备忘 App 沿用列表造型图标（顶替
    // listdemo 菜单位置，造型语言延续）。
    {"home", &ui_img_menu_chat_big, &ui_img_menu_chat_small},
    {"memo", &ui_img_menu_listdemo_big, &ui_img_menu_listdemo_small},
    {"chat", &ui_img_menu_chat_big, &ui_img_menu_chat_small},
    {"weather", &ui_img_menu_weather_big, &ui_img_menu_weather_small},
    {"worldclock", &ui_img_menu_worldclock_big, &ui_img_menu_worldclock_small},
    {"calendar", &ui_img_menu_calendar_big, &ui_img_menu_calendar_small},
    {"music", &ui_img_menu_music_big, &ui_img_menu_music_small},
    {"pomodoro", &ui_img_menu_pomodoro_big, &ui_img_menu_pomodoro_small},
    {"recorder", &ui_img_menu_recorder_big, &ui_img_menu_recorder_small},
    {"pics", &ui_img_menu_pics_big, &ui_img_menu_pics_small},
    {"settings", &ui_img_menu_settings_big, &ui_img_menu_settings_small},
    {"hello", &ui_img_menu_hello_big, &ui_img_menu_hello_small},
    {"listdemo", &ui_img_menu_listdemo_big, &ui_img_menu_listdemo_small},
    {"webcfg", &ui_img_menu_webcfg_big, &ui_img_menu_webcfg_small},
};

const MenuIconPair& IconFor(const std::string& page_id) {
    for (const MenuIconPair& p : kMenuIcons) {
        if (page_id == p.page_id) return p;
    }
    static const MenuIconPair kFallback = {
        "app", &ui_img_menu_app_big, &ui_img_menu_app_small};
    return kFallback;
}

lv_obj_t* MakeLabel(lv_obj_t* parent, lv_color_t color, const char* text,
                    const lv_font_t* font) {
    lv_obj_t* label = lv_label_create(parent);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, color, 0);
    lv_label_set_text(label, text);
    return label;
}

// "文本变化才写"（反射屏全刷慢；music_page SetLabel 同款纪律）
void SetLabelIfChanged(lv_obj_t* label, const char* text) {
    if (label == nullptr) return;
    const char* cur = lv_label_get_text(label);
    if (cur == nullptr || std::strcmp(cur, text) != 0) {
        lv_label_set_text(label, text);
    }
}

std::string LabelText(const lv_obj_t* label) {
    if (label == nullptr) return std::string();
    const char* t = lv_label_get_text(label);
    return t != nullptr ? std::string(t) : std::string();
}

void SetVisible(lv_obj_t* obj, bool visible) {
    if (obj == nullptr) return;
    if (visible) {
        lv_obj_remove_flag(obj, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
    }
}

// 状态栏星期缩写（全栏无中文，工单 35）：rlcd_ui::WeekAbbr 单一来源
//（home_model.h，pre-v1.2 清理轮去重）

}  // namespace

const lv_image_dsc_t* MenuPage::CheckerDsc() {
    return MakeCheckerDsc();
}

// ---------- Page 生命周期 ----------

void MenuPage::Build(lv_obj_t* parent) {
    // 页面根容器：全屏黑底、不可滚动；初始 HIDDEN（可见性约定见 page.h）
    root_ = lv_obj_create(parent);
    lv_obj_set_size(root_, 400, 300);
    lv_obj_set_pos(root_, 0, 0);
    lv_obj_set_style_bg_opa(root_, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(root_, lv_color_black(), 0);
    lv_obj_set_style_border_width(root_, 0, 0);
    lv_obj_set_style_pad_all(root_, 0, 0);
    lv_obj_remove_flag(root_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(root_, LV_OBJ_FLAG_HIDDEN);

    // ===== 顶部常驻状态栏（工单 35：三区，全栏无中文） =====
    sbar_left_ = MakeLabel(root_, lv_color_white(), "--:-- --- --", &font_uni16_global);
    lv_obj_set_size(sbar_left_, 150, 16);
    lv_obj_set_pos(sbar_left_, 6, 4);
    lv_label_set_long_mode(sbar_left_, LV_LABEL_LONG_CLIP);

    sbar_mid_ = MakeLabel(root_, lv_color_white(), "--.-C --%", &font_uni16_global);
    lv_obj_set_size(sbar_mid_, 150, 16);
    lv_obj_set_pos(sbar_mid_, 125, 4);
    lv_obj_set_style_text_align(sbar_mid_, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(sbar_mid_, LV_LABEL_LONG_CLIP);

    sbar_right_ = MakeLabel(root_, lv_color_white(), "", &font_uni16_global);
    lv_obj_set_size(sbar_right_, 64, 16);
    lv_obj_set_pos(sbar_right_, 330, 4);
    lv_obj_set_style_text_align(sbar_right_, LV_TEXT_ALIGN_RIGHT, 0);
    lv_label_set_long_mode(sbar_right_, LV_LABEL_LONG_CLIP);

    sbar_wifi_ = lv_image_create(root_);
    lv_image_set_src(sbar_wifi_, &ui_img_menu_wifi);
    lv_obj_set_style_image_recolor(sbar_wifi_, lv_color_white(), 0);
    lv_obj_set_pos(sbar_wifi_, 306, 1);

    // 滑动排布：裁剪视口 + 水平条目带（动画移动 strip_）
    slide_view_ = lv_obj_create(root_);
    lv_obj_set_size(slide_view_, 400, kCardH + 6);
    lv_obj_set_pos(slide_view_, 0, kSlideY);
    lv_obj_set_style_bg_opa(slide_view_, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(slide_view_, 0, 0);
    lv_obj_set_style_pad_all(slide_view_, 0, 0);
    lv_obj_set_style_radius(slide_view_, 0, 0);
    lv_obj_remove_flag(slide_view_, LV_OBJ_FLAG_SCROLLABLE);

    strip_ = lv_obj_create(slide_view_);
    lv_obj_set_size(strip_, 400, kCardH);
    lv_obj_set_pos(strip_, StripXFor(0), 0);
    lv_obj_set_style_bg_opa(strip_, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(strip_, 0, 0);
    lv_obj_set_style_pad_all(strip_, 0, 0);
    lv_obj_set_style_radius(strip_, 0, 0);
    lv_obj_remove_flag(strip_, LV_OBJ_FLAG_SCROLLABLE);

    // 网格排布容器（4×3 单元格由 RebuildEntries 填充）
    grid_root_ = lv_obj_create(root_);
    lv_obj_set_size(grid_root_, 400, 300);
    lv_obj_set_pos(grid_root_, 0, 0);
    lv_obj_set_style_bg_opa(grid_root_, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(grid_root_, 0, 0);
    lv_obj_set_style_pad_all(grid_root_, 0, 0);
    lv_obj_set_style_radius(grid_root_, 0, 0);
    lv_obj_remove_flag(grid_root_, LV_OBJ_FLAG_SCROLLABLE);

    // ===== 滑动进度点（工单 35：点行静态图 + 当前项胶囊） =====
    dots_img_ = lv_image_create(root_);
    lv_image_set_src(dots_img_, &ui_img_menu_dots);
    lv_obj_set_pos(dots_img_, kDotFirstCx - 2, kDotsY);

    dot_capsule_ = lv_obj_create(root_);
    lv_obj_set_size(dot_capsule_, kCapsuleW, 4);
    lv_obj_set_pos(dot_capsule_, kDotFirstCx - kCapsuleW / 2, kDotsY);
    lv_obj_set_style_radius(dot_capsule_, 2, 0);  // 圆头短线（胶囊）
    lv_obj_set_style_bg_opa(dot_capsule_, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(dot_capsule_, lv_color_white(), 0);
    lv_obj_set_style_border_width(dot_capsule_, 0, 0);
    lv_obj_set_style_pad_all(dot_capsule_, 0, 0);
    lv_obj_remove_flag(dot_capsule_, LV_OBJ_FLAG_SCROLLABLE);

    // 置灰拒绝提示行（16px，仅拒绝时出现；两排布共用位置）
    status_label_ = MakeLabel(root_, lv_color_white(), " ", &font_uni16_global);
    lv_obj_set_size(status_label_, 400, 16);
    lv_obj_set_pos(status_label_, 0, kStatusY + 2);  // 47 R1 行高栅格 y+2
    lv_obj_set_style_text_align(status_label_, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(status_label_, LV_LABEL_LONG_CLIP);

    // 底部提示行（5×7 单像素笔画字体；Round 2 上移 2px 防字形底行贴边缺损，
    // 标签盒加高到 10px 容纳 7 行字形留余量）。工单 54：菜单页自带状态栏不走
    // PageChrome——提示行由 kSem 拼装 + 手动 Publish（文字牌同源消费）。
    KeySemanticsBoard::Instance().Publish(kPageId, kSem);
    const std::string hint_line = ComposeHintLine(kSem);
    hint_label_ = MakeLabel(root_, lv_color_white(), hint_line.c_str(), &font_hint_5x7);
    lv_obj_set_size(hint_label_, 400, 10);
    lv_obj_set_pos(hint_label_, 0, kHintY);
    lv_obj_set_style_text_align(hint_label_, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(hint_label_, LV_LABEL_LONG_CLIP);

    // 条目生成（注册表驱动）+ 排布读取（NVS）；控件由 ApplyLayout 懒构建
    // （只建当前排布，SRAM 预算见头注释）
    model_.Reload();
    model_.LoadLayout();
    ApplyLayout();
    RefreshStatusBar();
}

void MenuPage::OnEnter() {
    if (root_ == nullptr) {
        return;  // 框架保证 Build 先于 OnEnter；防御式判空
    }
    lv_obj_remove_flag(root_, LV_OBJ_FLAG_HIDDEN);
    // 注册表可能有新页面（Reload 点亮槽位）；设置可能被控制面改过（重读排布）
    model_.Reload();
    if (model_.count() != built_count_) {
        RebuildActiveLayout();
    }
    ClearStatus();
    ReloadLayoutFromSettings();
    RefreshStatusBar();
}

void MenuPage::OnLeave() {
    if (root_ != nullptr) {
        lv_obj_add_flag(root_, LV_OBJ_FLAG_HIDDEN);
    }
    // 停掉进行中的弹簧动画（隐藏页面上跑动画白费 CPU 且拖慢当前页刷新）
    if (strip_ != nullptr) {
        lv_anim_delete(const_cast<MenuPage*>(this), &MenuPage::StripAnimCb);
    }
}

// 工单 23 常驻内存预算：停动画 → 销毁整棵树（卡片/网格单元随树级联释放）→
// 复位排布懒构建标志与条目计数。model_（选中位/排布/条目表）是逻辑状态，
// 跨重建保持；重建走 Build→ApplyLayout 按当前排布重新懒构建控件。
bool MenuPage::Destroy() {
    if (strip_ != nullptr) {
        lv_anim_delete(const_cast<MenuPage*>(this), &MenuPage::StripAnimCb);
    }
    if (root_ != nullptr) {
        lv_obj_delete(root_);
        root_ = nullptr;
    }
    sbar_left_ = nullptr;
    sbar_mid_ = nullptr;
    sbar_right_ = nullptr;
    sbar_wifi_ = nullptr;
    hint_label_ = nullptr;
    status_label_ = nullptr;
    slide_view_ = nullptr;
    strip_ = nullptr;
    dots_img_ = nullptr;
    dot_capsule_ = nullptr;
    grid_root_ = nullptr;
    cards_.clear();
    cells_.clear();
    slide_built_ = false;
    grid_built_ = false;
    built_count_ = 0;
    return true;
}

bool MenuPage::OnKey(const KeyEvent& key) {
    if (key.action == KeyAction::kShortPress) {
        if (key.key == Key::kBoot) {
            model_.Next();  // 下一项（环绕）
            ClearStatus();
            OnSelectionMoved();
            return true;
        }
        if (key.key == Key::kUser) {
            model_.Prev();  // 上一项（环绕）
            ClearStatus();
            OnSelectionMoved();
            return true;
        }
        return false;
    }
    if (key.action == KeyAction::kLongPress && key.key == Key::kUser) {
        // KEY 长按 = 进入选中 App；置灰槽位拒绝并提示（工单 05 验收）
        if (model_.SelectedEnabled()) {
            UiLogf(ctx_.log, LogLevel::kInfo, "MenuPage", "enter: %s",
                   model_.SelectedPageId());
            if (ctx_.nav != nullptr) {
                ctx_.nav->NavigateTo(model_.SelectedPageId());
            }
        } else {
            ShowReject();
        }
        return true;
    }
    // BOOT 长按（顶层=退出框架回 legacy）/ BOOT 双击（AI 对话）→ 全局兜底；
    // KEY 双击（预留）/ 原始事件：不消费。
    return false;
}

// 工单 35：宿主 1Hz 重绘 → 状态栏三区刷新（文本变化才写）
void MenuPage::OnRedraw() {
    RefreshStatusBar();
}

// ---------- 排布切换（控制面 menuview / OnEnter 重读） ----------

void MenuPage::ReloadLayoutFromSettings() {
    model_.LoadLayout();
    UiLogf(ctx_.log, LogLevel::kInfo, "MenuPage", "layout: %s",
           MenuModel::LayoutName(model_.layout()));
    ApplyLayout();
}

void MenuPage::ApplyLayout() {
    if (root_ == nullptr) {
        return;
    }
    const bool slide = (model_.layout() == MenuLayout::kSlide);
    // 懒构建/销毁：内存中只保留当前排布的控件（SRAM 预算，工单 19 硬指标）
    if (slide && !slide_built_) {
        DestroyGridEntries();
        BuildSlideEntries();
    } else if (!slide && !grid_built_) {
        DestroySlideEntries();
        BuildGridEntries();
    }
    SetVisible(slide_view_, slide);
    SetVisible(grid_root_, !slide);
    // 工单 35 决策：进度点仅滑动排布呈现（网格位置由反白格表达，12 条目恰一页）
    SetVisible(dots_img_, slide);
    SetVisible(dot_capsule_, slide);
    if (slide) {
        // 直接落位（不播动画）：进入/切换排布时条目应立即可见
        if (strip_ != nullptr) {
            lv_anim_delete(const_cast<MenuPage*>(this), &MenuPage::StripAnimCb);
            const int x = StripXFor(model_.selected());
            lv_obj_set_x(strip_, x);
            UpdateDotCapsule(x);
        }
        RefreshSlideSelection();
    } else {
        RefreshGridPage();
    }
}

// ---------- 条目懒构建（卡片 / 网格单元；位置由进度点表达） ----------

void MenuPage::BuildSlideEntries() {
    if (strip_ == nullptr) {
        return;
    }
    const size_t n = model_.count();
    lv_obj_clean(strip_);
    cards_.clear();
    lv_obj_set_width(strip_, static_cast<int32_t>((n > 0 ? n : 1) * kCardPitch));
    for (size_t i = 0; i < n; ++i) {
        const MenuIconPair& icon = IconFor(model_.At(i).page_id);
        CardRefs refs;
        refs.obj = lv_obj_create(strip_);
        lv_obj_set_size(refs.obj, kCardW, kCardH);
        lv_obj_set_pos(refs.obj, static_cast<int32_t>(i) * kCardPitch, 0);
        lv_obj_set_style_radius(refs.obj, 8, 0);
        lv_obj_set_style_pad_all(refs.obj, 0, 0);
        lv_obj_remove_flag(refs.obj, LV_OBJ_FLAG_SCROLLABLE);

        refs.checker = lv_image_create(refs.obj);
        lv_image_set_src(refs.checker, CheckerDsc());
        lv_image_set_inner_align(refs.checker, LV_IMAGE_ALIGN_TILE);
        lv_obj_set_size(refs.checker, lv_pct(100), lv_pct(100));
        lv_obj_set_pos(refs.checker, 0, 0);

        // 上图标（64px A8 掩模；recolor 在 RefreshSlideSelection 定色）
        refs.icon = lv_image_create(refs.obj);
        lv_image_set_src(refs.icon, icon.big);
        lv_obj_align(refs.icon, LV_ALIGN_TOP_MID, 0, 34);

        // 下文字（16px CJK 字体，居中）
        refs.title = lv_label_create(refs.obj);
        lv_obj_set_style_text_font(refs.title, &font_uni16_global, 0);
        lv_obj_set_width(refs.title, kCardW - 16);
        lv_label_set_long_mode(refs.title, LV_LABEL_LONG_WRAP);
        lv_obj_set_style_text_align(refs.title, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_align(refs.title, LV_ALIGN_CENTER, 0, 28);

        refs.sub = lv_label_create(refs.obj);
        lv_obj_set_style_text_font(refs.sub, &font_uni16_global, 0);
        lv_label_set_text(refs.sub, "未上线");
        lv_obj_align(refs.sub, LV_ALIGN_BOTTOM_MID, 0, -31);

        cards_.push_back(refs);
    }
    slide_built_ = true;
    built_count_ = n;
}

void MenuPage::BuildGridEntries() {
    if (grid_root_ == nullptr) {
        return;
    }
    lv_obj_clean(grid_root_);
    cells_.clear();
    for (int c = 0; c < kGridPerPage; ++c) {
        const int col = c % kGridCols;
        const int row = c / kGridCols;
        CellRefs refs;
        refs.obj = lv_obj_create(grid_root_);
        lv_obj_set_size(refs.obj, 90, 70);
        lv_obj_set_pos(refs.obj, 5 + col * 100, kGridY + row * 78);
        lv_obj_set_style_radius(refs.obj, 6, 0);
        lv_obj_set_style_pad_all(refs.obj, 0, 0);
        lv_obj_remove_flag(refs.obj, LV_OBJ_FLAG_SCROLLABLE);

        refs.checker = lv_image_create(refs.obj);
        lv_image_set_src(refs.checker, CheckerDsc());
        lv_image_set_inner_align(refs.checker, LV_IMAGE_ALIGN_TILE);
        lv_obj_set_size(refs.checker, lv_pct(100), lv_pct(100));
        lv_obj_set_pos(refs.checker, 0, 0);

        // 工单 35：网格仅小图标（32px），不建文字标签
        refs.icon = lv_image_create(refs.obj);
        lv_obj_align(refs.icon, LV_ALIGN_CENTER, 0, 0);

        cells_.push_back(refs);
    }
    grid_built_ = true;
    built_count_ = model_.count();
}

void MenuPage::DestroySlideEntries() {
    if (strip_ != nullptr) {
        lv_anim_delete(const_cast<MenuPage*>(this), &MenuPage::StripAnimCb);
        lv_obj_clean(strip_);
    }
    cards_.clear();
    slide_built_ = false;
}

void MenuPage::DestroyGridEntries() {
    if (grid_root_ != nullptr) {
        lv_obj_clean(grid_root_);
    }
    cells_.clear();
    grid_built_ = false;
}

void MenuPage::RebuildActiveLayout() {
    if (slide_built_) {
        BuildSlideEntries();
    }
    if (grid_built_) {
        BuildGridEntries();
    }
}

// ---------- 选中位变化 ----------

void MenuPage::OnSelectionMoved() {
    const MenuEntry& entry = model_.At(static_cast<size_t>(model_.selected()));
    UiLogf(ctx_.log, LogLevel::kInfo, "MenuPage", "select %d/%d: %s(%s)%s",
           model_.selected() + 1, static_cast<int>(model_.count()),
           entry.page_id.c_str(), entry.title.c_str(),
           entry.enabled ? "" : " [置灰]");
    if (model_.layout() == MenuLayout::kSlide) {
        AnimateStripTo(model_.selected());
        RefreshSlideSelection();
    } else {
        RefreshGridPage();
    }
}

void MenuPage::AnimateStripTo(int selected) {
    if (strip_ == nullptr) {
        return;
    }
    const int32_t target = StripXFor(selected);
    // 动画中再次导航：从当前位置重定目标（弹簧手感的关键——不打断不跳变）
    lv_anim_delete(const_cast<MenuPage*>(this), &MenuPage::StripAnimCb);
    const int32_t current = static_cast<int32_t>(lv_obj_get_x(strip_));
    if (current == target) {
        return;
    }
    lv_anim_t anim;
    lv_anim_init(&anim);
    lv_anim_set_var(&anim, this);  // var=页面：回调内同步推进度胶囊（工单 35）
    lv_anim_set_exec_cb(&anim, &MenuPage::StripAnimCb);
    lv_anim_set_values(&anim, current, target);
    lv_anim_set_duration(&anim, kSpringDurationMs);
    lv_anim_set_path_cb(&anim, &MenuPage::SpringPathCb);
    lv_anim_start(&anim);
}

void MenuPage::RefreshSlideSelection() {
    const int sel = model_.selected();
    for (size_t i = 0; i < cards_.size(); ++i) {
        const CardRefs& refs = cards_[i];
        const MenuEntry& entry = model_.At(i);
        const bool selected = (static_cast<int>(i) == sel);

        // 选中 = 反白（白底黑字黑图标）；未选中可用 = 黑底白字白图标(2px 框)；
        // 置灰 = 棋盘抖动底 + 黑字黑图标 + 细框(1px) + "未上线"
        lv_obj_set_style_bg_opa(refs.obj, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(refs.obj, selected ? lv_color_white() : lv_color_black(), 0);
        lv_obj_set_style_border_color(refs.obj, selected ? lv_color_black() : lv_color_white(), 0);
        lv_obj_set_style_border_width(refs.obj, (selected || entry.enabled) ? 2 : 1, 0);
        lv_obj_set_style_text_color(refs.title, selected ? lv_color_black()
                                        : (entry.enabled ? lv_color_white() : lv_color_black()), 0);
        lv_label_set_text(refs.title, entry.title.c_str());
        // A8 掩模着色：与文字同色（lv_draw_sw_img.c A8 路径 blend color = recolor）
        lv_obj_set_style_image_recolor(refs.icon, selected ? lv_color_black()
                                        : (entry.enabled ? lv_color_white() : lv_color_black()), 0);
        SetVisible(refs.checker, !entry.enabled && !selected);
        SetVisible(refs.sub, !entry.enabled);
        lv_obj_set_style_text_color(refs.sub, lv_color_black(), 0);
    }
}

void MenuPage::RefreshGridPage() {
    const int page = model_.selected() / kGridPerPage;
    for (int c = 0; c < kGridPerPage && c < static_cast<int>(cells_.size()); ++c) {
        const CellRefs& refs = cells_[c];
        const int index = page * kGridPerPage + c;
        if (index >= static_cast<int>(model_.count())) {
            SetVisible(refs.obj, false);
            continue;
        }
        SetVisible(refs.obj, true);
        const MenuEntry& entry = model_.At(static_cast<size_t>(index));
        const bool selected = (index == model_.selected());
        lv_image_set_src(refs.icon, IconFor(entry.page_id).small);
        lv_obj_set_style_bg_opa(refs.obj, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(refs.obj, selected ? lv_color_white() : lv_color_black(), 0);
        lv_obj_set_style_border_color(refs.obj, selected ? lv_color_black() : lv_color_white(), 0);
        lv_obj_set_style_border_width(refs.obj, (selected || entry.enabled) ? 2 : 1, 0);
        // 网格无文字：选中反白格 = 黑图标，其余白图标（置灰 = 棋盘底黑图标）
        lv_obj_set_style_image_recolor(refs.icon, selected ? lv_color_black()
                                        : (entry.enabled ? lv_color_white() : lv_color_black()), 0);
        SetVisible(refs.checker, !entry.enabled && !selected);
    }
}

// ---------- 工单 35 状态栏（左时间日期 / 中温湿度 / 右 WiFi+电量） ----------

void MenuPage::RefreshStatusBar() {
    if (root_ == nullptr) {
        return;
    }
    char buf[48];

    // 左：时间+日期（英文/数字；墙钟未同步降级 --:--，music_page 同款判据）
    struct tm t;
    if (ctx_.clock != nullptr && ctx_.clock->IsTimeSynced() &&
        ctx_.clock->GetLocalTime(&t)) {
        std::snprintf(buf, sizeof(buf), "%02d:%02d %s %02d", t.tm_hour, t.tm_min,
                      WeekAbbr(t.tm_wday), t.tm_mday);
    } else {
        std::snprintf(buf, sizeof(buf), "--:-- --- --");
    }
    SetLabelIfChanged(sbar_left_, buf);

    // 中：SHTC3 实时温湿度（整数运算拼一位小数，避开浮点 printf 依赖）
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
    SetLabelIfChanged(sbar_mid_, buf);

    // 右：电池 %（BatteryProvider 契约：10s 页面侧缓存，music_page 同款模式）
    const uint32_t now = ctx_.clock != nullptr ? ctx_.clock->Millis() : 0;
    if (ctx_.battery != nullptr &&
        (last_battery_level_ == -2 ||
         static_cast<int32_t>(now - last_battery_ms_) >= 10000)) {
        last_battery_level_ = ctx_.battery->GetLevelPercent();
        last_battery_ms_ = now;
    }
    if (last_battery_level_ >= 0) {
        std::snprintf(buf, sizeof(buf), "%d%%", last_battery_level_);
    } else {
        buf[0] = '\0';  // 电量未知：留空
    }
    SetLabelIfChanged(sbar_right_, buf);

    // WiFi 图标（已连接/未连接两态；A8 掩模随栏着白色）
    if (sbar_wifi_ != nullptr) {
        const bool on = (ctx_.system != nullptr) ? ctx_.system->IsWifiConnected() : true;
        lv_image_set_src(sbar_wifi_, on ? &ui_img_menu_wifi : &ui_img_menu_wifi_off);
        lv_obj_set_style_image_recolor(sbar_wifi_, lv_color_white(), 0);
    }
}

// ---------- 工单 35 进度点（胶囊跟随滑动条连续落位） ----------

void MenuPage::UpdateDotCapsule(int strip_x) {
    if (dot_capsule_ == nullptr) {
        return;
    }
    // 滑动条位置 → 连续选中位：StripXFor(i) = 134 - 148·i 的反解
    const float base = static_cast<float>(StripXFor(0));
    float pos = (base - static_cast<float>(strip_x)) / static_cast<float>(kCardPitch);
    const float last = static_cast<float>(model_.count() > 0 ? model_.count() - 1 : 0);
    if (pos < 0.0f) pos = 0.0f;
    if (pos > last) pos = last;  // 弹簧过冲出界时钳在首末点
    const int cx = static_cast<int>(lroundf(kDotFirstCx + pos * kDotPitch));
    const int x = cx - kCapsuleW / 2;
    lv_obj_set_x(dot_capsule_, x);
    dot_capsule_x_ = x;
}

void MenuPage::ShowReject() {
    ++reject_count_;
    const MenuEntry& entry = model_.At(static_cast<size_t>(model_.selected()));
    UiLogf(ctx_.log, LogLevel::kInfo, "MenuPage", "reject: %s(%s) count=%d",
           entry.page_id.c_str(), entry.title.c_str(), reject_count_);
    if (status_label_ == nullptr) {
        return;
    }
    char buf[96];
    std::snprintf(buf, sizeof(buf), "「%s」尚未上线，敬请期待", entry.title.c_str());
    lv_label_set_text(status_label_, buf);
}

void MenuPage::ClearStatus() {
    if (status_label_ != nullptr) {
        lv_label_set_text(status_label_, " ");
    }
}

// ---------- 动画回调 ----------

// var = MenuPage*（工单 35：同帧推进度胶囊，指示器与卡片严格同步）
void MenuPage::StripAnimCb(void* page, int32_t value) {
    auto* self = static_cast<MenuPage*>(page);
    if (self->strip_ != nullptr) {
        lv_obj_set_x(self->strip_, value);
    }
    self->UpdateDotCapsule(value);
}

int32_t MenuPage::SpringPathCb(const lv_anim_t* anim) {
    if (anim == nullptr || anim->duration == 0 || anim->act_time >= static_cast<int32_t>(anim->duration)) {
        return anim != nullptr ? anim->end_value : 0;
    }
    if (anim->act_time <= 0) {
        return anim->start_value;
    }
    const float p = static_cast<float>(anim->act_time) / static_cast<float>(anim->duration);
    const float s = SpringRaw(p) / SpringRaw(1.0f);  // 归一化：终点精确落位
    // lroundf：浮点截断会让终点差 1px（-13.99 → -13），四舍五入保证精确落位
    return static_cast<int32_t>(lroundf(
        anim->start_value + s * static_cast<float>(anim->end_value - anim->start_value)));
}

// ---------- 观测面 ----------

int MenuPage::strip_x() const {
    return strip_ != nullptr ? static_cast<int>(lv_obj_get_x(strip_)) : 0;
}

bool MenuPage::slide_anim_running() const {
    return strip_ != nullptr &&
           lv_anim_get(const_cast<MenuPage*>(this), &MenuPage::StripAnimCb) != nullptr;
}

bool MenuPage::dots_visible() const {
    return dots_img_ != nullptr && !lv_obj_has_flag(dots_img_, LV_OBJ_FLAG_HIDDEN);
}

std::string MenuPage::status_left() const { return LabelText(sbar_left_); }
std::string MenuPage::status_mid() const { return LabelText(sbar_mid_); }
std::string MenuPage::status_right() const { return LabelText(sbar_right_); }

}  // namespace rlcd_ui
