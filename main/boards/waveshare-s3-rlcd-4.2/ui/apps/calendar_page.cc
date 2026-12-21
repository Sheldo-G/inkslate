// 月历页实现（工单 10；工单 25 内存水位瘦身；工单 41 R2 用户驱动修订：
// 农历完整格高 / 底部按键提示行 / 日程条按键开关两档几何）。布局/键位/刷新
// 策略契约见 calendar_page.h 头注释。字体复用固件已链接的 font_uni16_global +
// font_hint_5x7（提示行，工单 35/41 先例），体积零增长。
//
// ===== 工单 25 瘦身设计（目标：常驻 16.9KB → ~11KB，回收 ≥5KB）=====
// 全部视觉属性——含每个控件唯一的 x/y/w/h——烘进**编译期 const 样式**
//（LV_STYLE_CONST_INIT：属性数组与样式结构都落 .rodata/flash，零堆、零 .bss、
// 跨 Build/Destroy 常驻成本为 0）；对象侧只挂 1 个样式引用，本地样式堆块归零；
// 格子视觉态 = 组合样式（档×4 态），状态切换用 lv_obj_replace_style 原位换指针
//（零分配）；状态经 cell_style_/row_style_/bar_style_ 缓存去重。
// 工单 41 R2：两档几何（日程条收起/展开）= 行/格 const 样式各两套（12 行样式 +
// 8 格样式），换档只换样式指针 + 格文本行模式，零控件创建销毁。
// 像素级零回归护栏：sim render 10.x（网格/描边/反白/农历完整逐像素断言）+
// 14.7（销毁重建视觉态 characterization）+ 快照 PNG 字节比对（evidence/t25/t41）。
#include "ui/apps/calendar_page.h"

#include <cstdio>

#include "ui/apps/dayview_page.h"  // 工单 41：KEY 长按跳转日视图（kPageId/SetTargetDate）

LV_FONT_DECLARE(font_uni16_global);  // 工单 47 B2：农历/节气/日程动态中文
LV_FONT_DECLARE(font_hint_5x7);

namespace rlcd_ui {
namespace {

// 布局常量（400×300；契约图见 calendar_page.h）
// 工单 46：顶部标题行迁入 PageChrome 反色状态栏中区（视图月/imminent），周表头
// 下移到 y24 让位状态栏（y0..23），网格保持 y40（6 行×41px 农历完整不裁切）。
constexpr int kWeekdayY = 24;
constexpr int kGridY = 40;
constexpr int kCellW = 57;   // 7 列 × 57 = 399（末列余 1px 边距）
constexpr int kRowW = kCellW * 7;
// 两档几何（工单 41 R2）：档0 收起 = 格高 41（16px 字体两行 line_height 20×2
// + 1px 余量 → 农历/节气完整不裁切）；档1 展开 = 格高 31（仅公历日单行）+
// 分隔线 + 3 行日程条（20px/行 = 16px 字体单行完整）
constexpr int kCellH[2] = {41, 31};
constexpr int kSepY = 226;   // 档1 分隔线（档0 隐藏）
constexpr int kBarY = 227;   // 档1 日程条首行
constexpr int kBarH = 20;

const char* const kWeekNames[7] = {"一", "二", "三", "四", "五", "六", "日"};

// 语义标签（工单 46/54 单一事实源：提示行 + 长按/双击文字牌同源拼装）：
// BOOT 短按=下月 / KEY 短按=上月（lead 段）/ BOOT 长按=回主菜单（全局兜底）/
// KEY 长按=日视图 / KEY 双击=日程条开关（"K x2 bar" 归一为 "2x K bar" 段式）
constexpr KeySemantics kSem{
    /*lead=*/"B month+  K month-", /*boot_long=*/"menu", /*user_long=*/"day",
    /*boot_double=*/nullptr, /*user_double=*/"bar", /*tail=*/nullptr};

// ===== 编译期 const 样式（工单 25；.rodata 常驻 flash，零内部 SRAM 成本） =====
// lv_color_t 聚合序 = {blue, green, red}；纯白/纯黑与序无关。
constexpr lv_color_t kWhite = {255, 255, 255};
constexpr lv_color_t kBlack = {0, 0, 0};

// ---- 页面根容器：全屏黑底（x/y 默认 0，无需 set_pos）----
const lv_style_const_prop_t kRootProps[] = {
    {.prop = LV_STYLE_WIDTH, .value = {.num = 400}},
    {.prop = LV_STYLE_HEIGHT, .value = {.num = 300}},
    {.prop = LV_STYLE_BG_OPA, .value = {.num = LV_OPA_COVER}},
    {.prop = LV_STYLE_BG_COLOR, .value = {.color = kBlack}},
    {.prop = LV_STYLE_BORDER_WIDTH, .value = {.num = 0}},
    {.prop = LV_STYLE_PAD_TOP, .value = {.num = 0}},
    {.prop = LV_STYLE_PAD_BOTTOM, .value = {.num = 0}},
    {.prop = LV_STYLE_PAD_LEFT, .value = {.num = 0}},
    {.prop = LV_STYLE_PAD_RIGHT, .value = {.num = 0}},
    LV_STYLE_CONST_PROPS_END,
};
LV_STYLE_CONST_INIT(kStRoot, kRootProps);

// ---- 周表头 ×7：仅 x 不同（烘入各自样式，对象零本地属性）----
#define RLCD_CALENDAR_WEEKDAY_PROPS(IDX)                                    \
    {.prop = LV_STYLE_X, .value = {.num = (IDX) * kCellW}},                 \
    {.prop = LV_STYLE_Y, .value = {.num = kWeekdayY}},                      \
    {.prop = LV_STYLE_WIDTH, .value = {.num = kCellW}},                     \
    {.prop = LV_STYLE_HEIGHT, .value = {.num = 16}},                        \
    {.prop = LV_STYLE_TEXT_FONT, .value = {.ptr = &font_uni16_global}},     \
    {.prop = LV_STYLE_TEXT_COLOR, .value = {.color = kWhite}},              \
    {.prop = LV_STYLE_TEXT_ALIGN, .value = {.num = LV_TEXT_ALIGN_CENTER}}

#define RLCD_CALENDAR_DEF_WEEKDAY(IDX)                                      \
    const lv_style_const_prop_t kWeekProps_##IDX[] = {                      \
        RLCD_CALENDAR_WEEKDAY_PROPS(IDX), LV_STYLE_CONST_PROPS_END};        \
    LV_STYLE_CONST_INIT(kStWeek_##IDX, kWeekProps_##IDX);

RLCD_CALENDAR_DEF_WEEKDAY(0)
RLCD_CALENDAR_DEF_WEEKDAY(1)
RLCD_CALENDAR_DEF_WEEKDAY(2)
RLCD_CALENDAR_DEF_WEEKDAY(3)
RLCD_CALENDAR_DEF_WEEKDAY(4)
RLCD_CALENDAR_DEF_WEEKDAY(5)
RLCD_CALENDAR_DEF_WEEKDAY(6)

const lv_style_t* const kWeekStyles[7] = {
    &kStWeek_0, &kStWeek_1, &kStWeek_2, &kStWeek_3,
    &kStWeek_4, &kStWeek_5, &kStWeek_6,
};

// ---- 网格行容器 ×2 档 ×6 行：flex ROW，行 y/行高烘入样式（x 默认 0）；
//      格在行内自动排布。注意（LVGL 9 语义）：flex 生效需 LAYOUT+FLEX_FLOW
//      双属性；行间距 PAD_COLUMN 显式 0；theme 默认 card 样式显式盖回透明底/
//      零边框/零间距（与工单 10 原实现防御性覆盖同一原因）。
#define RLCD_CALENDAR_GRID_ROW_PROPS(TIER, ROW)                             \
    {.prop = LV_STYLE_Y, .value = {.num = kGridY + (ROW) * kCellH[TIER]}},  \
    {.prop = LV_STYLE_LAYOUT, .value = {.num = LV_LAYOUT_FLEX}},            \
    {.prop = LV_STYLE_FLEX_FLOW, .value = {.num = LV_FLEX_FLOW_ROW}},       \
    {.prop = LV_STYLE_WIDTH, .value = {.num = kRowW}},                      \
    {.prop = LV_STYLE_HEIGHT, .value = {.num = kCellH[TIER]}},              \
    {.prop = LV_STYLE_BG_OPA, .value = {.num = LV_OPA_TRANSP}},             \
    {.prop = LV_STYLE_BORDER_WIDTH, .value = {.num = 0}},                   \
    {.prop = LV_STYLE_PAD_TOP, .value = {.num = 0}},                        \
    {.prop = LV_STYLE_PAD_BOTTOM, .value = {.num = 0}},                     \
    {.prop = LV_STYLE_PAD_LEFT, .value = {.num = 0}},                       \
    {.prop = LV_STYLE_PAD_RIGHT, .value = {.num = 0}},                      \
    {.prop = LV_STYLE_PAD_ROW, .value = {.num = 0}},                        \
    {.prop = LV_STYLE_PAD_COLUMN, .value = {.num = 0}}

#define RLCD_CALENDAR_DEF_GRID_ROW(TIER, ROW)                               \
    const lv_style_const_prop_t kGridRowProps_##TIER##_##ROW[] = {          \
        RLCD_CALENDAR_GRID_ROW_PROPS(TIER, ROW), LV_STYLE_CONST_PROPS_END}; \
    LV_STYLE_CONST_INIT(kStGridRow_##TIER##_##ROW, kGridRowProps_##TIER##_##ROW);

RLCD_CALENDAR_DEF_GRID_ROW(0, 0)
RLCD_CALENDAR_DEF_GRID_ROW(0, 1)
RLCD_CALENDAR_DEF_GRID_ROW(0, 2)
RLCD_CALENDAR_DEF_GRID_ROW(0, 3)
RLCD_CALENDAR_DEF_GRID_ROW(0, 4)
RLCD_CALENDAR_DEF_GRID_ROW(0, 5)
RLCD_CALENDAR_DEF_GRID_ROW(1, 0)
RLCD_CALENDAR_DEF_GRID_ROW(1, 1)
RLCD_CALENDAR_DEF_GRID_ROW(1, 2)
RLCD_CALENDAR_DEF_GRID_ROW(1, 3)
RLCD_CALENDAR_DEF_GRID_ROW(1, 4)
RLCD_CALENDAR_DEF_GRID_ROW(1, 5)

// 平铺下标 = 档*6 + 行（row_style_ 缓存同序）
const lv_style_t* const kRowStyles[12] = {
    &kStGridRow_0_0, &kStGridRow_0_1, &kStGridRow_0_2,
    &kStGridRow_0_3, &kStGridRow_0_4, &kStGridRow_0_5,
    &kStGridRow_1_0, &kStGridRow_1_1, &kStGridRow_1_2,
    &kStGridRow_1_3, &kStGridRow_1_4, &kStGridRow_1_5,
};

// ---- 格子视觉态 ×2 档 ×4 态（工单 10 契约）：反白=白底黑字；高亮=2px 描边。
//      态编码 bit0=今天反白，bit1=日程描边；档1 单行公历日垂直居中（pad_top 5）。
#define RLCD_CALENDAR_CELL_PROPS(TIER, TEXT_COLOR, BG_OPA, BORDER_W, BORDER_C) \
    {.prop = LV_STYLE_TEXT_FONT, .value = {.ptr = &font_uni16_global}},     \
    {.prop = LV_STYLE_TEXT_COLOR, .value = {.color = TEXT_COLOR}},          \
    {.prop = LV_STYLE_TEXT_ALIGN, .value = {.num = LV_TEXT_ALIGN_CENTER}},  \
    {.prop = LV_STYLE_BG_OPA, .value = {.num = BG_OPA}},                    \
    {.prop = LV_STYLE_BG_COLOR, .value = {.color = kWhite}},                \
    {.prop = LV_STYLE_BORDER_WIDTH, .value = {.num = BORDER_W}},            \
    {.prop = LV_STYLE_BORDER_COLOR, .value = {.color = BORDER_C}},          \
    {.prop = LV_STYLE_RADIUS, .value = {.num = 4}},                         \
    {.prop = LV_STYLE_PAD_TOP, .value = {.num = (TIER) == 0 ? 3 : 6}},      \
    {.prop = LV_STYLE_PAD_BOTTOM, .value = {.num = 0}},                     \
    {.prop = LV_STYLE_PAD_LEFT, .value = {.num = 0}},                       \
    {.prop = LV_STYLE_PAD_RIGHT, .value = {.num = 0}},                      \
    {.prop = LV_STYLE_WIDTH, .value = {.num = kCellW}},                     \
    {.prop = LV_STYLE_HEIGHT, .value = {.num = kCellH[TIER]}}

#define RLCD_CALENDAR_DEF_CELL(TIER, NAME, STATE, TEXT_COLOR, BG_OPA, BORDER_W, BORDER_C) \
    const lv_style_const_prop_t kCellProps_##TIER##_##NAME[] = {            \
        RLCD_CALENDAR_CELL_PROPS(TIER, TEXT_COLOR, BG_OPA, BORDER_W, BORDER_C), \
        LV_STYLE_CONST_PROPS_END};                                          \
    LV_STYLE_CONST_INIT(kStCell_##TIER##_##NAME, kCellProps_##TIER##_##NAME);

RLCD_CALENDAR_DEF_CELL(0, Plain, 0, kWhite, LV_OPA_TRANSP, 0, kWhite)
RLCD_CALENDAR_DEF_CELL(0, Today, 1, kBlack, LV_OPA_COVER, 0, kBlack)
RLCD_CALENDAR_DEF_CELL(0, Event, 2, kWhite, LV_OPA_TRANSP, 2, kWhite)
RLCD_CALENDAR_DEF_CELL(0, TodayEvent, 3, kBlack, LV_OPA_COVER, 2, kBlack)
RLCD_CALENDAR_DEF_CELL(1, Plain, 0, kWhite, LV_OPA_TRANSP, 0, kWhite)
RLCD_CALENDAR_DEF_CELL(1, Today, 1, kBlack, LV_OPA_COVER, 0, kBlack)
RLCD_CALENDAR_DEF_CELL(1, Event, 2, kWhite, LV_OPA_TRANSP, 2, kWhite)
RLCD_CALENDAR_DEF_CELL(1, TodayEvent, 3, kBlack, LV_OPA_COVER, 2, kBlack)

// 平铺下标 = 档*4 + 态（cell_style_ 缓存同序）
const lv_style_t* const kCellStyles[8] = {
    &kStCell_0_Plain, &kStCell_0_Today, &kStCell_0_Event, &kStCell_0_TodayEvent,
    &kStCell_1_Plain, &kStCell_1_Today, &kStCell_1_Event, &kStCell_1_TodayEvent,
};

// ---- 分隔线（档1：网格与日程条；档0 隐藏）----
const lv_style_const_prop_t kSepProps[] = {
    {.prop = LV_STYLE_X, .value = {.num = 8}},
    {.prop = LV_STYLE_Y, .value = {.num = kSepY}},
    {.prop = LV_STYLE_WIDTH, .value = {.num = 384}},
    {.prop = LV_STYLE_HEIGHT, .value = {.num = 1}},
    {.prop = LV_STYLE_BG_OPA, .value = {.num = LV_OPA_COVER}},
    {.prop = LV_STYLE_BG_COLOR, .value = {.color = kWhite}},
    {.prop = LV_STYLE_BORDER_WIDTH, .value = {.num = 0}},
    {.prop = LV_STYLE_RADIUS, .value = {.num = 0}},
    {.prop = LV_STYLE_PAD_TOP, .value = {.num = 0}},
    {.prop = LV_STYLE_PAD_BOTTOM, .value = {.num = 0}},
    {.prop = LV_STYLE_PAD_LEFT, .value = {.num = 0}},
    {.prop = LV_STYLE_PAD_RIGHT, .value = {.num = 0}},
    LV_STYLE_CONST_PROPS_END,
};
LV_STYLE_CONST_INIT(kStSep, kSepProps);

// ---- 日程条 ×3 位置 × 2 态（普通/1小时内反白；spec 用户故事 27，档1 呈现）----
// bar_style_ 缓存 / kBarStyles[i][st] 下标：st 0=普通 1=反白。
#define RLCD_CALENDAR_BAR_PROPS(IDX, TEXT_COLOR, BG_OPA)                    \
    {.prop = LV_STYLE_X, .value = {.num = 8}},                              \
    {.prop = LV_STYLE_Y, .value = {.num = kBarY + (IDX) * kBarH}},          \
    {.prop = LV_STYLE_WIDTH, .value = {.num = 384}},                        \
    {.prop = LV_STYLE_HEIGHT, .value = {.num = kBarH}},                     \
    {.prop = LV_STYLE_TEXT_FONT, .value = {.ptr = &font_uni16_global}},     \
    {.prop = LV_STYLE_TEXT_COLOR, .value = {.color = TEXT_COLOR}},          \
    {.prop = LV_STYLE_BG_OPA, .value = {.num = BG_OPA}},                    \
    {.prop = LV_STYLE_BG_COLOR, .value = {.color = kWhite}},                \
    {.prop = LV_STYLE_RADIUS, .value = {.num = 3}},                         \
    {.prop = LV_STYLE_PAD_TOP, .value = {.num = 2}},                        \
    {.prop = LV_STYLE_PAD_BOTTOM, .value = {.num = 0}},                     \
    {.prop = LV_STYLE_PAD_LEFT, .value = {.num = 6}},                       \
    {.prop = LV_STYLE_PAD_RIGHT, .value = {.num = 0}}

#define RLCD_CALENDAR_DEF_BAR(IDX, NAME, TEXT_COLOR, BG_OPA)                \
    const lv_style_const_prop_t kBarProps_##IDX##_##NAME[] = {              \
        RLCD_CALENDAR_BAR_PROPS(IDX, TEXT_COLOR, BG_OPA),                   \
        LV_STYLE_CONST_PROPS_END};                                          \
    LV_STYLE_CONST_INIT(kStBar_##IDX##_##NAME, kBarProps_##IDX##_##NAME);

RLCD_CALENDAR_DEF_BAR(0, Plain, kWhite, LV_OPA_TRANSP)
RLCD_CALENDAR_DEF_BAR(0, Imm, kBlack, LV_OPA_COVER)
RLCD_CALENDAR_DEF_BAR(1, Plain, kWhite, LV_OPA_TRANSP)
RLCD_CALENDAR_DEF_BAR(1, Imm, kBlack, LV_OPA_COVER)
RLCD_CALENDAR_DEF_BAR(2, Plain, kWhite, LV_OPA_TRANSP)
RLCD_CALENDAR_DEF_BAR(2, Imm, kBlack, LV_OPA_COVER)

const lv_style_t* const kBarStyles[3][2] = {
    {&kStBar_0_Plain, &kStBar_0_Imm},
    {&kStBar_1_Plain, &kStBar_1_Imm},
    {&kStBar_2_Plain, &kStBar_2_Imm},
};

// 样式化 label 工厂：只挂共享 const 样式 + 长模式，**不产生任何本地样式**
//（x/y/w/h 全部烘进样式；clip=false 保持标题的默认 WRAP 长模式，与工单 10 一致）。
lv_obj_t* MakeStyledLabel(lv_obj_t* parent, const lv_style_t* style, bool clip) {
    lv_obj_t* label = lv_label_create(parent);
    lv_obj_add_style(label, style, 0);
    if (clip) {
        lv_label_set_long_mode(label, LV_LABEL_LONG_CLIP);
    }
    return label;
}

// 视觉态样式切换：replace_style 原位换指针（零分配、保持 styles 数组 1 项）。
// 防御分支：缓存与对象树失同步（理论上仅编码错误可达）时补挂目标样式，
// 保证渲染态永远正确（sim render 14.7 characterization 兜底验证）。
void ApplyVariantStyle(lv_obj_t* obj, const lv_style_t* const* table,
                       uint8_t* cached, uint8_t next) {
    if (*cached == next) {
        return;
    }
    if (!lv_obj_replace_style(obj, table[*cached], table[next], 0)) {
        lv_obj_add_style(obj, table[next], 0);
    }
    *cached = next;
}

}  // namespace

void CalendarPage::Build(lv_obj_t* parent) {
    // 页面根容器：全屏黑底（样式烘位置尺寸），初始 HIDDEN（可见性约定见 page.h）
    root_ = lv_obj_create(parent);
    lv_obj_add_style(root_, &kStRoot, 0);
    lv_obj_remove_flag(root_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(root_, LV_OBJ_FLAG_HIDDEN);

    // 工单 46：标题行（视图月 + 今天/imminent）迁入 PageChrome 反色状态栏中区
    //（UpdateCenterTitle 组装），顶部让位状态栏；周表头下移到 y24。

    // 周表头（周一起始）：位置烘入各自样式，零本地属性
    for (int c = 0; c < CalendarModel::kCols; ++c) {
        weekday_labels_[c] = MakeStyledLabel(root_, kWeekStyles[c], /*clip=*/true);
        lv_label_set_text(weekday_labels_[c], kWeekNames[c]);
    }

    // 网格 6 行（flex 容器）× 7 格：label 一次建齐（翻月/换档只改文本/样式指针，
    // 零控件创建销毁——SRAM 预算见工单 19/23/25）。初始档0（收起）。
    for (int r = 0; r < CalendarModel::kMaxRows; ++r) {
        lv_obj_t* row = lv_obj_create(root_);
        lv_obj_add_style(row, kRowStyles[r], 0);
        lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
        row_objs_[r] = row;
        row_style_[r] = static_cast<uint8_t>(r);  // 档0 平铺下标 = 0*6+r
        for (int c = 0; c < CalendarModel::kCols; ++c) {
            const int i = r * CalendarModel::kCols + c;
            cell_labels_[i] = MakeStyledLabel(row, kCellStyles[0], /*clip=*/true);
            lv_label_set_text(cell_labels_[i], "");
            cell_style_[i] = 0;
        }
    }

    // 分隔线 + 日程条 3 行（档1 呈现；初始隐藏 = 默认收起）
    sep_ = lv_obj_create(root_);
    lv_obj_add_style(sep_, &kStSep, 0);
    lv_obj_remove_flag(sep_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(sep_, LV_OBJ_FLAG_HIDDEN);
    for (size_t i = 0; i < CalendarModel::kUpcomingCount; ++i) {
        bar_labels_[i] = MakeStyledLabel(root_, kBarStyles[i][0], /*clip=*/true);
        lv_label_set_text(bar_labels_[i], "");
        lv_obj_add_flag(bar_labels_[i], LV_OBJ_FLAG_HIDDEN);
        bar_style_[i] = 0;
    }

    // 工单 46：反色状态栏（中区=视图月/imminent）+ 5×7 提示行（最后构建盖在内容上）
    chrome_.SetCenterMode(PageChrome::Center::kCustom);
    chrome_.Build(root_, kPageId, kSem);
}

void CalendarPage::OnEnter() {
    if (root_ == nullptr) {
        return;  // 框架保证 Build 先于 OnEnter；防御式判空
    }
    lv_obj_remove_flag(root_, LV_OBJ_FLAG_HIDDEN);
    // 重进页面：日程条复位收起（会话级视图态，不持久化）+ 回到今天所在月
    //（翻月残留视图不跨会话保留），全量刷新
    SetBarVisible(false);
    LoadEvents();
    events_dirty_ = false;
    RefreshNow();
    if (have_now_) {
        view_year_ = now_.year;
        view_month_ = now_.month;
    }
    RebuildGrid();
    RefreshUpcomingBar();
    bar_stamp_ = have_now_ ? CalendarModel::ToMinutes(now_) : -1;
}

void CalendarPage::OnLeave() {
    if (root_ != nullptr) {
        lv_obj_add_flag(root_, LV_OBJ_FLAG_HIDDEN);
    }
}

// 工单 23 常驻内存预算：销毁整棵对象树（工单 10 实测一次性 ~17KB，工单 25 瘦身
// 后 ~11KB）。事件缓存/视图月是逻辑状态：OnEnter 既有契约负责重进时回到今天
// 所在月并全量刷新，无"文本变化才写"缓存，重建无陈旧缓存风险。视觉态样式缓存
//（cell_style_/row_style_/bar_style_）与日程条开关是**视图态**：随树销毁一并
// 复位（sim render 14.7 断言重建像素一致）。
bool CalendarPage::Destroy() {
    if (root_ != nullptr) {
        lv_obj_delete(root_);
        root_ = nullptr;
    }
    for (lv_obj_t*& label : weekday_labels_) {
        label = nullptr;
    }
    for (lv_obj_t*& row : row_objs_) {
        row = nullptr;
    }
    for (lv_obj_t*& label : cell_labels_) {
        label = nullptr;
    }
    sep_ = nullptr;
    for (lv_obj_t*& label : bar_labels_) {
        label = nullptr;
    }
    chrome_.Destroy();
    for (uint8_t& s : cell_style_) {
        s = 0;
    }
    for (int r = 0; r < CalendarModel::kMaxRows; ++r) {
        row_style_[r] = static_cast<uint8_t>(r);  // 档0 平铺下标复位
    }
    for (uint8_t& s : bar_style_) {
        s = 0;
    }
    bar_visible_ = false;
    return true;
}

bool CalendarPage::OnKey(const KeyEvent& key) {
    if (key.action == KeyAction::kShortPress) {
        if (key.key == Key::kBoot) {
            ShiftMonth(+1);  // 下月
            return true;
        }
        if (key.key == Key::kUser) {
            ShiftMonth(-1);  // 上月
            return true;
        }
        return false;
    }
    if (key.action == KeyAction::kLongPress && key.key == Key::kUser) {
        OpenDayView();  // 跳转选中日期的日视图（工单 41 R1）
        return true;
    }
    if (key.action == KeyAction::kDoubleClick && key.key == Key::kUser) {
        // KEY 双击 = 日程条开关（工单 41 R2 需求 3；原"回今天"键移除，决策见头注释）
        SetBarVisible(!bar_visible_);
        return true;
    }
    // BOOT 长按（=回主菜单，工单 30）/ BOOT 双击（=AI 对话）不消费 → 路由全局兜底（工单 04）
    return false;
}

void CalendarPage::OnRedraw() {
    if (root_ == nullptr || !Visible()) {
        return;
    }
    chrome_.Refresh();  // 工单 46：状态栏三区刷新（时间/中区月/imminent/WiFi+电量）
    RefreshNow();
    if (!have_now_) {
        return;
    }
    // 分钟 tick：事件缓存重读 + 日程条/标题 imminent 提示刷新（真机 NVS 读每分钟
    // 至多一次，UI 线程；工单 25：设备侧 NvsCalendarStore 已缓存解析结果，本调用
    // 不再触发 JSON 解析）。锚点 = 绝对分钟戳（tm_min 同值跨小时跳变会漏刷新，
    // 工单 10 渲染测试 10.4 抓出）
    const int64_t stamp = CalendarModel::ToMinutes(now_);
    if (events_dirty_ || stamp != bar_stamp_) {
        LoadEvents();
        events_dirty_ = false;
        RefreshUpcomingBar();
        bar_stamp_ = stamp;
    }
    // 跨日：今天标记移动 → 重建网格（整月 ~1ms，每天至多一两次，可忽略）
    if (CalendarModel::ToDays(now_) != grid_day_stamp_) {
        RebuildGrid();
    }
}

void CalendarPage::InvalidateEvents() {
    events_dirty_ = true;
    if (root_ == nullptr || !Visible()) {
        return;  // 不可见：脏标志已置位，OnEnter/OnRedraw 时生效
    }
    LoadEvents();
    events_dirty_ = false;
    RefreshNow();
    RebuildGrid();       // has_event 高亮可能变化
    RefreshUpcomingBar();
    if (have_now_) {
        bar_stamp_ = CalendarModel::ToMinutes(now_);
    }
}

bool CalendarPage::RefreshNow() {
    if (ctx_.clock == nullptr) {
        have_now_ = false;
        return false;
    }
    struct tm t;
    if (!ctx_.clock->GetLocalTime(&t)) {
        have_now_ = false;
        return false;
    }
    now_ = CalendarNow::FromTm(t);
    have_now_ = true;
    return true;
}

void CalendarPage::LoadEvents() {
    events_.clear();
    if (ctx_.calendar != nullptr) {
        events_ = ctx_.calendar->List();  // 已按 List() 契约升序
    }
}

// 日程条开关换档（工单 41 R2）：行/格 const 样式换档 + 格文本行模式重写 +
// 分隔线/日程条显隐。零控件创建销毁（样式指针原位换）。
void CalendarPage::SetBarVisible(bool visible) {
    if (bar_visible_ == visible) {
        return;
    }
    bar_visible_ = visible;
    const uint8_t tier = visible ? 1 : 0;
    // 行容器换档（6 行样式指针原位换）
    for (int r = 0; r < CalendarModel::kMaxRows; ++r) {
        if (row_objs_[r] != nullptr) {
            ApplyVariantStyle(row_objs_[r], kRowStyles, &row_style_[r],
                              static_cast<uint8_t>(tier * 6 + r));
        }
    }
    // 分隔线/日程条显隐
    if (sep_ != nullptr) {
        if (visible) {
            lv_obj_remove_flag(sep_, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(sep_, LV_OBJ_FLAG_HIDDEN);
        }
    }
    for (size_t i = 0; i < CalendarModel::kUpcomingCount; ++i) {
        if (bar_labels_[i] == nullptr) {
            continue;
        }
        if (visible) {
            lv_obj_remove_flag(bar_labels_[i], LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(bar_labels_[i], LV_OBJ_FLAG_HIDDEN);
        }
    }
    RebuildGrid();       // 格文本行模式（两行农历/单行公历）+ 格样式换档
    RefreshUpcomingBar();  // 日程条文本/标题 imminent 提示随档位切换
}

void CalendarPage::RebuildGrid() {
    // 农历/节气标签随整月构建一次算出并缓存在 cells_（09 Comments：按月缓存，
    // 避免每格重复求根；重建仅发生在翻月/跨日/日程变更/换档）
    const CalendarNow today = have_now_ ? now_ : CalendarNow{};  // year=0 → 无今天标记
    CalendarModel::BuildMonth(view_year_, view_month_, today, events_, cells_);
    rows_ = CalendarModel::RowCount(view_year_, view_month_);
    grid_day_stamp_ = have_now_ ? CalendarModel::ToDays(now_) : -1;

    const uint8_t tier = bar_visible_ ? 1 : 0;
    // 工单 46：视图月标题迁入状态栏中区（UpdateCenterTitle 统一组装月/imminent）
    UpdateCenterTitle();

    char text[48];
    for (int row = 0; row < CalendarModel::kMaxRows; ++row) {
        // 4/5 行月整行隐藏（工单 10 语义：多余行不显示；行内格文本不再更新）
        const bool row_visible = row < rows_;
        if (row_objs_[row] != nullptr) {
            if (row_visible) {
                lv_obj_remove_flag(row_objs_[row], LV_OBJ_FLAG_HIDDEN);
            } else {
                lv_obj_add_flag(row_objs_[row], LV_OBJ_FLAG_HIDDEN);
            }
        }
        if (!row_visible) {
            continue;
        }
        for (int col = 0; col < CalendarModel::kCols; ++col) {
            const int i = row * CalendarModel::kCols + col;
            lv_obj_t* label = cell_labels_[i];
            if (label == nullptr) {
                continue;
            }
            const CalendarDayCell& cell = cells_[i];
            if (!cell.in_month) {
                text[0] = '\0';
            } else if (tier == 0) {
                // 档0：公历日 + 农历/节气标签两行（41px 格高完整渲染，R2 需求 1）
                std::snprintf(text, sizeof(text), "%d\n%s", cell.day, cell.label);
            } else {
                // 档1：日程条展开让位——格内仅公历日（单行 31px，农历 intentional
                // 让位非裁切；收起即恢复，决策记录见工单 41 R2 Comments）
                std::snprintf(text, sizeof(text), "%d", cell.day);
            }
            lv_label_set_text(label, text);

            // 视觉态（1-bit：反白=白底黑字；高亮=描边）：
            // 今天 → 反白；有日程 → 白描边；今天+有日程 → 反白+黑描边。
            // 工单 25：组合样式经 replace_style 切换（缓存去重，零分配）；
            // 工单 41 R2：平铺下标 = 档*4 + 态。
            const bool invert = cell.in_month && cell.is_today;
            const bool border = cell.in_month && cell.has_event;
            const uint8_t st =
                static_cast<uint8_t>((tier * 4 + (invert ? 1 : 0)) | (border ? 2 : 0));
            ApplyVariantStyle(label, kCellStyles, &cell_style_[i], st);
        }
    }
}

void CalendarPage::RefreshUpcomingBar() {
    const std::vector<size_t> idx =
        CalendarModel::UpcomingIndices(events_, now_, CalendarModel::kUpcomingCount);
    char buf[96];
    // 工单 46：状态栏中区随档位/imminent 变化（今天 MM-DD 由状态栏左区日期覆盖）
    UpdateCenterTitle();
    if (!bar_visible_) {
        return;  // 档0（收起）：无日程条；imminent 信息已在 UpdateCenterTitle 中区呈现
    }
    // 档1：日程条 3 行（1 小时内开始 → 反白，spec 用户故事 27）
    for (size_t i = 0; i < CalendarModel::kUpcomingCount; ++i) {
        lv_obj_t* label = bar_labels_[i];
        if (label == nullptr) {
            continue;
        }
        uint8_t st = 0;  // 0=普通（含空行）；1=1 小时内开始 → 反白
        if (i >= idx.size()) {
            lv_label_set_text(label, idx.empty() && i == 0 ? "暂无日程" : "");
        } else {
            const CalendarEvent& e = events_[idx[i]];
            if (CalendarModel::FormatEventLine(e, now_, buf, sizeof(buf))) {
                lv_label_set_text(label, buf);
            } else {
                lv_label_set_text(label, e.content.c_str());  // 防御：超长只显示内容
            }
            if (CalendarModel::IsImminent(e, now_)) {
                st = 1;
            }
        }
        ApplyVariantStyle(label, kBarStyles[i], &bar_style_[i], st);
    }
}

// 工单 46：状态栏中区标题。默认显示视图月（"2026年12月"）；档0 收起态且"接下来
// 3 条"中存在 1 小时内开始的日程时，换成反白紧凑行文案（"今15:00开会"，
// FormatScheduleLine，R2 需求 3：收起态不丢 imminent 信息）。档1 展开态日程条
// 已呈现 3 条，中区恒显视图月。
void CalendarPage::UpdateCenterTitle() {
    char buf[96];
    if (view_year_ > 0 && view_month_ > 0) {
        std::snprintf(buf, sizeof(buf), "%d年%d月", view_year_, view_month_);
    } else {
        std::snprintf(buf, sizeof(buf), "月历");
    }
    if (!bar_visible_ && have_now_) {
        const std::vector<size_t> idx =
            CalendarModel::UpcomingIndices(events_, now_, CalendarModel::kUpcomingCount);
        for (size_t i : idx) {
            const CalendarEvent& e = events_[i];
            if (!CalendarModel::IsImminent(e, now_)) {
                continue;
            }
            CalendarModel::FormatScheduleLine(e, now_, buf, sizeof(buf));  // 覆盖为紧凑行
            break;  // 只提示最近一条 imminent
        }
    }
    chrome_.SetCenterText(buf);
    chrome_.Refresh();  // 立即呈现中区变化（翻月/换档等 OnKey 路径不经过 OnRedraw）
}

void CalendarPage::ShiftMonth(int delta) {
    int y = view_year_;
    int m = view_month_;
    if (y <= 0 || m <= 0) {
        // 无时钟基准时先取当前时间作锚点
        RefreshNow();
        if (!have_now_) {
            return;
        }
        y = now_.year;
        m = now_.month;
    }
    m += delta;
    while (m < 1) {
        m += 12;
        --y;
    }
    while (m > 12) {
        m -= 12;
        ++y;
    }
    view_year_ = y;
    view_month_ = m;
    RebuildGrid();  // 底部条不随翻月变化（"接下来 3 条"始终以当前时刻计算）
}

// 工单 41：KEY 长按 = 跳转选中日期的日视图（dayview 页）。
// 选中日期规则（无格级光标，决策记录见工单 41 Comments）：
// - 视图月 == 今天所在月 → 今天；
// - 否则 → 视图月 1 日（进日视图后可 BOOT/KEY 短按逐日步进）。
// 注入 + 导航都在 UI 线程（OnKey 上下文）；NavigateTo 为投递语义，
// SetTargetDate 先于日视图 OnEnter 执行（队列顺序保证）。
void CalendarPage::OpenDayView() {
    if (registry_ == nullptr || ctx_.nav == nullptr) {
        return;
    }
    Page* page = registry_->Find(DayViewPage::kPageId);
    if (page == nullptr) {
        return;  // dayview 未注册（防御；两端宿主壳都注册）
    }
    int y = view_year_;
    int m = view_month_;
    if (y <= 0 || m <= 0) {
        RefreshNow();
        if (!have_now_) {
            return;  // 无时钟基准且无视图月：无从选择日期（防御）
        }
        y = now_.year;
        m = now_.month;
    }
    int d = 1;
    if (have_now_ && y == now_.year && m == now_.month) {
        d = now_.day;  // 本月视图：选中日期 = 今天
    }
    auto* dayview = static_cast<DayViewPage*>(page);
    dayview->SetTargetDate(y, m, d);
    ctx_.nav->NavigateTo(DayViewPage::kPageId);
}

bool CalendarPage::Visible() const {
    return root_ != nullptr && !lv_obj_has_flag(root_, LV_OBJ_FLAG_HIDDEN);
}

}  // namespace rlcd_ui
