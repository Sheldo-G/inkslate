// 日视图页实现（工单 41）。布局/键位/刷新策略契约见 dayview_page.h 头注释。
// 字体复用固件已链接的 font_uni16_global + font_hint_5x7（提示行，工单 35 先例），
// 体积零增长。内存纪律沿工单 25：静态视觉属性全部烘入编译期 const 样式
// （.rodata，零堆零 .bss），控件一次建齐零创建销毁；仅块池 20 个 label 携带
// 位置/尺寸本地属性（布局随日程动，无法烘死；上限 20 × ~64B，预算见工单 41）。
#include "ui/apps/dayview_page.h"

#include <cstdio>

#include "lunar/lunar_calendar.h"

LV_FONT_DECLARE(font_uni16_global);  // 工单 47 B2
LV_FONT_DECLARE(font_hint_5x7);

namespace rlcd_ui {
namespace {

// 布局常量（400×300；契约图见 dayview_page.h）
// 工单 46：标题行（日期+农历）迁入 PageChrome 反色状态栏中区，标题分隔线移除；
// 时间轴视口几何保持不变（底 284，提示行由 chrome 承载于 y289），滚动模型零改动。
constexpr int kAllDayY0 = 22;
constexpr int kAllDayRowH = 19;
// 视口三档几何（全天区 0/1/2 行）与全天区分隔线两档 y（底恒为 284）
constexpr int kViewportY[3] = {22, 42, 61};
constexpr int kViewportH[3] = {262, 242, 223};
constexpr int kSepBandY[2] = {41, 60};

// 语义标签（工单 46/54 单一事实源；5×7 ASCII 字体 menu 页同款风格，键位契约
// 见头注释；"K x2 scroll" 归一为 "2x K scroll" 段式）
constexpr KeySemantics kSem{
    /*lead=*/"B next day  K prev day", /*boot_long=*/nullptr, /*user_long=*/"back",
    /*boot_double=*/nullptr, /*user_double=*/"scroll", /*tail=*/nullptr};

// ===== 编译期 const 样式（工单 25 模式；lv_color_t 聚合序 = {blue,green,red}，
// 纯白/纯黑与序无关）=====
constexpr lv_color_t kWhite = {255, 255, 255};
constexpr lv_color_t kBlack = {0, 0, 0};

// ---- 页面根容器：全屏黑底 ----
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

// ---- 分隔线（全天区下 y41/y60 两档互换，0 行时隐藏）----
// 工单 46：标题行 + 标题下分隔线迁入/让位 PageChrome 反色状态栏，故移除。
#define RLCD_DAYVIEW_SEP_PROPS(Y)                                             \
    {.prop = LV_STYLE_X, .value = {.num = 8}},                                \
    {.prop = LV_STYLE_Y, .value = {.num = (Y)}},                              \
    {.prop = LV_STYLE_WIDTH, .value = {.num = 384}},                          \
    {.prop = LV_STYLE_HEIGHT, .value = {.num = 1}},                           \
    {.prop = LV_STYLE_BG_OPA, .value = {.num = LV_OPA_COVER}},                \
    {.prop = LV_STYLE_BG_COLOR, .value = {.color = kWhite}},                  \
    {.prop = LV_STYLE_BORDER_WIDTH, .value = {.num = 0}},                     \
    {.prop = LV_STYLE_RADIUS, .value = {.num = 0}},                           \
    {.prop = LV_STYLE_PAD_TOP, .value = {.num = 0}},                          \
    {.prop = LV_STYLE_PAD_BOTTOM, .value = {.num = 0}},                       \
    {.prop = LV_STYLE_PAD_LEFT, .value = {.num = 0}},                         \
    {.prop = LV_STYLE_PAD_RIGHT, .value = {.num = 0}}

#define RLCD_DAYVIEW_DEF_SEPBAND(IDX)                                         \
    const lv_style_const_prop_t kSepBandProps_##IDX[] = {                     \
        RLCD_DAYVIEW_SEP_PROPS(kSepBandY[IDX]), LV_STYLE_CONST_PROPS_END};    \
    LV_STYLE_CONST_INIT(kStSepBand_##IDX, kSepBandProps_##IDX);

RLCD_DAYVIEW_DEF_SEPBAND(0)
RLCD_DAYVIEW_DEF_SEPBAND(1)

const lv_style_t* const kSepBandStyles[2] = {&kStSepBand_0, &kStSepBand_1};

// ---- 全天区两行（y 烘入；文本"全天 xxx"/溢出汇总）----
#define RLCD_DAYVIEW_DEF_ALLDAY(IDX)                                          \
    const lv_style_const_prop_t kAllDayProps_##IDX[] = {                      \
        {.prop = LV_STYLE_X, .value = {.num = 8}},                            \
        {.prop = LV_STYLE_Y, .value = {.num = kAllDayY0 + (IDX)*kAllDayRowH}},\
        {.prop = LV_STYLE_WIDTH, .value = {.num = 384}},                      \
        {.prop = LV_STYLE_HEIGHT, .value = {.num = kAllDayRowH}},             \
        {.prop = LV_STYLE_TEXT_FONT, .value = {.ptr = &font_uni16_global}},   \
    {.prop = LV_STYLE_PAD_TOP, .value = {.num = 2}},     \
        {.prop = LV_STYLE_TEXT_COLOR, .value = {.color = kWhite}},            \
        {.prop = LV_STYLE_BG_OPA, .value = {.num = LV_OPA_TRANSP}},           \
        {.prop = LV_STYLE_BORDER_WIDTH, .value = {.num = 0}},                 \
        {.prop = LV_STYLE_PAD_TOP, .value = {.num = 1}},                      \
        {.prop = LV_STYLE_PAD_BOTTOM, .value = {.num = 0}},                   \
        {.prop = LV_STYLE_PAD_LEFT, .value = {.num = 2}},                     \
        {.prop = LV_STYLE_PAD_RIGHT, .value = {.num = 0}},                    \
        LV_STYLE_CONST_PROPS_END};                                            \
    LV_STYLE_CONST_INIT(kStAllDay_##IDX, kAllDayProps_##IDX);

RLCD_DAYVIEW_DEF_ALLDAY(0)
RLCD_DAYVIEW_DEF_ALLDAY(1)

const lv_style_t* const kAllDayStyles[2] = {&kStAllDay_0, &kStAllDay_1};

// ---- 时间轴视口三档几何（全天区行数决定；透明底零边框，子对象默认裁剪）----
#define RLCD_DAYVIEW_DEF_VIEWPORT(IDX)                                        \
    const lv_style_const_prop_t kViewportProps_##IDX[] = {                    \
        {.prop = LV_STYLE_X, .value = {.num = 0}},                            \
        {.prop = LV_STYLE_Y, .value = {.num = kViewportY[IDX]}},              \
        {.prop = LV_STYLE_WIDTH, .value = {.num = 400}},                      \
        {.prop = LV_STYLE_HEIGHT, .value = {.num = kViewportH[IDX]}},         \
        {.prop = LV_STYLE_BG_OPA, .value = {.num = LV_OPA_TRANSP}},           \
        {.prop = LV_STYLE_BORDER_WIDTH, .value = {.num = 0}},                 \
        {.prop = LV_STYLE_RADIUS, .value = {.num = 0}},                       \
        {.prop = LV_STYLE_PAD_TOP, .value = {.num = 0}},                      \
        {.prop = LV_STYLE_PAD_BOTTOM, .value = {.num = 0}},                   \
        {.prop = LV_STYLE_PAD_LEFT, .value = {.num = 0}},                     \
        {.prop = LV_STYLE_PAD_RIGHT, .value = {.num = 0}},                    \
        LV_STYLE_CONST_PROPS_END};                                            \
    LV_STYLE_CONST_INIT(kStViewport_##IDX, kViewportProps_##IDX);

RLCD_DAYVIEW_DEF_VIEWPORT(0)
RLCD_DAYVIEW_DEF_VIEWPORT(1)
RLCD_DAYVIEW_DEF_VIEWPORT(2)

const lv_style_t* const kViewportStyles[3] = {
    &kStViewport_0, &kStViewport_1, &kStViewport_2};

// ---- 内容层：400×960（24h × 40px），唯一滚动位移对象（y 本地属性）----
const lv_style_const_prop_t kContentProps[] = {
    {.prop = LV_STYLE_WIDTH, .value = {.num = 400}},
    {.prop = LV_STYLE_HEIGHT, .value = {.num = DayViewModel::kContentH}},
    {.prop = LV_STYLE_BG_OPA, .value = {.num = LV_OPA_TRANSP}},
    {.prop = LV_STYLE_BORDER_WIDTH, .value = {.num = 0}},
    {.prop = LV_STYLE_RADIUS, .value = {.num = 0}},
    {.prop = LV_STYLE_PAD_TOP, .value = {.num = 0}},
    {.prop = LV_STYLE_PAD_BOTTOM, .value = {.num = 0}},
    {.prop = LV_STYLE_PAD_LEFT, .value = {.num = 0}},
    {.prop = LV_STYLE_PAD_RIGHT, .value = {.num = 0}},
    LV_STYLE_CONST_PROPS_END,
};
LV_STYLE_CONST_INIT(kStContent, kContentProps);

// ---- 小时行 ×24：文本 "HH:00" + 顶边 1px 白线（即时刻线），y 烘入样式 ----
#define RLCD_DAYVIEW_DEF_HOUR(H)                                              \
    const lv_style_const_prop_t kHourProps_##H[] = {                          \
        {.prop = LV_STYLE_X, .value = {.num = 0}},                            \
        {.prop = LV_STYLE_Y, .value = {.num = (H) * DayViewModel::kHourH}},   \
        {.prop = LV_STYLE_WIDTH, .value = {.num = 400}},                      \
        {.prop = LV_STYLE_HEIGHT, .value = {.num = DayViewModel::kHourH}},    \
        {.prop = LV_STYLE_TEXT_FONT, .value = {.ptr = &font_uni16_global}},   \
    {.prop = LV_STYLE_PAD_TOP, .value = {.num = 2}},     \
        {.prop = LV_STYLE_TEXT_COLOR, .value = {.color = kWhite}},            \
        {.prop = LV_STYLE_BG_OPA, .value = {.num = LV_OPA_TRANSP}},           \
        {.prop = LV_STYLE_BORDER_WIDTH, .value = {.num = 1}},                 \
        {.prop = LV_STYLE_BORDER_SIDE, .value = {.num = LV_BORDER_SIDE_TOP}}, \
        {.prop = LV_STYLE_BORDER_COLOR, .value = {.color = kWhite}},          \
        {.prop = LV_STYLE_RADIUS, .value = {.num = 0}},                       \
        {.prop = LV_STYLE_PAD_TOP, .value = {.num = 2}},                      \
        {.prop = LV_STYLE_PAD_BOTTOM, .value = {.num = 0}},                   \
        {.prop = LV_STYLE_PAD_LEFT, .value = {.num = 2}},                     \
        {.prop = LV_STYLE_PAD_RIGHT, .value = {.num = 0}},                    \
        LV_STYLE_CONST_PROPS_END};                                            \
    LV_STYLE_CONST_INIT(kStHour_##H, kHourProps_##H);

RLCD_DAYVIEW_DEF_HOUR(0)
RLCD_DAYVIEW_DEF_HOUR(1)
RLCD_DAYVIEW_DEF_HOUR(2)
RLCD_DAYVIEW_DEF_HOUR(3)
RLCD_DAYVIEW_DEF_HOUR(4)
RLCD_DAYVIEW_DEF_HOUR(5)
RLCD_DAYVIEW_DEF_HOUR(6)
RLCD_DAYVIEW_DEF_HOUR(7)
RLCD_DAYVIEW_DEF_HOUR(8)
RLCD_DAYVIEW_DEF_HOUR(9)
RLCD_DAYVIEW_DEF_HOUR(10)
RLCD_DAYVIEW_DEF_HOUR(11)
RLCD_DAYVIEW_DEF_HOUR(12)
RLCD_DAYVIEW_DEF_HOUR(13)
RLCD_DAYVIEW_DEF_HOUR(14)
RLCD_DAYVIEW_DEF_HOUR(15)
RLCD_DAYVIEW_DEF_HOUR(16)
RLCD_DAYVIEW_DEF_HOUR(17)
RLCD_DAYVIEW_DEF_HOUR(18)
RLCD_DAYVIEW_DEF_HOUR(19)
RLCD_DAYVIEW_DEF_HOUR(20)
RLCD_DAYVIEW_DEF_HOUR(21)
RLCD_DAYVIEW_DEF_HOUR(22)
RLCD_DAYVIEW_DEF_HOUR(23)

const lv_style_t* const kHourStyles[24] = {
    &kStHour_0,  &kStHour_1,  &kStHour_2,  &kStHour_3,  &kStHour_4,
    &kStHour_5,  &kStHour_6,  &kStHour_7,  &kStHour_8,  &kStHour_9,
    &kStHour_10, &kStHour_11, &kStHour_12, &kStHour_13, &kStHour_14,
    &kStHour_15, &kStHour_16, &kStHour_17, &kStHour_18, &kStHour_19,
    &kStHour_20, &kStHour_21, &kStHour_22, &kStHour_23};

// ---- 日程块视觉态 ×2：普通（黑底白框白字）/ 1 小时内开始反白（白底黑字，
// spec 用户故事 27 语义，判定复用 CalendarModel::IsImminent）----
#define RLCD_DAYVIEW_BLOCK_PROPS(TEXT_COLOR, BG_COLOR, BORDER_W)              \
    {.prop = LV_STYLE_TEXT_FONT, .value = {.ptr = &font_uni16_global}},       \
    {.prop = LV_STYLE_TEXT_COLOR, .value = {.color = TEXT_COLOR}},            \
    {.prop = LV_STYLE_BG_OPA, .value = {.num = LV_OPA_COVER}},                \
    {.prop = LV_STYLE_BG_COLOR, .value = {.color = BG_COLOR}},                \
    {.prop = LV_STYLE_BORDER_WIDTH, .value = {.num = BORDER_W}},              \
    {.prop = LV_STYLE_BORDER_COLOR, .value = {.color = kWhite}},              \
    {.prop = LV_STYLE_RADIUS, .value = {.num = 2}},                           \
    {.prop = LV_STYLE_PAD_TOP, .value = {.num = 3}},                          \
    {.prop = LV_STYLE_PAD_BOTTOM, .value = {.num = 0}},                       \
    {.prop = LV_STYLE_PAD_LEFT, .value = {.num = 4}},                         \
    {.prop = LV_STYLE_PAD_RIGHT, .value = {.num = 2}}

const lv_style_const_prop_t kBlockPlainProps[] = {
    RLCD_DAYVIEW_BLOCK_PROPS(kWhite, kBlack, 1), LV_STYLE_CONST_PROPS_END};
LV_STYLE_CONST_INIT(kStBlockPlain, kBlockPlainProps);

const lv_style_const_prop_t kBlockImmProps[] = {
    RLCD_DAYVIEW_BLOCK_PROPS(kBlack, kWhite, 0), LV_STYLE_CONST_PROPS_END};
LV_STYLE_CONST_INIT(kStBlockImm, kBlockImmProps);

const lv_style_t* const kBlockStyles[2] = {&kStBlockPlain, &kStBlockImm};

// ---- 当前时间线：时刻牌（白底黑字 HH:MM，x0..45）+ 横线（2px，x46..399）----
// 两者 y 随分钟本地重定位（分钟级局部脏区，唯一每分钟动的控件）
const lv_style_const_prop_t kNowChipProps[] = {
    {.prop = LV_STYLE_X, .value = {.num = 0}},
    {.prop = LV_STYLE_WIDTH, .value = {.num = DayViewModel::kGutterW}},
    {.prop = LV_STYLE_HEIGHT, .value = {.num = 18}},
    {.prop = LV_STYLE_TEXT_FONT, .value = {.ptr = &font_uni16_global}},
    {.prop = LV_STYLE_TEXT_COLOR, .value = {.color = kBlack}},
    {.prop = LV_STYLE_TEXT_ALIGN, .value = {.num = LV_TEXT_ALIGN_CENTER}},
    {.prop = LV_STYLE_BG_OPA, .value = {.num = LV_OPA_COVER}},
    {.prop = LV_STYLE_BG_COLOR, .value = {.color = kWhite}},
    {.prop = LV_STYLE_BORDER_WIDTH, .value = {.num = 0}},
    {.prop = LV_STYLE_RADIUS, .value = {.num = 2}},
    {.prop = LV_STYLE_PAD_TOP, .value = {.num = 2}},
    {.prop = LV_STYLE_PAD_BOTTOM, .value = {.num = 0}},
    {.prop = LV_STYLE_PAD_LEFT, .value = {.num = 0}},
    {.prop = LV_STYLE_PAD_RIGHT, .value = {.num = 0}},
    LV_STYLE_CONST_PROPS_END,
};
LV_STYLE_CONST_INIT(kStNowChip, kNowChipProps);

const lv_style_const_prop_t kNowLineProps[] = {
    {.prop = LV_STYLE_X, .value = {.num = DayViewModel::kGutterW}},
    {.prop = LV_STYLE_WIDTH, .value = {.num = 400 - DayViewModel::kGutterW}},
    {.prop = LV_STYLE_HEIGHT, .value = {.num = 2}},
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
LV_STYLE_CONST_INIT(kStNowLine, kNowLineProps);

// 样式化 label 工厂（月历页同款）：只挂共享 const 样式 + 长模式，不产生本地样式
lv_obj_t* MakeStyledLabel(lv_obj_t* parent, const lv_style_t* style, bool clip) {
    lv_obj_t* label = lv_label_create(parent);
    lv_obj_add_style(label, style, 0);
    if (clip) {
        lv_label_set_long_mode(label, LV_LABEL_LONG_CLIP);
    }
    return label;
}

// 视觉态样式切换（月历页同款）：replace_style 原位换指针（零分配）；
// 缓存失同步时防御性补挂，保证渲染态永远正确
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

void DayViewPage::Build(lv_obj_t* parent) {
    // 页面根容器：全屏黑底，初始 HIDDEN（可见性约定见 page.h）
    root_ = lv_obj_create(parent);
    lv_obj_add_style(root_, &kStRoot, 0);
    lv_obj_remove_flag(root_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(root_, LV_OBJ_FLAG_HIDDEN);

    // 工单 46：标题行（日期+农历）迁入 PageChrome 反色状态栏中区（UpdateTitle 组装），
    // 标题下分隔线移除（状态栏底边即视觉分隔）。

    // 全天区两行（初始隐藏，ReloadDay 按布局显隐）+ 区下分隔线（两档 y 互换）
    for (int i = 0; i < DayViewModel::kAllDayMaxRows; ++i) {
        allday_labels_[i] = MakeStyledLabel(root_, kAllDayStyles[i], /*clip=*/true);
        lv_label_set_text(allday_labels_[i], "");
        lv_obj_add_flag(allday_labels_[i], LV_OBJ_FLAG_HIDDEN);
    }
    sep_band_ = lv_obj_create(root_);
    lv_obj_add_style(sep_band_, kSepBandStyles[0], 0);
    lv_obj_remove_flag(sep_band_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(sep_band_, LV_OBJ_FLAG_HIDDEN);
    sepband_style_ = 0;

    // 时间轴视口（三档几何 const 样式互换；子对象默认裁剪 = 滚动窗）
    viewport_ = lv_obj_create(root_);
    lv_obj_add_style(viewport_, kViewportStyles[0], 0);
    lv_obj_remove_flag(viewport_, LV_OBJ_FLAG_SCROLLABLE);
    viewport_style_ = 0;
    band_rows_ = 0;

    // 内容层（960px，滚动唯一位移对象）
    content_ = lv_obj_create(viewport_);
    lv_obj_add_style(content_, &kStContent, 0);
    lv_obj_remove_flag(content_, LV_OBJ_FLAG_SCROLLABLE);

    // 24 小时行（文本 + 顶边时刻线；位置烘入样式，跨日零改动）
    char hour_text[8];
    for (int h = 0; h < 24; ++h) {
        hour_labels_[h] = MakeStyledLabel(content_, kHourStyles[h], /*clip=*/true);
        std::snprintf(hour_text, sizeof(hour_text), "%02d:00", h);
        lv_label_set_text(hour_labels_[h], hour_text);
    }

    // 日程块池（上限 = 存储契约 20 条；位置/尺寸随布局本地设置，初始隐藏）
    for (size_t i = 0; i < CalendarModel::kMaxEvents; ++i) {
        block_labels_[i] = MakeStyledLabel(content_, kBlockStyles[0], /*clip=*/true);
        lv_label_set_text(block_labels_[i], "");
        lv_obj_add_flag(block_labels_[i], LV_OBJ_FLAG_HIDDEN);
        block_style_[i] = 0;
    }

    // 当前时间线（时刻牌 + 横线；z 序在块之上，分钟级重定位）
    now_chip_ = MakeStyledLabel(content_, &kStNowChip, /*clip=*/true);
    lv_label_set_text(now_chip_, "");
    lv_obj_add_flag(now_chip_, LV_OBJ_FLAG_HIDDEN);
    now_line_ = lv_obj_create(content_);
    lv_obj_add_style(now_line_, &kStNowLine, 0);
    lv_obj_remove_flag(now_line_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(now_line_, LV_OBJ_FLAG_HIDDEN);

    // 分钟级时间线移动定时器（工单 34 PageTickTimer：建后即暂停，OnEnter 恢复）
    tick_timer_.Create(&DayViewPage::TickTimerCb, kTickPeriodMs, this);

    // 工单 46：反色状态栏（中区=视图日期+农历）+ 5×7 提示行（最后构建盖在内容上）
    chrome_.SetCenterMode(PageChrome::Center::kCustom);
    chrome_.Build(root_, kPageId, kSem);
}

void DayViewPage::OnEnter() {
    if (root_ == nullptr) {
        return;  // 框架保证 Build 先于 OnEnter；防御式判空
    }
    lv_obj_remove_flag(root_, LV_OBJ_FLAG_HIDDEN);
    tick_timer_.OnEnter();
    RefreshNow();
    // 视图日解析：月历跳转目标 > 今天 > 沿用上次（无钟防御）> 兜底 2000-01-01
    if (has_target_) {
        view_year_ = target_year_;
        view_month_ = target_month_;
        view_day_ = target_day_;
        has_target_ = false;  // 消费一次即清（语音/串口直达 = 今天）
    } else if (have_now_) {
        view_year_ = now_.year;
        view_month_ = now_.month;
        view_day_ = now_.day;
    } else if (view_year_ <= 0) {
        view_year_ = 2000;
        view_month_ = 1;
        view_day_ = 1;
    }
    LoadEvents();
    events_dirty_ = false;
    ReloadDay(/*reanchor=*/true);
}

void DayViewPage::OnLeave() {
    if (root_ != nullptr) {
        lv_obj_add_flag(root_, LV_OBJ_FLAG_HIDDEN);
    }
    tick_timer_.OnLeave();
}

// 常驻内存预算（工单 23/33 红线）：销毁整棵树 + tick 定时器；视图态样式缓存
// 复位（重建后 Build 从样式 0 档起）；视图日/滚动位/跳转目标为逻辑状态，
// OnEnter 契约负责重进解析（今天/目标日 + 重锚），无陈旧缓存风险。
bool DayViewPage::Destroy() {
    tick_timer_.Destroy();
    if (root_ != nullptr) {
        lv_obj_delete(root_);  // 级联销毁视口/内容层/全部子控件
        root_ = nullptr;
    }
    for (lv_obj_t*& label : allday_labels_) {
        label = nullptr;
    }
    sep_band_ = nullptr;
    viewport_ = nullptr;
    content_ = nullptr;
    for (lv_obj_t*& label : hour_labels_) {
        label = nullptr;
    }
    for (lv_obj_t*& label : block_labels_) {
        label = nullptr;
    }
    now_chip_ = nullptr;
    now_line_ = nullptr;
    chrome_.Destroy();
    for (uint8_t& s : block_style_) {
        s = 0;
    }
    viewport_style_ = 0;
    sepband_style_ = 0;
    band_rows_ = 0;
    return true;
}

bool DayViewPage::OnKey(const KeyEvent& key) {
    if (key.action == KeyAction::kShortPress) {
        if (key.key == Key::kBoot) {
            ShiftDay(+1);  // 次日
            return true;
        }
        if (key.key == Key::kUser) {
            ShiftDay(-1);  // 前日
            return true;
        }
        return false;
    }
    if (key.action == KeyAction::kDoubleClick && key.key == Key::kUser) {
        // KEY 双击 = 时间轴下滚 3 小时（触底回绕 0:00，决策见头注释）
        scroll_min_ = DayViewModel::NextScroll(scroll_min_, viewport_h());
        ApplyScroll();
        return true;
    }
    if (key.action == KeyAction::kLongPress && key.key == Key::kUser) {
        // KEY 长按 = 返回月历（本页消费；无路由时不消费防御）
        if (ctx_.nav != nullptr) {
            ctx_.nav->GoBack();
            return true;
        }
        return false;
    }
    // BOOT 长按（=回主菜单，工单 30）/ BOOT 双击（=AI 对话）不消费 → 全局兜底
    return false;
}

void DayViewPage::OnRedraw() {
    chrome_.Refresh();  // 工单 46：状态栏三区刷新（时间/温湿度/WiFi+电量）
    MinuteTick();       // 1Hz 兜底（PageTickTimer 1s 为主通道；绝对分钟戳守卫幂等）
}

void DayViewPage::SetTargetDate(int year, int month, int day) {
    // 合法民用日才接受（DaysInMonth 含闰年规则；月历翻页可达 1901..2099 之外，
    // 农历标签界外自动留空，日期本身不设范围限制）
    if (year <= 0 || month < 1 || month > 12) {
        return;
    }
    if (day < 1 || day > CalendarModel::DaysInMonth(year, month)) {
        return;
    }
    target_year_ = year;
    target_month_ = month;
    target_day_ = day;
    has_target_ = true;
}

void DayViewPage::InvalidateEvents() {
    events_dirty_ = true;
    if (root_ == nullptr || !Visible()) {
        return;  // 不可见：脏标志已置位，OnEnter/MinuteTick 时生效
    }
    LoadEvents();
    events_dirty_ = false;
    RefreshNow();
    ReloadDay(/*reanchor=*/false);  // 数据变更保持用户滚动位
}

bool DayViewPage::RefreshNow() {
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

void DayViewPage::LoadEvents() {
    events_.clear();
    if (ctx_.calendar != nullptr) {
        events_ = ctx_.calendar->List();  // 已按 List() 契约升序
    }
}

void DayViewPage::ReloadDay(bool reanchor) {
    DayViewModel::BuildDayLayout(events_, view_year_, view_month_, view_day_,
                                 have_now_ ? now_ : CalendarNow{}, &layout_);

    // ---- 状态栏中区：视图日期 + 星期 + 农历（工单 46；替代原标题行 + 农历标签，
    //      09 引擎农历界外/非法日期自动留空）----
    char buf[96];
    {
        static const char* const kWeekCn[7] = {"周一", "周二", "周三", "周四",
                                               "周五", "周六", "周日"};
        char lunar[16] = "";
        LunarCalendar::DisplayLabel(view_year_, view_month_, view_day_, lunar, sizeof(lunar));
        const int wd = CalendarModel::WeekdayMondayFirst(view_year_, view_month_, view_day_);
        if (view_year_ > 0 && wd >= 0 && wd < 7) {
            std::snprintf(buf, sizeof(buf), "%d月%d日 %s %s",
                          view_month_, view_day_, kWeekCn[wd], lunar);
        } else if (view_year_ > 0) {
            std::snprintf(buf, sizeof(buf), "%d月%d日 %s", view_month_, view_day_, lunar);
        } else {
            std::snprintf(buf, sizeof(buf), "日视图");
        }
        chrome_.SetCenterText(buf);
    }

    // ---- 全天区 + 视口几何（档位互换，零本地属性） ----
    const int rows = layout_.AllDayRows();
    for (int i = 0; i < DayViewModel::kAllDayMaxRows; ++i) {
        if (i < rows) {
            const CalendarEvent& e = events_[layout_.allday[i]];
            if (i == 1 && layout_.AllDayHidden() > 0) {
                DayViewModel::FormatAllDayOverflow(layout_.AllDayHidden(), buf, sizeof(buf));
            } else if (!DayViewModel::FormatAllDayLine(e, buf, sizeof(buf))) {
                std::snprintf(buf, sizeof(buf), "%s", e.content.c_str());  // 防御
            }
            lv_label_set_text(allday_labels_[i], buf);
            lv_obj_remove_flag(allday_labels_[i], LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(allday_labels_[i], LV_OBJ_FLAG_HIDDEN);
        }
    }
    band_rows_ = rows;
    ApplyVariantStyle(viewport_, kViewportStyles, &viewport_style_,
                      static_cast<uint8_t>(rows));
    if (rows == 0) {
        lv_obj_add_flag(sep_band_, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_remove_flag(sep_band_, LV_OBJ_FLAG_HIDDEN);
        ApplyVariantStyle(sep_band_, kSepBandStyles, &sepband_style_,
                          static_cast<uint8_t>(rows - 1));
    }

    // ---- 日程块（池内复用：位置/尺寸/文本/反白态；多余隐藏） ----
    char text[96];
    for (size_t i = 0; i < CalendarModel::kMaxEvents; ++i) {
        lv_obj_t* block = block_labels_[i];
        if (block == nullptr) {
            continue;
        }
        if (i >= layout_.blocks.size()) {
            lv_obj_add_flag(block, LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        const DayBlock& b = layout_.blocks[i];
        const CalendarEvent& e = events_[b.event_index];
        if (!DayViewModel::FormatBlockLine(e, text, sizeof(text))) {
            std::snprintf(text, sizeof(text), "%s", e.content.c_str());  // 防御
        }
        lv_label_set_text(block, text);
        int x = 0;
        int w = 0;
        DayViewModel::LaneGeometry(b.lane, b.lanes, &x, &w);
        lv_obj_set_pos(block, x, b.y);
        lv_obj_set_size(block, w, b.h);
        ApplyVariantStyle(block, kBlockStyles, &block_style_[i],
                          b.imminent ? 1 : 0);
        lv_obj_remove_flag(block, LV_OBJ_FLAG_HIDDEN);
    }

    // ---- 滚动窗：进页/切日重锚；数据刷新保持位（夹取防视口档位变化越界） ----
    scroll_min_ = reanchor
                      ? DayViewModel::DefaultAnchor(layout_, IsViewToday(), now_,
                                                    viewport_h())
                      : DayViewModel::ClampScroll(scroll_min_, viewport_h());
    ApplyScroll();
    UpdateNowLine();

    minute_stamp_ = have_now_ ? CalendarModel::ToMinutes(now_) : -1;
    day_stamp_ = have_now_ ? CalendarModel::ToDays(now_) : -1;
}

void DayViewPage::ApplyScroll() {
    if (content_ != nullptr) {
        lv_obj_set_y(content_, -DayViewModel::MinuteToContentY(scroll_min_));
    }
}

void DayViewPage::UpdateNowLine() {
    if (now_chip_ == nullptr || now_line_ == nullptr) {
        return;
    }
    if (!have_now_ || !IsViewToday()) {
        lv_obj_add_flag(now_chip_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(now_line_, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    char chip[8];
    std::snprintf(chip, sizeof(chip), "%02d:%02d", now_.hour, now_.minute);
    lv_label_set_text(now_chip_, chip);
    const int line_y = DayViewModel::MinuteToContentY(now_.hour * 60 + now_.minute);
    lv_obj_set_y(now_chip_, line_y - 9);   // 牌高 18，中心对齐横线
    lv_obj_set_y(now_line_, line_y - 1);   // 线高 2，压住整分钟像素行
    lv_obj_remove_flag(now_chip_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(now_line_, LV_OBJ_FLAG_HIDDEN);
}

void DayViewPage::RestyleBlocks() {
    // 分钟 tick 专用：只重判 imminent 反白（复用月历时间窗纯函数），零重排。
    // 事件起始分钟跨过后 IsImminent 自动转 false → 反白消失。
    // 上界 = 块池容量（存储契约 20 条；Mock 超量注入时池外块本就不渲染）
    const size_t n = layout_.blocks.size() < CalendarModel::kMaxEvents
                         ? layout_.blocks.size()
                         : CalendarModel::kMaxEvents;
    for (size_t i = 0; i < n; ++i) {
        DayBlock& b = layout_.blocks[i];
        const bool imm = CalendarModel::IsImminent(events_[b.event_index], now_);
        if (imm == b.imminent) {
            continue;
        }
        b.imminent = imm;
        ApplyVariantStyle(block_labels_[i], kBlockStyles, &block_style_[i],
                          imm ? 1 : 0);
    }
}

void DayViewPage::MinuteTick() {
    if (root_ == nullptr || !Visible()) {
        return;
    }
    RefreshNow();
    if (!have_now_) {
        return;
    }
    // 绝对分钟戳守卫（工单 10 决策 7：tm_min 同值跨小时跳变会漏刷新）
    const int64_t stamp = CalendarModel::ToMinutes(now_);
    if (stamp == minute_stamp_) {
        return;
    }
    minute_stamp_ = stamp;
    // 日程重读（月历页同款每分钟纪律：设备 NvsCalendarStore 已缓存解析结果，
    // List() 为互斥保护的缓存拷贝）：签名比较，未变则零重排（分钟 tick 只动
    // 时间线）；控制面变更另有 InvalidateEvents 即时通道，二者互补。
    bool reload = events_dirty_;
    if (reload) {
        LoadEvents();
    } else if (EventsChanged()) {
        reload = true;
    }
    if (reload) {
        events_dirty_ = false;
        ReloadDay(/*reanchor=*/false);  // 数据变更保持用户滚动位
        return;
    }
    if (CalendarModel::ToDays(now_) != day_stamp_) {
        ReloadDay(/*reanchor=*/false);  // 跨日：今天前缀/时间线显隐/反白全重算
        return;
    }
    // 常规分钟推进：只动时间线两控件 + imminent 重判（局部脏区，不整页重排）
    UpdateNowLine();
    RestyleBlocks();
}

// 存储快照与缓存逐条比较（≤20 条 × ≤48B，分钟级成本可忽略）；
// CalendarEvent 无 operator==（C++17），手工逐字段比较
bool DayViewPage::EventsChanged() {
    if (ctx_.calendar == nullptr) {
        return false;
    }
    const std::vector<CalendarEvent> fresh = ctx_.calendar->List();
    if (fresh.size() != events_.size()) {
        events_ = fresh;
        return true;
    }
    for (size_t i = 0; i < fresh.size(); ++i) {
        const CalendarEvent& a = fresh[i];
        const CalendarEvent& b = events_[i];
        if (a.year != b.year || a.month != b.month || a.day != b.day ||
            a.hour != b.hour || a.minute != b.minute || a.content != b.content) {
            events_ = fresh;
            return true;
        }
    }
    return false;
}

void DayViewPage::ShiftDay(int delta) {
    if (view_year_ <= 0) {
        RefreshNow();
        if (!have_now_) {
            return;  // 无钟且无视图日：无从步进（防御）
        }
        view_year_ = now_.year;
        view_month_ = now_.month;
        view_day_ = now_.day;
    }
    DayViewModel::ShiftDate(&view_year_, &view_month_, &view_day_, delta);
    if (events_dirty_) {
        LoadEvents();
        events_dirty_ = false;
    }
    ReloadDay(/*reanchor=*/true);  // 切日重锚（今天→now 居中；他日→首条/6:00）
}

bool DayViewPage::IsViewToday() const {
    return have_now_ && now_.year == view_year_ && now_.month == view_month_ &&
           now_.day == view_day_;
}

bool DayViewPage::Visible() const {
    return root_ != nullptr && !lv_obj_has_flag(root_, LV_OBJ_FLAG_HIDDEN);
}

int DayViewPage::viewport_y() const {
    return kViewportY[band_rows_];
}

int DayViewPage::viewport_h() const {
    return kViewportH[band_rows_];
}

bool DayViewPage::now_line_visible() const {
    return now_line_ != nullptr && !lv_obj_has_flag(now_line_, LV_OBJ_FLAG_HIDDEN);
}

void DayViewPage::TickTimerCb(lv_timer_t* timer) {
    // 回调在 lv_timer_handler 内执行（真机 = lvgl_port 持锁任务；模拟器 = Step），
    // 页面不自锁（框架契约，ui/README §2.1）
    auto* self = static_cast<DayViewPage*>(lv_timer_get_user_data(timer));
    if (self != nullptr) {
        self->MinuteTick();
    }
}

}  // namespace rlcd_ui
