// Hello 示范页（工单 02）
//
// 布局（400x300 反射屏，沿用天气站配色：黑底 + 白卡片黑字）：
// ┌────────────────────────────────────┐
// │            HELLO  (48px)           │
// │      页面框架示范 · Hello Page       │
// │  ┌──────────────────────────────┐  │
// │  │ 计数: 0                       │  │
// │  │ 按键: 无                      │  │
// │  │ 开机: 0 秒                    │  │
// │  └──────────────────────────────┘  │
// │  BOOT短按+1 KEY短按-1 BOOT长按返回   │
// │  BOOT双击=AI对话  KEY双击=预留       │
// └────────────────────────────────────┘
//
// 字体全部复用固件中已链接的字体（体积零增长）：
// - alibaba_puhui_48：ASCII（板级 assets，天气站大字钟同款）
// - font_uni16_global：GB2312 一级∪UI 补字（工单 47 全局资产）
#include "ui/apps/hello_page.h"

#include <cstdio>

#include "ui/framework/key_semantics.h"

// 声明固件中已存在的字体（不新增字体链接 = 固件体积零增长）
LV_FONT_DECLARE(alibaba_puhui_48);
LV_FONT_DECLARE(font_uni16_global);  // 工单 47 R2：全局 Unifont

namespace rlcd_ui {
namespace {

const char* KeyName(Key key) {
    return key == Key::kBoot ? "BOOT" : "KEY";
}

const char* ActionName(KeyAction action) {
    switch (action) {
        case KeyAction::kPressDown:   return "按下";
        case KeyAction::kRelease:     return "松开";
        case KeyAction::kShortPress:  return "短按";
        case KeyAction::kLongPress:   return "长按";
        case KeyAction::kDoubleClick: return "双击";
    }
    return "?";
}

lv_obj_t* MakeLabel(lv_obj_t* parent, const lv_font_t* font, lv_color_t color,
                    int x, int y, const char* text) {
    lv_obj_t* label = lv_label_create(parent);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, color, 0);
    lv_label_set_text(label, text);
    lv_obj_set_pos(label, x, y);
    return label;
}

}  // namespace

void HelloPage::Build(lv_obj_t* parent) {
    // 页面根容器：全屏、黑底、不可滚动；初始 HIDDEN（可见性约定见 page.h）
    root_ = lv_obj_create(parent);
    lv_obj_set_size(root_, 400, 300);
    lv_obj_set_pos(root_, 0, 0);
    lv_obj_set_style_bg_opa(root_, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(root_, lv_color_black(), 0);
    lv_obj_set_style_border_width(root_, 0, 0);
    lv_obj_set_style_pad_all(root_, 0, 0);
    lv_obj_remove_flag(root_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(root_, LV_OBJ_FLAG_HIDDEN);

    // 标题（ASCII，48px）
    lv_obj_t* title = MakeLabel(root_, &alibaba_puhui_48, lv_color_white(), 0, 14, "HELLO");
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 14);

    // 副标题（汉字，16px）
    lv_obj_t* subtitle = MakeLabel(root_, &font_uni16_global, lv_color_white(),
                                   0, 74, "页面框架示范 · 工单 02");
    lv_obj_align(subtitle, LV_ALIGN_TOP_MID, 0, 74);

    // 白色信息卡片（天气站 time_card 同款样式）
    lv_obj_t* card = lv_obj_create(root_);
    lv_obj_set_size(card, 340, 108);
    lv_obj_set_pos(card, 30, 104);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(card, lv_color_white(), 0);
    lv_obj_set_style_border_color(card, lv_color_black(), 0);
    lv_obj_set_style_border_width(card, 2, 0);
    lv_obj_set_style_radius(card, 6, 0);
    lv_obj_set_style_pad_all(card, 8, 0);
    lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    counter_label_ = MakeLabel(card, &font_uni16_global, lv_color_black(), 8, 6, "计数: 0");
    last_key_label_ = MakeLabel(card, &font_uni16_global, lv_color_black(), 8, 36, "按键: 无");
    uptime_label_ = MakeLabel(card, &font_uni16_global, lv_color_black(), 8, 66, "开机: - 秒");

    // 底部键位提示（两行）
    lv_obj_t* hint1 = MakeLabel(root_, &font_uni16_global, lv_color_white(), 0, 228,
                                "BOOT短按+1  KEY短按-1  BOOT长按返回");
    lv_obj_align(hint1, LV_ALIGN_TOP_MID, 0, 228);
    lv_obj_t* hint2 = MakeLabel(root_, &font_uni16_global, lv_color_white(), 0, 254,
                                "BOOT双击=AI对话  KEY双击=预留");
    lv_obj_align(hint2, LV_ALIGN_TOP_MID, 0, 254);

    // 语义标签（工单 54 单一事实源）：教学页保留行内中文提示文案，长按/双击
    // 文字牌取词走 KeySemanticsBoard（BOOT 长按=返回本页消费 / BOOT 双击=对话）
    KeySemanticsBoard::Instance().Publish(
        kPageId, KeySemantics{/*lead=*/nullptr, /*boot_long=*/"back",
                              /*user_long=*/nullptr, /*boot_double=*/"chat",
                              /*user_double=*/nullptr, /*tail=*/nullptr});
}

void HelloPage::OnEnter() {
    if (root_ == nullptr) {
        return;  // 框架保证 Build 先于 OnEnter；防御式判空
    }
    lv_obj_remove_flag(root_, LV_OBJ_FLAG_HIDDEN);
    RefreshCounter();
    RefreshLastKey();
    RefreshUptime();
}

void HelloPage::OnLeave() {
    if (root_ != nullptr) {
        lv_obj_add_flag(root_, LV_OBJ_FLAG_HIDDEN);
    }
}

// 工单 23 常驻内存预算：销毁整棵对象树（label 随树级联释放），指针全部置空。
// counter_/last_key_ 是逻辑状态（页面成员自持），重建后 OnEnter 照常刷回控件。
bool HelloPage::Destroy() {
    if (root_ != nullptr) {
        lv_obj_delete(root_);
        root_ = nullptr;
    }
    counter_label_ = nullptr;
    last_key_label_ = nullptr;
    uptime_label_ = nullptr;
    return true;
}

bool HelloPage::OnKey(const KeyEvent& key) {
    // 所有事件都刷新"最近按键"显示（含不消费的）
    last_key_ = key;
    have_last_key_ = true;
    RefreshLastKey();

    switch (key.action) {
        case KeyAction::kShortPress:
            if (key.key == Key::kBoot) {
                ++counter_;
                RefreshCounter();
                return true;  // 已消费
            }
            if (key.key == Key::kUser) {
                --counter_;
                RefreshCounter();
                return true;
            }
            return false;
        case KeyAction::kLongPress:
            if (key.key == Key::kBoot) {
                // 演示 NavRouter：投递返回（无历史时退出框架，宿主回调回主菜单）
                if (ctx_.nav != nullptr) {
                    ctx_.nav->GoBack();
                }
                return true;
            }
            return false;  // KEY 长按=确定：本页无选择场景，交给全局语义（工单 04）
        case KeyAction::kDoubleClick:
            if (key.key == Key::kBoot) {
                // 演示 AudioControl：开始/停止 AI 对话（spec 终稿 BOOT 双击语义）
                if (ctx_.audio != nullptr) {
                    ctx_.audio->ToggleChat();
                }
                return true;
            }
            return false;  // KEY 双击预留不绑定（spec）
        default:
            return false;  // 原始事件（按下/松开）本页不消费
    }
}

void HelloPage::OnRedraw() {
    RefreshUptime();
}

void HelloPage::RefreshCounter() {
    if (counter_label_ == nullptr) {
        return;
    }
    char buf[32];
    std::snprintf(buf, sizeof(buf), "计数: %d", counter_);
    lv_label_set_text(counter_label_, buf);
}

void HelloPage::RefreshLastKey() {
    if (last_key_label_ == nullptr) {
        return;
    }
    char buf[48];
    if (!have_last_key_) {
        std::snprintf(buf, sizeof(buf), "按键: 无");
    } else {
        std::snprintf(buf, sizeof(buf), "按键: %s %s", KeyName(last_key_.key),
                      ActionName(last_key_.action));
    }
    lv_label_set_text(last_key_label_, buf);
}

void HelloPage::RefreshUptime() {
    if (uptime_label_ == nullptr) {
        return;
    }
    char buf[48];
    if (ctx_.clock == nullptr) {
        std::snprintf(buf, sizeof(buf), "开机: - 秒");
    } else {
        // Millis() 约 49.7 天回绕，显示秒数足够
        uint32_t seconds = ctx_.clock->Millis() / 1000;
        std::snprintf(buf, sizeof(buf), "开机: %u 秒", static_cast<unsigned>(seconds));
    }
    lv_label_set_text(uptime_label_, buf);
}

}  // namespace rlcd_ui
