// 月历 App 纯逻辑模型实现（工单 10）。契约与决策见 calendar_model.h 头注释。
#include "ui/apps/calendar_model.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "lunar/lunar_calendar.h"

namespace rlcd_ui {
namespace {

// days from civil（Howard Hinnant 算法）：公历日期 → 距 1970-01-01 的天数。
// 纯整数运算，不依赖时区/mktime，跨平台确定性（宿主测试与设备一致）。
int64_t DaysFromCivil(int y, unsigned m, unsigned d) {
    y -= m <= 2;
    const int era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);            // [0, 399]
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;  // [0, 365]
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;           // [0, 146096]
    return era * 146097LL + static_cast<int64_t>(doe) - 719468LL;
}

// 星期 0=周日..6=周六
int WeekdaySundayFirst(int y, int m, int d) {
    const int64_t z = DaysFromCivil(y, static_cast<unsigned>(m), static_cast<unsigned>(d));
    return static_cast<int>((z + 4) % 7 + 7) % 7;
}

// 民用日期 → 天数（非法月份防御：month 夹到 1..12 再算，仅用于比较）
int64_t DaysOf(int y, int m, int d) {
    if (m < 1) m = 1;
    if (m > 12) m = 12;
    if (d < 1) d = 1;
    return DaysFromCivil(y, static_cast<unsigned>(m), static_cast<unsigned>(d));
}

}  // namespace

CalendarNow CalendarNow::FromTm(const struct tm& t) {
    CalendarNow now;
    now.year = t.tm_year + 1900;
    now.month = t.tm_mon + 1;
    now.day = t.tm_mday;
    now.hour = t.tm_hour;
    now.minute = t.tm_min;
    return now;
}

bool CalendarModel::IsLeapYear(int year) {
    return (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
}

int CalendarModel::DaysInMonth(int year, int month) {
    static const int kDays[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (month < 1 || month > 12) {
        return 0;
    }
    if (month == 2 && IsLeapYear(year)) {
        return 29;
    }
    return kDays[month - 1];
}

int CalendarModel::LeadingBlanks(int year, int month) {
    if (DaysInMonth(year, month) == 0) {
        return 0;
    }
    // 周一起始：周日=6，周一=0 .. 周六=5
    const int sunday_first = WeekdaySundayFirst(year, month, 1);
    return (sunday_first + 6) % 7;
}

int CalendarModel::RowCount(int year, int month) {
    const int days = DaysInMonth(year, month);
    if (days == 0) {
        return 0;
    }
    const int used = LeadingBlanks(year, month) + days;
    return (used + kCols - 1) / kCols;
}

int CalendarModel::WeekdayMondayFirst(int year, int month, int day) {
    if (day < 1 || day > DaysInMonth(year, month)) {
        return -1;
    }
    const int sunday_first = WeekdaySundayFirst(year, month, day);
    return (sunday_first + 6) % 7;
}

bool CalendarModel::HasEventOn(const std::vector<CalendarEvent>& events,
                               int year, int month, int day) {
    for (const auto& e : events) {
        if (e.year == year && e.month == month && e.day == day) {
            return true;
        }
    }
    return false;
}

void CalendarModel::BuildMonth(int year, int month, const CalendarNow& today,
                               const std::vector<CalendarEvent>& events,
                               CalendarDayCell* cells) {
    if (cells == nullptr) {
        return;
    }
    for (int i = 0; i < kMaxCells; ++i) {
        cells[i] = CalendarDayCell{};  // 值初始化清空（含 label）
    }
    const int days = DaysInMonth(year, month);
    if (days == 0) {
        return;  // 非法月份：全部空位
    }
    const int leading = LeadingBlanks(year, month);
    for (int i = 0; i < kMaxCells; ++i) {
        const int day = i - leading + 1;
        if (day < 1 || day > days) {
            continue;  // 空位（memset 已清零）
        }
        CalendarDayCell& cell = cells[i];
        cell.day = day;
        cell.in_month = true;
        cell.is_today = (today.year == year && today.month == month && today.day == day);
        cell.has_event = HasEventOn(events, year, month, day);
        // 农历/节气标签（09 引擎自带优先级；超出 1901..2099 返回 false → 留空）
        LunarCalendar::DisplayLabel(year, month, day, cell.label, sizeof(cell.label));
    }
}

int64_t CalendarModel::ToDays(const CalendarNow& n) {
    return DaysOf(n.year, n.month, n.day);
}

int64_t CalendarModel::ToMinutes(const CalendarNow& n) {
    return DaysOf(n.year, n.month, n.day) * 1440 + n.hour * 60 + n.minute;
}

bool CalendarModel::EventLess(const CalendarEvent& a, const CalendarEvent& b) {
    if (a.year != b.year) return a.year < b.year;
    if (a.month != b.month) return a.month < b.month;
    if (a.day != b.day) return a.day < b.day;
    const int ah = a.hour < 0 ? 24 : a.hour;  // 全天条目排当天末尾（List() 契约）
    const int bh = b.hour < 0 ? 24 : b.hour;
    if (ah != bh) return ah < bh;
    const int am = a.minute < 0 ? 0 : a.minute;
    const int bm = b.minute < 0 ? 0 : b.minute;
    return am < bm;
}

void CalendarModel::SortEvents(std::vector<CalendarEvent>* events) {
    if (events == nullptr) {
        return;
    }
    std::stable_sort(events->begin(), events->end(), EventLess);
}

bool CalendarModel::IsUpcoming(const CalendarEvent& e, const CalendarNow& now) {
    if (e.hour < 0) {
        // 全天条目：当天内持续可见（日期 >= 今天），次日起消失
        return DaysOf(e.year, e.month, e.day) >= DaysOf(now.year, now.month, now.day);
    }
    // 定时条目：起始分钟 >= 现在分钟（起始当分钟仍算"接下来"，与提醒触发窗一致）
    const int64_t start = DaysOf(e.year, e.month, e.day) * 1440 + e.hour * 60 + e.minute;
    const int64_t cur = DaysOf(now.year, now.month, now.day) * 1440 + now.hour * 60 + now.minute;
    return start >= cur;
}

std::vector<size_t> CalendarModel::UpcomingIndices(
    const std::vector<CalendarEvent>& events, const CalendarNow& now, size_t count) {
    std::vector<size_t> out;
    for (size_t i = 0; i < events.size() && out.size() < count; ++i) {
        if (IsUpcoming(events[i], now)) {
            out.push_back(i);
        }
    }
    return out;
}

bool CalendarModel::IsImminent(const CalendarEvent& e, const CalendarNow& now) {
    if (e.hour < 0) {
        return false;  // 全天条目无起始时刻，永不反白
    }
    const int64_t start = DaysOf(e.year, e.month, e.day) * 1440 + e.hour * 60 + e.minute;
    const int64_t cur = DaysOf(now.year, now.month, now.day) * 1440 + now.hour * 60 + now.minute;
    const int64_t diff = start - cur;
    return diff >= 0 && diff < kImminentMinutes;
}

bool CalendarModel::IsDue(const CalendarEvent& e, const CalendarNow& now) {
    return e.hour >= 0 && e.year == now.year && e.month == now.month &&
           e.day == now.day && e.hour == now.hour && e.minute == now.minute;
}

// ---- 行格式化 ----

namespace {

// 时间片段："HH:MM"（定时）/ "全天"（hour < 0）。缓冲区按 int 最坏位数取
//（设备 gcc -Werror=format-truncation 的 VRP 上界；实际值域由解析层保证）
void AppendTimeOfDay(const CalendarEvent& e, std::string* out) {
    char t[24];
    if (e.hour < 0) {
        *out += "全天";
    } else {
        std::snprintf(t, sizeof(t), "%02d:%02d", e.hour, e.minute < 0 ? 0 : e.minute);
        *out += t;
    }
}

int64_t DayDiff(const CalendarEvent& e, const CalendarNow& now) {
    return DaysOf(e.year, e.month, e.day) - DaysOf(now.year, now.month, now.day);
}

// snprintf 全文写入成功才返回 true（截断 → false，调用方保留旧文本，
// 不会把半截 UTF-8 字符写上屏）
bool WriteAll(char* buf, size_t buf_size, const std::string& text) {
    if (buf == nullptr || buf_size == 0) {
        return false;
    }
    if (text.size() + 1 > buf_size) {
        return false;
    }
    std::memcpy(buf, text.c_str(), text.size() + 1);
    return true;
}

}  // namespace

bool CalendarModel::FormatEventLine(const CalendarEvent& e, const CalendarNow& now,
                                    char* buf, size_t buf_size) {
    std::string line;
    const int64_t diff = DayDiff(e, now);
    if (diff == 0) {
        line += "今天";
    } else if (diff == 1) {
        line += "明天";
    } else if (e.year == now.year) {
        char d[24];
        std::snprintf(d, sizeof(d), "%02d-%02d", e.month, e.day);
        line += d;
    } else {
        char d[40];
        std::snprintf(d, sizeof(d), "%04d-%02d-%02d", e.year, e.month, e.day);
        line += d;
    }
    line += " ";
    AppendTimeOfDay(e, &line);
    line += " ";
    line += e.content;
    return WriteAll(buf, buf_size, line);
}

bool CalendarModel::FormatScheduleLine(const CalendarEvent& e, const CalendarNow& now,
                                       char* buf, size_t buf_size) {
    std::string line;
    const int64_t diff = DayDiff(e, now);
    bool absolute = false;
    if (diff == 0) {
        line += "今";
    } else if (diff == 1) {
        line += "明";
    } else {
        char d[24];
        std::snprintf(d, sizeof(d), "%d/%d", e.month, e.day);
        line += d;
        absolute = true;
    }
    // 绝对日期 + HH:MM 之间补一个空格（"12/714:30" 数字连排不可读）；全天不需要
    if (absolute && e.hour >= 0) {
        line += " ";
    }
    AppendTimeOfDay(e, &line);
    line += e.content;
    return WriteAll(buf, buf_size, line);
}

std::string CalendarModel::FormatScheduleBlock(const std::vector<CalendarEvent>& events,
                                               const CalendarNow& now, size_t count) {
    const std::vector<size_t> idx = UpcomingIndices(events, now, count);
    if (idx.empty()) {
        return "暂无日程";
    }
    std::string out;
    char buf[96];
    for (size_t i : idx) {
        if (!out.empty()) {
            out += "\n";
        }
        if (FormatScheduleLine(events[i], now, buf, sizeof(buf))) {
            out += buf;
        }
    }
    return out;
}

// ---- 参数解析/校验 ----

bool CalendarModel::ParseDate(const char* s, int* year, int* month, int* day) {
    if (s == nullptr || year == nullptr || month == nullptr || day == nullptr) {
        return false;
    }
    if (std::strlen(s) != 10 || s[4] != '-' || s[7] != '-') {
        return false;
    }
    for (int i = 0; i < 10; ++i) {
        if (i == 4 || i == 7) continue;
        if (s[i] < '0' || s[i] > '9') return false;
    }
    const int y = (s[0] - '0') * 1000 + (s[1] - '0') * 100 + (s[2] - '0') * 10 + (s[3] - '0');
    const int m = (s[5] - '0') * 10 + (s[6] - '0');
    const int d = (s[8] - '0') * 10 + (s[9] - '0');
    if (y < LunarCalendar::kMinSolarYear || y > LunarCalendar::kMaxSolarYear) {
        return false;  // 农历引擎覆盖范围（1901..2099），界外日期无法出标签
    }
    if (m < 1 || m > 12 || d < 1 || d > DaysInMonth(y, m)) {
        return false;
    }
    *year = y;
    *month = m;
    *day = d;
    return true;
}

bool CalendarModel::ParseTime(const char* s, int* hour, int* minute) {
    if (hour == nullptr || minute == nullptr) {
        return false;
    }
    if (s == nullptr || s[0] == '\0') {
        *hour = -1;
        *minute = -1;  // 空串 = 全天条目
        return true;
    }
    if (std::strlen(s) != 5 || s[2] != ':') {
        return false;
    }
    for (int i : {0, 1, 3, 4}) {
        if (s[i] < '0' || s[i] > '9') return false;
    }
    const int hh = (s[0] - '0') * 10 + (s[1] - '0');
    const int mi = (s[3] - '0') * 10 + (s[4] - '0');
    if (hh > 23 || mi > 59) {
        return false;
    }
    *hour = hh;
    *minute = mi;
    return true;
}

bool CalendarModel::ValidateContent(const char* s) {
    if (s == nullptr || s[0] == '\0') {
        return false;
    }
    return std::strlen(s) <= kMaxContentBytes;
}

}  // namespace rlcd_ui
