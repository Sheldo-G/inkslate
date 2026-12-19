#ifndef RLCD_UI_APPS_CALENDAR_MODEL_H
#define RLCD_UI_APPS_CALENDAR_MODEL_H

#include <cstddef>
#include <string>
#include <vector>

#include "ui/framework/services.h"

namespace rlcd_ui {

// 月历 App 纯逻辑模型（工单 10；渲染在 apps/calendar_page.cc）。
//
// 职责（全部静态纯函数，宿主可测；不触 LVGL/存储/时钟实现）：
// - 月网格排布：周一起始（决策见工单 10 Comments），首行空位 + 4..6 行；
// - 农历/节气标签：调用工单 09 引擎 LunarCalendar::DisplayLabel
//   （优先级：节气 > 初一/十五月名 > 农历日名），逐月构建一次即缓存
//   （09 Comments 对接提示：避免每格重复求根——由调用方按月重建触发）；
// - 时间窗判定："接下来的 N 条日程"（未开始的日程按 List() 升序取前 N）与
//   "1 小时内开始"反白判定（仅定时条目；[0,60) 分钟窗口，含跨日/跨月）；
// - 到点提醒匹配：定时条目 (日期==今天 && HH:MM==现在分钟)；
// - 行格式化：底部日程条（今天/明天/M-D 前缀）与 legacy 卡片紧凑行；
// - 参数解析/校验：MCP self.calendar.* 与串口 cal 命令共用同一套
//   （spec 用户故事 43：多入口同一分发）。
//
// "现在"以 CalendarNow（民用本地时间，分钟粒度）显式传入：页面从
// ClockProvider::GetLocalTime 换算，测试直接构造或经 Mock/Fake 时钟驱动，
// 逻辑本身不依赖时区/mktime（纯 days-from-civil 整数运算，跨平台确定）。

// 民用本地时间快照（分钟粒度；时间窗判定的输入）
struct CalendarNow {
    int year = 0, month = 0, day = 0;
    int hour = 0, minute = 0;

    static CalendarNow FromTm(const struct tm& t);
};

// 月网格单元（BuildMonth 输出）
struct CalendarDayCell {
    int day = 0;             // 1..31；空位 = 0
    bool in_month = false;   // 是否本月日期（空位 false）
    bool is_today = false;   // 是否今天（页面反白锚点）
    bool has_event = false;  // 当日是否有日程（含全天；页面高亮）
    char label[16] = "";     // 农历/节气标签（引擎 DisplayLabel；界外留空）
};

class CalendarModel {
public:
    // 网格契约：周一起始，最多 6 行 × 7 列
    static constexpr int kCols = 7;
    static constexpr int kMaxRows = 6;
    static constexpr int kMaxCells = kCols * kMaxRows;

    // 时间窗契约：底部日程条常驻 3 条；起始前 60 分钟内（[0,60) 分钟）反白
    static constexpr size_t kUpcomingCount = 3;
    static constexpr int kImminentMinutes = 60;

    // 存储契约（工单 10 决策，README 记录）：单设备最多 20 条日程；
    // 内容上限 48 字节（16px 字体屏显约 16 个汉字，超长由 LONG_CLIP 裁剪）
    static constexpr size_t kMaxEvents = 20;
    static constexpr size_t kMaxContentBytes = 48;

    // ---- 历法 ----
    static bool IsLeapYear(int year);
    static int DaysInMonth(int year, int month);        // 非法月份返回 0
    static int LeadingBlanks(int year, int month);      // 首日前的空位数 0..6（周一起始）
    static int RowCount(int year, int month);           // 需要的行数 4..6；非法月份 0
    // 星期（周一=0 .. 周日=6）；非法日期返回 -1
    static int WeekdayMondayFirst(int year, int month, int day);

    // 构建整月网格（42 格全写：空位 in_month=false）。
    // today 用于 is_today 标记（与 month 不同月时全部为 false）；
    // events 用于 has_event（按日期匹配，含全天条目）。
    // 标签经 09 引擎 DisplayLabel（公历超出 1901..2099 时留空，不崩溃）。
    static void BuildMonth(int year, int month, const CalendarNow& today,
                           const std::vector<CalendarEvent>& events,
                           CalendarDayCell* cells);

    static bool HasEventOn(const std::vector<CalendarEvent>& events,
                           int year, int month, int day);

    // ---- 时间戳换算（页面刷新锚点/测试用；与时间窗判定同一 days-from-civil 基） ----
    static int64_t ToDays(const CalendarNow& n);     // 距 1970-01-01 的天数
    static int64_t ToMinutes(const CalendarNow& n);  // ToDays*1440 + hour*60 + minute

    // ---- 日程排序（services.h List() "按日期+时间升序"契约的唯一实现，
    //      设备 NvsCalendarStore 与模拟器 MockCalendar 共用，避免语义漂移）----
    static bool EventLess(const CalendarEvent& a, const CalendarEvent& b);
    static void SortEvents(std::vector<CalendarEvent>* events);  // 稳定排序

    // ---- 时间窗判定 ----
    // 未开始：定时条目起始分钟 >= 现在分钟；全天条目日期 >= 今天（当天内持续）。
    static bool IsUpcoming(const CalendarEvent& e, const CalendarNow& now);
    // 按列表顺序（须已按 List() 升序）取"接下来"的日程下标，最多 count 个。
    static std::vector<size_t> UpcomingIndices(const std::vector<CalendarEvent>& events,
                                               const CalendarNow& now, size_t count);
    // 1 小时内开始（反白）：定时条目且 0 <= 起始-现在 < kImminentMinutes 分钟；
    // 全天条目永不反白。跨日/跨月经 days-from-civil 整数运算天然正确。
    static bool IsImminent(const CalendarEvent& e, const CalendarNow& now);
    // 到点提醒匹配：定时条目且 日期==今天 && HH:MM==现在分钟（每分钟一次触发窗；
    // 全天条目不提醒——与旧 memo 无时间条目不触发闹钟一致）。
    static bool IsDue(const CalendarEvent& e, const CalendarNow& now);

    // ---- 行格式化 ----
    // 页面底部条："今天 15:00 开会" / "明天 09:00 晨会" / "12-07 全天 牙医" /
    // 跨年 "2027-01-02 08:00 开工"。buf 不足返回 false（不越界、不截半字）。
    static bool FormatEventLine(const CalendarEvent& e, const CalendarNow& now,
                                char* buf, size_t buf_size);
    // legacy 卡片紧凑行（126px 窄卡）："今15:00开会" / "明09:00晨会" /
    // "12/7全天牙医" / "12/7 14:30牙医"。
    static bool FormatScheduleLine(const CalendarEvent& e, const CalendarNow& now,
                                   char* buf, size_t buf_size);
    // 卡片块文本：接下来 count 条（升序、滤过期）以 \n 连接；无可显示条目 →
    // "暂无日程"。legacy MEMO 区（工单 10 处置：改读日程存储）唯一数据源。
    static std::string FormatScheduleBlock(const std::vector<CalendarEvent>& events,
                                           const CalendarNow& now, size_t count);

    // ---- 参数解析/校验（MCP self.calendar.* / 串口 cal / Web 配置页共用） ----
    // 严格 "YYYY-MM-DD"，合法民用日（含闰年规则），且在农历引擎覆盖 1901..2099 内。
    static bool ParseDate(const char* s, int* year, int* month, int* day);
    // 空串 → 全天（hour=minute=-1，返回 true）；严格 "HH:MM" 24 小时制。
    static bool ParseTime(const char* s, int* hour, int* minute);
    // 内容非空且 <= kMaxContentBytes 字节。
    static bool ValidateContent(const char* s);
};

}  // namespace rlcd_ui

#endif  // RLCD_UI_APPS_CALENDAR_MODEL_H
