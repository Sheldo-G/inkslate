#ifndef RLCD_UI_APPS_CALENDAR_PAGE_H
#define RLCD_UI_APPS_CALENDAR_PAGE_H

#include <lvgl.h>

#include <vector>

#include "ui/apps/calendar_model.h"
#include "ui/apps/page_chrome.h"
#include "ui/framework/app_context.h"
#include "ui/framework/page.h"
#include "ui/framework/page_registry.h"

namespace rlcd_ui {

// 月历页（工单 10；工单 41 R1 跳日视图 + R2 用户驱动修订：农历完整/提示行/
// 日程条按键开关）。注册 id "calendar"（README §2.7 主菜单槽位契约）。
//
// 布局（400×300，1-bit 反射屏，黑底白字；两档几何，const 样式换档）：
// ┌──────────────────────────────────────────────┐
// │ 2026年12月              今天 12-05│⚠今15:00会 │ y 1..20 标题行（右：无 imminent
// │  一   二   三   四   五   六   日              │ y 22..37 周表头（周一起始）
// │ ┌──┬──┬──┬──┬──┬──┬──┐                       │   时"今天 MM-DD"；有 imminent
// │ │  │ 1│ 2│ 3│ 4│ 5│ 6│   档0（默认收起）：    │   日程时换反白紧凑行，见下）
// │ │  │  │  │  │  │  │  │   网格 ≤6 行×41px      │
// │ └──┴──┴──┴──┴──┴──┴──┘   y 40..285           │
// │ B month+  K month-  Hold K day  K x2 bar ... │ y 289..297 提示行（5×7 字体）
// ├──────────────────────────────────────────────┤
// │ 档1（KEY 双击展开日程条）：网格 6 行×31px      │ y 40..225（格仅公历日）
// │ ────────────────────────────────             │ y 226 分隔线
// │ 今天 15:00 开会     ← 1 小时内开始：反白      │ y 227..286 3 行×20px
// └──────────────────────────────────────────────┘
//
// 农历完整（工单 41 R2 需求 1）：档0 格高 41px = 16px 字体两行（line_height 20×2）
// + 1px 余量——公历日 + 农历/节气标签完整渲染不裁切（旧 32px 格裁掉农历下半）；
// 档1 为日程条让位格高 31px，格内仅公历日（农历 intentional 让位，非裁切——
// 收起日程条即恢复完整农历；决策记录见工单 41 R2 Comments）。
//
// 格子视觉（1-bit 无灰度；反白 = 白底黑字，与菜单/设置同约定）：
// - 普通日：黑底白字；
// - 有日程：2px 白色描边（高亮，spec 用户故事 26）；
// - 今天：整格反白；
// - 今天+有日程：反白 + 黑色描边（描边换色保持在白底上可见）。
//
// 键位（工单 41 R2 重排；BOOT 长按全局语义不动）：
// - BOOT 短按 = 下月；KEY 短按 = 上月（跨年回绕）；
// - KEY 长按 = 跳转选中日期的日视图（dayview 页）。选中日期规则：视图月含今天
//   → 今天；否则 → 视图月 1 日（决策记录见工单 41 Comments）；
// - KEY 双击 = 日程条开关（档0 收起 ⇄ 档1 展开；R2 需求 3。原"回今天"键移除：
//   OnEnter 恒回今天所在月 + 标题行恒显"今天 MM-DD" + 日视图往返亦回今天，
//   决策记录见工单 41 R2 Comments）；
// - BOOT 长按不消费 → 全局兜底 = 回主菜单（工单 30）；
// - BOOT 双击不消费 → 全局兜底 = 开始/停止 AI 对话。
//
// 收起态 imminent 信息不丢（R2 需求 3 约束）：档0 下若"接下来 3 条"中存在
// 1 小时内开始的日程 → 标题行右标签换**反白紧凑行**（FormatScheduleLine，
// "今15:00开会" 同款 legacy 紧凑格式）；不自动展开日程条（反射屏全刷慢，
// 分钟边界自动换档会造成整网格跳变；标题行恒在视野内，反白语义与条/日视图
// 一致）。展开态行 0 反白照旧（spec 用户故事 27）。
//
// 日程条开关**不持久化**（会话级视图态：OnEnter 复位收起，与视图月复位同契约；
// NVS 写入 per toggle 无收益，决策记录）。
//
// 刷新策略（工单 10 性能契约；实测数据见工单 Comments）：
// - 翻月只重写已建 42 个 label 的文本/样式（零控件创建销毁）；农历/节气标签
//   随 BuildMonth 整月一次算出并缓存在 cells_（09 Comments 对接提示：按月
//   缓存，避免每格重复求根），仅视图月/跨日/日程变更时重建；
// - 1Hz OnRedraw 仅在分钟变化时重读事件缓存并刷新底部 3 行/标题 imminent 提示
//   （网格不动）；跨日重建网格（今天标记移动）。控制面（MCP/串口 cal）改动日程
//   后经 InvalidateEvents() 立即刷新，不等下一分钟。
// - 换档（KEY 双击）只换行/格 const 样式指针 + 格文本行模式，零控件创建销毁。
class CalendarPage : public Page {
public:
    static constexpr const char* kPageId = "calendar";

    // registry（工单 41）：KEY 长按跳转日视图用（Find dayview 页 → 注入目标日期
    // → NavigateTo，与主菜单页同款注册表注入模式）。不可为 nullptr（两端宿主壳
    // 都在注册表就位后构造）。
    CalendarPage(const AppContext& ctx, PageRegistry* registry)
        : ctx_(ctx), registry_(registry), chrome_(ctx) {}

    const char* Id() const override { return kPageId; }
    const char* Title() const override { return "月历"; }
    PageChrome& chrome() { return chrome_; }  // 工单 54：单一事实源审计断言入口

    void Build(lv_obj_t* parent) override;
    void OnEnter() override;
    void OnLeave() override;
    bool OnKey(const KeyEvent& key) override;
    void OnRedraw() override;
    // 工单 23：销毁整棵 LVGL 对象树释放常驻内存（工单 10 实测 ~17KB 全页最大；
    // 工单 25 瘦身：共享 const 样式 + flex 行容器，常驻降至 ~11KB）；
    // 事件缓存/视图月为逻辑状态，OnEnter 既有契约负责复位刷新；
    // 视觉态样式缓存（cell_style_/row_style_/bar_style_）随树销毁复位
    //（视图态不跨重建）。
    bool Destroy() override;

    // 控制面在日程变更后经 UiRouter::PostTask 调用：页面可见时立即整刷
    //（事件缓存 + 网格高亮 + 底部条/标题提示）；未 Build/不可见时仅置脏标志。
    void InvalidateEvents();

    // ===== 测试观测面（渲染快照断言用，不参与渲染逻辑） =====
    int view_year() const { return view_year_; }
    int view_month() const { return view_month_; }
    const CalendarDayCell& cell(int index) const { return cells_[index]; }
    int grid_rows() const { return rows_; }
    bool bar_visible() const { return bar_visible_; }  // 日程条展开态（R2）

private:
    bool RefreshNow();          // clock → now_/have_now_
    void LoadEvents();          // CalendarStore::List() → events_（无存储=空表）
    void RebuildGrid();         // BuildMonth → 42 格文本/样式（随档位数行模式）+ 标题
    void RefreshUpcomingBar();  // 日程条 3 行/标题 imminent 反白提示（随档位显隐）
    // 工单 46：状态栏中区标题 = 视图月（"2026年12月"）；档0 收起且有 1 小时内
    // imminent 日程时换紧凑行（"今15:00开会"，R2 需求 3 收起态信息不丢）。
    void UpdateCenterTitle();
    void SetBarVisible(bool visible);  // 换档：行/格样式换档 + 格文本 + 条显隐
    void ShiftMonth(int delta); // 翻月（跨年回绕）+ 重建网格
    // KEY 长按（工单 41）：跳转选中日期的日视图页。选中日期 = 视图月含今天
    // 则为今天，否则为视图月 1 日；经 DayViewPage::SetTargetDate 注入后
    // NavigateTo 投递（日视图 OnEnter 消费一次即清；未注册/无路由安全 no-op）。
    void OpenDayView();
    bool Visible() const;

    AppContext ctx_;
    PageRegistry* registry_ = nullptr;  // 工单 41：dayview 跳转查表用
    PageChrome chrome_;  // 工单 46：反色状态栏（中区=视图月/imminent）+ 5×7 提示行
    lv_obj_t* root_ = nullptr;
    lv_obj_t* weekday_labels_[CalendarModel::kCols] = {};
    // 工单 25：网格 6 行 flex 容器（行位置/行高烘入共享 const 样式，两档各一套；
    // 4/5 行月整行隐藏，格在行内自动排布 → 42 格零位置属性、零本地样式）
    lv_obj_t* row_objs_[CalendarModel::kMaxRows] = {};
    lv_obj_t* cell_labels_[CalendarModel::kMaxCells] = {};
    lv_obj_t* sep_ = nullptr;           // 档1 分隔线（档0 隐藏）
    lv_obj_t* bar_labels_[CalendarModel::kUpcomingCount] = {};  // 档1 日程条
    // 视觉态样式缓存（kCellStyles[档*4+态]/kRowStyles[档*6+行]/kBarStyles[行][态]
    // 下标；Build/Destroy 复位）：状态不变则跳过 replace_style，翻月/分钟 tick
    // 零样式操作
    uint8_t cell_style_[CalendarModel::kMaxCells] = {};
    uint8_t row_style_[CalendarModel::kMaxRows] = {};
    uint8_t bar_style_[CalendarModel::kUpcomingCount] = {};

    CalendarNow now_{};
    bool have_now_ = false;
    int view_year_ = 0;          // 当前视图月（0 = 尚未取到时钟）
    int view_month_ = 0;
    int64_t grid_day_stamp_ = -1;  // 网格最近构建时的"今天"天数戳（跨日重建锚点）
    int64_t bar_stamp_ = -1;       // 底部条/标题提示最近刷新的绝对分钟戳（分钟 tick
                                   // 锚点；不用 tm_min——同分钟值跨小时跳变会漏刷新）
    bool events_dirty_ = true;   // 事件缓存脏标志（OnEnter/InvalidateEvents 置位）
    bool bar_visible_ = false;   // 日程条展开态（R2；OnEnter 复位收起，不持久化）
    int rows_ = 0;               // 当前视图月实际行数（4..6，多余行隐藏）
    CalendarDayCell cells_[CalendarModel::kMaxCells] = {};
    std::vector<CalendarEvent> events_;
};

}  // namespace rlcd_ui

#endif  // RLCD_UI_APPS_CALENDAR_PAGE_H
