#ifndef RLCD_UI_APPS_DAYVIEW_MODEL_H
#define RLCD_UI_APPS_DAYVIEW_MODEL_H

#include <cstddef>
#include <vector>

#include "ui/apps/calendar_model.h"
#include "ui/framework/services.h"

namespace rlcd_ui {

// 日视图（Outlook 风格单日时间线，工单 41）纯逻辑模型；渲染在
// apps/dayview_page.cc。与月历同一纪律：全部静态纯函数，宿主可测，
// 不触 LVGL/存储/时钟实现。
//
// 职责：
// - 时间→像素线性映射：分钟 → 内容坐标 px（kHourH=40px/小时 → y = min*2/3，
//   纯整数运算，宿主断言与渲染共用同一实现，杜绝两端各算一套）；
// - 滚动窗：可视窗分钟数 / 滚动夹取 / KEY 双击步进（+3h，触底回绕到 0:00）；
// - 默认锚点：今天=now 居中；他日有日程=首条前 1h；他日无日程=6:00
//   （工单 41 决策，Comments 记录）；
// - 单日布局 BuildDayLayout：按日期过滤 → 全天区（List() 序保留，>2 条时
//   首条 + 溢出汇总行）+ 定时块（默认 30 分钟时长——CalendarEvent 无结束
//   时间字段，工单 41 决策）；重叠簇内并排分道（贪心最左可用道，道宽均分）；
// - 反白语义复用 CalendarModel::IsImminent（1 小时内开始，绝不重写）；
// - 日期步进 ShiftDate（days-from-civil 逆变换，跨月/跨年/闰年确定）；
// - 行格式化：标题（今天前缀 + 周名）/ 块行 "HH:MM 内容" / 全天行 "全天 内容"。
//
// "现在"与月历同源：CalendarNow 显式传入（页面从 ClockProvider 换算）。

// 单个定时日程块的布局结果（内容坐标系，px）
struct DayBlock {
    size_t event_index = 0;  // 指回输入 events 的下标
    int start_min = 0;       // 当日起始分钟 [0,1439]
    int y = 0;               // 内容坐标 y = MinuteToContentY(start_min)
    int h = 0;               // 块高 px（默认 30 分钟；日末裁剪到内容底）
    int lane = 0;            // 重叠簇内车道 0..lanes-1
    int lanes = 0;           // 所属簇的总车道数（1 = 无重叠，整宽）
    bool imminent = false;   // 1 小时内开始 → 反白（复用 CalendarModel::IsImminent）
};

// 单日布局结果
struct DayLayout {
    // 全天区最多行数（>=3 条时首条 + 溢出汇总行；DayViewModel 引用同一常量）
    static constexpr size_t kMaxRows = 2;

    std::vector<size_t> allday;  // 全天条目下标（保持 List() 升序内的相对序）
    std::vector<DayBlock> blocks;  // 定时块（按 start_min 升序，车道已分配）

    // 全天区行数 0..kMaxRows
    int AllDayRows() const {
        if (allday.empty()) return 0;
        return allday.size() >= kMaxRows ? static_cast<int>(kMaxRows) : 1;
    }
    // 溢出行文案里的隐藏条数（AllDayRows()==2 且溢出时 > 0）
    size_t AllDayHidden() const {
        return allday.size() > kMaxRows ? allday.size() - 1 : 0;
    }
};

class DayViewModel {
public:
    // ---- 几何契约（页面 const 样式与宿主断言的共同事实来源） ----
    static constexpr int kHourH = 40;          // px/小时（30 分钟块 = 20px，容 16px 字体）
    static constexpr int kDayMinutes = 1440;
    static constexpr int kContentH = kDayMinutes * kHourH / 60;  // 960px 内容总高
    static constexpr int kBlockMinutes = 30;   // 无结束时间字段 → 默认块时长（决策记录）
    static constexpr int kBlockH = kBlockMinutes * kHourH / 60;   // 20px
    static constexpr int kGutterW = 46;        // 左侧小时刻度列宽（"06:00" 16px 字体）
    static constexpr int kLaneX0 = 48;         // 块区左界
    static constexpr int kLaneAreaW = 348;     // 块区总宽（48..395，右边距 4px）
    static constexpr int kAllDayMaxRows = DayLayout::kMaxRows;  // 全天区最多行数
    static constexpr int kScrollStepMin = 180; // KEY 双击滚动步进 = 3 小时
    static constexpr int kDefaultAnchorMin = 360;  // 他日无日程默认锚点 = 6:00

    // ---- 时间→像素线性映射（唯一实现） ----
    static int MinuteToContentY(int minute);   // minute*2/3，越界不夹取（纯映射）

    // ---- 滚动窗 ----
    // 可视窗分钟数 = 视口内高 px × 60 / kHourH（截断取整）
    static int WindowMinutes(int viewport_h);
    // 滚动上限（含）：1440 - window；window >= 1440 时 0
    static int MaxScroll(int viewport_h);
    // 夹取进 [0, MaxScroll]；非法视口（<=0）按 0 处理
    static int ClampScroll(int scroll_min, int viewport_h);
    // KEY 双击步进：+kScrollStepMin；越过上限回绕到 0（决策：单向循环可达全日）
    static int NextScroll(int scroll_min, int viewport_h);
    // 进页默认锚点：今天 = now - window/2；他日有定时日程 = 首条前 60 分钟；
    // 他日无日程 = 6:00。结果经 ClampScroll。
    static int DefaultAnchor(const DayLayout& layout, bool is_today,
                             const CalendarNow& now, int viewport_h);

    // ---- 单日布局 ----
    // events 须为 List() 升序（设备/模拟器存储契约）；过滤出 (y,m,d) 当日条目：
    // 全天（hour<0）→ allday（相对序保留）；定时 → blocks（升序 + 重叠簇分道 +
    // imminent 标记）。now 用于 imminent 与 DefaultAnchor（非当日条目永不反白，
    // IsImminent 语义天然保证）。
    static void BuildDayLayout(const std::vector<CalendarEvent>& events,
                               int year, int month, int day,
                               const CalendarNow& now, DayLayout* out);

    // 簇内车道 → 块几何：x/w 输出（道宽均分 kLaneAreaW，块间 4px 隙）。
    // lanes 夹到 [1, kLaneMax]；lane 夹到 [0, lanes-1]。
    static constexpr int kLaneMax = 4;  // 车道数上限（更多重叠也按 4 道均分，块宽保底）
    static void LaneGeometry(int lane, int lanes, int* x, int* w);

    // ---- 日期步进（days-from-civil 逆变换；跨月/跨年/闰年确定，无 mktime） ----
    static void ShiftDate(int* year, int* month, int* day, int delta_days);

    // ---- 行格式化（buf 不足/截断返回 false，不写半截 UTF-8；同月历 WriteAll 语义） ----
    // 标题："12月13日 周日"；is_today 时前缀 "今天 "。weekday 非法（防御）省略周名。
    static bool FormatTitle(int year, int month, int day, bool is_today,
                            char* buf, size_t buf_size);
    // 块行："14:00 评审"（时间 + 空格 + 内容）
    static bool FormatBlockLine(const CalendarEvent& e, char* buf, size_t buf_size);
    // 全天行："全天 大雪节气"
    static bool FormatAllDayLine(const CalendarEvent& e, char* buf, size_t buf_size);
    // 全天溢出汇总行："全天 还有 N 条"（hidden = AllDayHidden()）
    static bool FormatAllDayOverflow(size_t hidden, char* buf, size_t buf_size);
};

}  // namespace rlcd_ui

#endif  // RLCD_UI_APPS_DAYVIEW_MODEL_H
