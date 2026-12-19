// 日视图纯逻辑模型实现（工单 41）。契约与决策见 dayview_model.h 头注释。
// 时间→像素映射 / 滚动窗 / 车道分配 / 日期步进全部纯整数运算，与月历模型
// 同一确定性纪律（不依赖 mktime/时区，宿主与设备结果逐位一致）。
#include "ui/apps/dayview_model.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace rlcd_ui {
namespace {

// days-from-civil 逆变换（Howard Hinnant 算法，与 calendar_model.cc 的
// DaysFromCivil 互逆）：距 1970-01-01 的天数 → 公历日期。纯整数运算。
void CivilFromDays(int64_t z, int* year, int* month, int* day) {
    z += 719468;
    const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = static_cast<unsigned>(z - era * 146097);           // [0, 146096]
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;  // [0, 399]
    const int64_t y = static_cast<int64_t>(yoe) + era * 400;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);            // [0, 365]
    const unsigned mp = (5 * doy + 2) / 153;                                 // [0, 11]
    const unsigned d = doy - (153 * mp + 2) / 5 + 1;                         // [1, 31]
    const unsigned m = mp < 10 ? mp + 3 : mp - 9;                            // [1, 12]
    *year = static_cast<int>(y + (m <= 2 ? 1 : 0));
    *month = static_cast<int>(m);
    *day = static_cast<int>(d);
}

// 定时条目的当日起始分钟（hour/minute 已由 ParseTime 校验值域；防御夹取）
int StartMinuteOf(const CalendarEvent& e) {
    const int h = e.hour < 0 ? 0 : (e.hour > 23 ? 23 : e.hour);
    const int mi = e.minute < 0 ? 0 : (e.minute > 59 ? 59 : e.minute);
    return h * 60 + mi;
}

// 月历模型同款：snprintf 全文写入成功才返回 true（截断 → false，调用方兜底，
// 不会把半截 UTF-8 字符写上屏）
bool WriteAll(char* buf, size_t buf_size, const char* text) {
    if (buf == nullptr || buf_size == 0) {
        return false;
    }
    const size_t len = std::strlen(text);
    if (len + 1 > buf_size) {
        return false;
    }
    std::memcpy(buf, text, len + 1);
    return true;
}

}  // namespace

int DayViewModel::MinuteToContentY(int minute) {
    // kHourH=40 → y = minute * 40 / 60 = minute * 2 / 3（整数截断，确定性）
    return minute * kHourH / 60;
}

int DayViewModel::WindowMinutes(int viewport_h) {
    if (viewport_h <= 0) {
        return 0;
    }
    return viewport_h * 60 / kHourH;
}

int DayViewModel::MaxScroll(int viewport_h) {
    if (viewport_h <= 0) {
        return 0;  // 退化视口：无处可滚（防御；页面视口恒为三档正几何）
    }
    const int window = WindowMinutes(viewport_h);
    if (window >= kDayMinutes) {
        return 0;
    }
    return kDayMinutes - window;
}

int DayViewModel::ClampScroll(int scroll_min, int viewport_h) {
    const int max_scroll = MaxScroll(viewport_h);
    if (scroll_min < 0) {
        return 0;
    }
    return scroll_min > max_scroll ? max_scroll : scroll_min;
}

int DayViewModel::NextScroll(int scroll_min, int viewport_h) {
    const int max_scroll = MaxScroll(viewport_h);
    const int clamped = ClampScroll(scroll_min, viewport_h);
    const int next = clamped + kScrollStepMin;
    return next > max_scroll ? 0 : next;  // 触底回绕（单向循环可达全日）
}

int DayViewModel::DefaultAnchor(const DayLayout& layout, bool is_today,
                                const CalendarNow& now, int viewport_h) {
    int anchor;
    if (is_today) {
        // 今天：now 落在可视窗中部（上留 window/2 上下文，Outlook 同款）
        anchor = now.hour * 60 + now.minute - WindowMinutes(viewport_h) / 2;
    } else if (!layout.blocks.empty()) {
        // 他日有定时日程：首条前 1 小时起（blocks 升序）
        anchor = layout.blocks.front().start_min - 60;
    } else {
        anchor = kDefaultAnchorMin;  // 他日无日程：6:00（工单建议可视窗起点）
    }
    return ClampScroll(anchor, viewport_h);
}

void DayViewModel::BuildDayLayout(const std::vector<CalendarEvent>& events,
                                  int year, int month, int day,
                                  const CalendarNow& now, DayLayout* out) {
    if (out == nullptr) {
        return;
    }
    out->allday.clear();
    out->blocks.clear();

    // 1. 过滤当日条目（events 为 List() 升序：定时按起始升序、全天排当天末尾；
    //    两段的相对序都保留）
    for (size_t i = 0; i < events.size(); ++i) {
        const CalendarEvent& e = events[i];
        if (e.year != year || e.month != month || e.day != day) {
            continue;
        }
        if (e.hour < 0) {
            out->allday.push_back(i);  // 全天区（独立呈现，永不反白——IsImminent 语义）
            continue;
        }
        DayBlock b;
        b.event_index = i;
        b.start_min = StartMinuteOf(e);
        b.y = MinuteToContentY(b.start_min);
        // 块高 = 默认 30 分钟；日末（23:40 后）裁剪到内容底，不越 960px
        b.h = std::min(kBlockH, kContentH - b.y);
        b.imminent = CalendarModel::IsImminent(e, now);  // 复用月历时间窗纯函数
        out->blocks.push_back(b);
    }

    // 2. 重叠簇分道（Outlook 并排语义）：簇 = 传递重叠的块集合；簇内贪心
    //    最左可用道（道内上一块的结束 <= 当前开始即可复用）；簇收口时把
    //    簇内最大道数写回该簇全部块的 lanes（同簇等宽均分）。
    //    块区间 = [start, start + kBlockMinutes)，末端夹到当日 1440。
    if (out->blocks.empty()) {
        return;
    }
    const size_t n = out->blocks.size();
    std::vector<int> lane_end;      // 各道最近一块的结束分钟
    std::vector<size_t> cluster;    // 当前簇的块下标
    int cluster_end = -1;           // 当前簇的传递结束边界
    int cluster_lanes = 0;          // 当前簇已用道数

    auto flush_cluster = [&]() {
        for (size_t idx : cluster) {
            out->blocks[idx].lanes = cluster_lanes;
        }
        cluster.clear();
        cluster_end = -1;
        cluster_lanes = 0;
        lane_end.clear();
    };

    for (size_t i = 0; i < n; ++i) {
        DayBlock& b = out->blocks[i];
        const int start = b.start_min;
        const int end = std::min(start + kBlockMinutes, kDayMinutes);
        // blocks 按 start 升序（List() 契约）：start >= 簇边界 → 簇收口
        if (cluster_end >= 0 && start >= cluster_end) {
            flush_cluster();
        }
        // 贪心最左可用道
        int lane = 0;
        while (lane < static_cast<int>(lane_end.size()) && lane_end[lane] > start) {
            ++lane;
        }
        if (lane < static_cast<int>(lane_end.size())) {
            lane_end[lane] = end;
        } else {
            lane_end.push_back(end);
        }
        b.lane = lane;
        cluster.push_back(i);
        cluster_end = cluster_end < 0 ? end : std::max(cluster_end, end);
        cluster_lanes = std::max(cluster_lanes, lane + 1);
    }
    flush_cluster();

    // 3. 车道数封顶（极密重叠时块宽保底可读；lane 超界块并到末道）
    for (DayBlock& b : out->blocks) {
        if (b.lanes > kLaneMax) {
            b.lanes = kLaneMax;
        }
        if (b.lane >= b.lanes) {
            b.lane = b.lanes - 1;
        }
    }
}

void DayViewModel::LaneGeometry(int lane, int lanes, int* x, int* w) {
    if (x == nullptr || w == nullptr) {
        return;
    }
    int n = lanes < 1 ? 1 : (lanes > kLaneMax ? kLaneMax : lanes);
    int i = lane < 0 ? 0 : (lane >= n ? n - 1 : lane);
    const int col_w = kLaneAreaW / n;
    *x = kLaneX0 + i * col_w;
    *w = col_w - 4;  // 块间 4px 隙（1-bit 屏上并排块的分界）
    if (*w < 8) {
        *w = 8;  // 保底可读宽（防御；kLaneMax=4 时实际最小 83px）
    }
}

void DayViewModel::ShiftDate(int* year, int* month, int* day, int delta_days) {
    if (year == nullptr || month == nullptr || day == nullptr) {
        return;
    }
    CalendarNow anchor{};
    anchor.year = *year;
    anchor.month = *month;
    anchor.day = *day;
    const int64_t days = CalendarModel::ToDays(anchor) + delta_days;
    CivilFromDays(days, year, month, day);
}

bool DayViewModel::FormatTitle(int year, int month, int day, bool is_today,
                               char* buf, size_t buf_size) {
    static const char* const kWeekCn[7] = {"周一", "周二", "周三", "周四",
                                           "周五", "周六", "周日"};
    char line[64];
    const int wd = CalendarModel::WeekdayMondayFirst(year, month, day);
    // 恒带年份（跨年夜 12-31 → 01-01 步进无歧义；16px 字体下含"今天"前缀
    // 约 200px < 标题区 240px）
    if (is_today) {
        if (wd >= 0 && wd < 7) {
            std::snprintf(line, sizeof(line), "今天 %d年%d月%d日 %s",
                          year, month, day, kWeekCn[wd]);
        } else {
            std::snprintf(line, sizeof(line), "今天 %d年%d月%d日", year, month, day);
        }
    } else {
        if (wd >= 0 && wd < 7) {
            std::snprintf(line, sizeof(line), "%d年%d月%d日 %s",
                          year, month, day, kWeekCn[wd]);
        } else {
            std::snprintf(line, sizeof(line), "%d年%d月%d日", year, month, day);
        }
    }
    return WriteAll(buf, buf_size, line);
}

bool DayViewModel::FormatBlockLine(const CalendarEvent& e, char* buf, size_t buf_size) {
    char line[96];
    // 内容上限 48 字节 + "HH:MM " 前缀 6 字节，line[96] 必然全文写入
    std::snprintf(line, sizeof(line), "%02d:%02d %s",
                  e.hour < 0 ? 0 : e.hour, e.minute < 0 ? 0 : e.minute,
                  e.content.c_str());
    return WriteAll(buf, buf_size, line);
}

bool DayViewModel::FormatAllDayLine(const CalendarEvent& e, char* buf, size_t buf_size) {
    char line[96];
    std::snprintf(line, sizeof(line), "全天 %s", e.content.c_str());
    return WriteAll(buf, buf_size, line);
}

bool DayViewModel::FormatAllDayOverflow(size_t hidden, char* buf, size_t buf_size) {
    char line[48];
    std::snprintf(line, sizeof(line), "全天 还有 %u 条", static_cast<unsigned>(hidden));
    return WriteAll(buf, buf_size, line);
}

}  // namespace rlcd_ui
