#ifndef RLCD_UI_APPS_DAYVIEW_PAGE_H
#define RLCD_UI_APPS_DAYVIEW_PAGE_H

#include <lvgl.h>

#include <vector>

#include "ui/apps/dayview_model.h"
#include "ui/apps/page_chrome.h"
#include "ui/apps/page_tick_timer.h"
#include "ui/framework/app_context.h"
#include "ui/framework/page.h"

namespace rlcd_ui {

// 日视图页（工单 41，Outlook 风格单日时间线）。注册 id "dayview"。
// **不进主菜单**（MenuModel 隐藏名单，决策见工单 41 Comments）：入口 =
// 月历页 KEY 长按（选中日期）/ MCP self.ui.navigate / 串口 screen dayview。
//
// 布局（400×300，1-bit 反射屏，黑底白字，与月历同族）：
// ┌──────────────────────────────────────────────┐
// │ 今天 12月13日 周日               冬月十五      │ y 1..20  标题 + 农历（09 引擎）
// │ ─────────────────────────────────────────    │ y 21 分隔线
// │ 全天 大雪节气                                 │ y 22.. 全天区 0..2 行（19px/行，
// │ ─────────────────────────────────────────    │        >=3 条时首条+溢出汇总行）
// │ 06:00 ──────────────────────────────────     │ ┐
// │        ┌───────────────────────────┐         │ │ 时间轴视口（余高 223..262px）
// │ 07:00 ─│07:30 晨会                 │         │ │ 40px/小时，内容总高 960px
// │        └───────────────────────────┘         │ │ 块 = 开始时间线性落位，
// │ ▶13:45══════════════════════════════         │ │ 默认 30 分钟高（20px）
// │        ┌──────────────┐┌──────────────┐      │ │ 重叠簇并排分道
// │ 14:00 ─│14:00 评审    ││14:15 讨论    │      │ │ 1 小时内开始 → 反白
// │        └──────────────┘└──────────────┘      │ ┘
// │   B next day  K prev day  Kx2 scroll ...     │ y 289.. 提示行（5×7 字体）
// └──────────────────────────────────────────────┘
//
// 当前时间线：反白时刻牌（白底黑字 HH:MM）+ 2px 白横线，仅视图日=今天时显示；
// PageTickTimer（1s）分钟级移动——只重定位 2 个控件（局部脏区，不整页重排）。
//
// 键位（工单 41 决策，Comments 记录）：
// - BOOT 短按 = 次日；KEY 短按 = 前日（跨月/跨年经 ShiftDate 确定回绕）；
// - KEY 双击 = 时间轴下滚 3 小时（触底回绕 0:00——单向循环可达全日）；
// - KEY 长按 = 返回月历（GoBack，本页消费）；
// - BOOT 长按（回主菜单）/ BOOT 双击（AI 对话）不消费 → 全局兜底（工单 30/04）。
//
// 滚动锚点（进页/切日时一次性定位，之后不自动跟随）：
// 今天 = now 居中；他日有定时日程 = 首条前 1h；他日无日程 = 6:00。
//
// 刷新策略（与月历页同纪律）：
// - 控件一次建齐（24 小时行 + 20 块池 + 全天 2 行），切日/滚动只改文本/位置/
//   样式指针，零控件创建销毁；小时行位置烘入编译期 const 样式（工单 25 模式），
//   块位置随布局动（本地属性，上限 20 个，预算见工单 41 Comments）；
// - 分钟 tick（PageTickTimer 1s + 1Hz OnRedraw 双保险，绝对分钟戳守卫）只动
//   时间线两控件 + imminent 反白重判（复用 CalendarModel::IsImminent）；日程
//   每分钟签名比较重读（月历页同款纪律，未变零重排），控制面变更另有
//   InvalidateEvents 即时通道；
// - 跨日（视图页开着过午夜）：今天前缀/时间线显隐随 ReloadDay 重算；
// - 控制面日程变更经 InvalidateEvents()（PostTask 投递）立即刷新，不等分钟 tick。
class DayViewPage : public Page {
public:
    static constexpr const char* kPageId = "dayview";

    explicit DayViewPage(const AppContext& ctx) : ctx_(ctx), chrome_(ctx) {}

    const char* Id() const override { return kPageId; }
    const char* Title() const override { return "日视图"; }
    PageChrome& chrome() { return chrome_; }  // 工单 54：单一事实源审计断言入口

    void Build(lv_obj_t* parent) override;
    void OnEnter() override;
    void OnLeave() override;
    bool OnKey(const KeyEvent& key) override;
    void OnRedraw() override;
    bool Destroy() override;

    // 月历页 KEY 长按跳转前注入目标日期（UI 线程直调 + NavigateTo 投递；
    // OnEnter 消费一次后清除——语音/串口直达时无目标 = 今天）。
    // 非法日期忽略（防御）。
    void SetTargetDate(int year, int month, int day);

    // 控制面日程变更后经 UiRouter::PostTask 调用（CalendarPage 同款模式）：
    // 可见时立即重读并重排（保持当前滚动位），不可见仅置脏标志。
    void InvalidateEvents();

    // ===== 测试观测面（渲染快照断言用，不参与渲染逻辑） =====
    int view_year() const { return view_year_; }
    int view_month() const { return view_month_; }
    int view_day() const { return view_day_; }
    int scroll_min() const { return scroll_min_; }
    int band_rows() const { return band_rows_; }      // 全天区行数 0..2（=视口几何档位）
    int viewport_y() const;                           // 当前视口 y（band_rows_ 派生）
    int viewport_h() const;                           // 当前视口高（滚动窗计算入参）
    const DayLayout& layout() const { return layout_; }
    bool now_line_visible() const;                    // 时间线显隐（视图日=今天且有钟）

private:
    bool RefreshNow();                // clock → now_/have_now_
    void LoadEvents();                // CalendarStore::List() → events_
    // 重排全页：布局重算 + 标题/农历/全天区/块 + 视口几何；reanchor=true 时
    // 按 DefaultAnchor 重定位滚动窗（进页/切日），false 保持滚动位（数据/跨日刷新）
    void ReloadDay(bool reanchor);
    void ApplyScroll();               // content y = -MinuteToContentY(scroll_min_)
    void UpdateNowLine();             // 时间线显隐 + 位置 + 时刻牌文本
    void RestyleBlocks();             // imminent 反白重判（分钟 tick 用，零重排）
    void MinuteTick();                // 绝对分钟戳守卫：时间线移动/跨日重排
    bool EventsChanged();             // 存储快照 vs 缓存逐条比较（分钟级重读纪律）
    void ShiftDay(int delta);         // 切日（ShiftDate + ReloadDay 重锚）
    bool IsViewToday() const;         // 视图日 == 今天（have_now_ 前提）
    bool Visible() const;
    static void TickTimerCb(lv_timer_t* timer);

    // 时间线分钟级移动定时器周期（1s：分钟边界检测滞后 < 1s，局部脏区）
    static constexpr uint32_t kTickPeriodMs = 1000;

    AppContext ctx_;
    PageChrome chrome_;  // 工单 46：反色状态栏（中区=视图日期+农历）+ 5×7 提示行
    lv_obj_t* root_ = nullptr;
    lv_obj_t* allday_labels_[DayViewModel::kAllDayMaxRows] = {};
    lv_obj_t* sep_band_ = nullptr;    // 全天区分隔线（n=0 隐藏；两档 y 样式互换）
    lv_obj_t* viewport_ = nullptr;    // 时间轴视口（三档几何 const 样式互换）
    lv_obj_t* content_ = nullptr;     // 960px 内容层（唯一滚动位移对象）
    lv_obj_t* hour_labels_[24] = {};  // 小时行（文本+顶边线，位置烘入样式）
    lv_obj_t* block_labels_[CalendarModel::kMaxEvents] = {};  // 日程块池
    lv_obj_t* now_chip_ = nullptr;    // 当前时刻牌（白底黑字 HH:MM）
    lv_obj_t* now_line_ = nullptr;    // 当前时间横线（2px 白）
    // 视觉态样式缓存（kBlockStyles/kViewportStyles/kSepBandStyles 下标；
    // Build/Destroy 复位，视图态不跨重建）
    uint8_t block_style_[CalendarModel::kMaxEvents] = {};
    uint8_t viewport_style_ = 0;
    uint8_t sepband_style_ = 0;
    PageTickTimer tick_timer_;        // 工单 34 组件：分钟级时间线移动

    CalendarNow now_{};
    bool have_now_ = false;
    int view_year_ = 0;               // 视图日（0 = 尚未解析）
    int view_month_ = 0;
    int view_day_ = 0;
    bool has_target_ = false;         // SetTargetDate 待消费标志
    int target_year_ = 0, target_month_ = 0, target_day_ = 0;
    int scroll_min_ = 0;              // 滚动窗顶（当日起分钟）
    int band_rows_ = 0;               // 当前全天区行数（视口几何档位）
    int64_t minute_stamp_ = -1;       // MinuteTick 绝对分钟戳锚点（工单 10 决策 7）
    int64_t day_stamp_ = -1;          // 最近重排时的"今天"天数戳（跨日检测）
    bool events_dirty_ = true;
    std::vector<CalendarEvent> events_;
    DayLayout layout_;
};

}  // namespace rlcd_ui

#endif  // RLCD_UI_APPS_DAYVIEW_PAGE_H
