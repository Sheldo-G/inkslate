// 日程域命令实现（工单 34 自 control_plane.cc 原样搬移：处理函数/回执文案/
// MCP 工具描述/日志格式串逐字节不变；仅全局指针改为 control_context 访问器）。
#include "ui/host/control/calendar_commands.h"

#include <esp_log.h>

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <string>
#include <vector>

#include "custom_lcd_display.h"  // NotifyUserActivity
#include "mcp_server.h"          // McpServer::AddTool / PropertyList
#include "ui/apps/calendar_model.h"
#include "ui/apps/calendar_page.h"
#include "ui/apps/dayview_page.h"  // 工单 41：日程变更同步失效日视图缓存
#include "ui/framework/page.h"
#include "ui/framework/page_registry.h"
#include "ui/framework/ui_router.h"
#include "ui/host/control/command_registry.h"
#include "ui/host/control/control_context.h"
#include "ui/host/device_services.h"  // DeviceCalendar

#define TAG "ControlPlane"

namespace rlcd_ui {
namespace host {
namespace control {
namespace {

// ---------- 日程（工单 10）：MCP self.calendar.* 与串口 cal 共用同一组处理函数 ----------
//
// 校验/解析全部走 CalendarModel（与月历页/设备存储同一契约实现，spec 用户故事 43）。
// 存储 = DeviceCalendar()（NvsCalendarStore：ns "calendar"，含旧 memo 一次性迁移）。
// 变更后 NotifyCalendarChanged：框架月历页经 PostTask 即时失效缓存
// （与 menuview 同款投递模式，不等分钟 tick）。
// 线程：MCP 回调在协议接收线程、串口在 ui_console 任务——store 自带互斥锁，
// 刷屏走 DisplayLockGuard / UiRouter 投递，均线程安全。

// 设备当前时间锚点（AI 换算"明天/下周五"→ 绝对日期的前提；list 响应必带）
std::string CalendarNowText() {
    struct tm t;
    const time_t now = std::time(nullptr);
    localtime_r(&now, &t);
    const rlcd_ui::CalendarNow cn = rlcd_ui::CalendarNow::FromTm(t);
    static const char* kWeekCn[] = {"日", "一", "二", "三", "四", "五", "六"};
    char buf[96];  // 按 int 最坏位数预留（设备 gcc -Werror=format-truncation）
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d 周%s",
                  cn.year, cn.month, cn.day, cn.hour, cn.minute,
                  kWeekCn[t.tm_wday % 7]);
    return buf;
}

rlcd_ui::CalendarNow CalendarNowLocal() {
    struct tm t;
    const time_t now = std::time(nullptr);
    localtime_r(&now, &t);
    return rlcd_ui::CalendarNow::FromTm(t);
}

void NotifyCalendarChanged() {
    if (Display() != nullptr) {
        Display()->NotifyUserActivity();
    }
    // 框架月历页 + 日视图页（工单 41）：投递 UI 线程立即失效事件缓存
    //（未激活/未 Build 时仅置脏标志；与 menuview 同款投递模式）
    if (Router() != nullptr && Registry() != nullptr) {
        rlcd_ui::Page* page = Registry()->Find(rlcd_ui::CalendarPage::kPageId);
        if (page != nullptr) {
            auto* cal = static_cast<rlcd_ui::CalendarPage*>(page);
            Router()->PostTask([cal] { cal->InvalidateEvents(); });
        }
        rlcd_ui::Page* day_page = Registry()->Find(rlcd_ui::DayViewPage::kPageId);
        if (day_page != nullptr) {
            auto* dayview = static_cast<rlcd_ui::DayViewPage*>(day_page);
            Router()->PostTask([dayview] { dayview->InvalidateEvents(); });
        }
    }
}

std::string HandleCalendarAdd(const std::string& date, const std::string& time_str,
                              const std::string& content) {
    int y = 0, m = 0, d = 0, hh = -1, mi = -1;
    if (!rlcd_ui::CalendarModel::ParseDate(date.c_str(), &y, &m, &d)) {
        return "日期格式无效：需要 YYYY-MM-DD（如 2026-12-05，范围 1901..2099）。"
               "相对日期（明天/下周五）请先换算成绝对日期；设备当前时间：" + CalendarNowText();
    }
    if (!rlcd_ui::CalendarModel::ParseTime(time_str.c_str(), &hh, &mi)) {
        return "时间格式无效：需要 HH:MM（24小时制，如 15:00）或留空（全天日程）；"
               "不要传“下午三点”这类自然语言";
    }
    if (!rlcd_ui::CalendarModel::ValidateContent(content.c_str())) {
        return std::string("内容无效：需非空且不超过 48 字节（约 16 个汉字）");
    }
    rlcd_ui::CalendarEvent e;
    e.year = y; e.month = m; e.day = d;
    e.hour = hh; e.minute = mi;
    e.content = content;
    if (!rlcd_ui::host::DeviceCalendar()->Add(e)) {
        return std::string("添加失败：日程已满（最多 20 条），请先删除一些（cal list 查看）");
    }
    NotifyCalendarChanged();
    char line[96];
    if (!rlcd_ui::CalendarModel::FormatEventLine(e, CalendarNowLocal(), line, sizeof(line))) {
        line[0] = '\0';
    }
    const size_t total = rlcd_ui::host::DeviceCalendar()->List().size();
    return std::string("已添加日程：") + line + "（当前共 " + std::to_string(total) + " 条）";
}

std::string HandleCalendarList() {
    const std::vector<rlcd_ui::CalendarEvent> events = rlcd_ui::host::DeviceCalendar()->List();
    std::string out = "设备当前时间：" + CalendarNowText() + "\n";
    if (events.empty()) {
        return out + "暂无日程";
    }
    out += "日程列表（共 " + std::to_string(events.size()) + " 条，按时间升序）：\n";
    const rlcd_ui::CalendarNow now = CalendarNowLocal();
    char line[96];
    for (size_t i = 0; i < events.size(); ++i) {
        if (rlcd_ui::CalendarModel::FormatEventLine(events[i], now, line, sizeof(line))) {
            out += std::to_string(i + 1) + ". " + line + "\n";
        }
    }
    out += "（remove/rm 的序号即以上 1 起始编号）";
    return out;
}

std::string HandleCalendarRemove(const std::string& arg) {
    const int idx = std::atoi(TrimLower(arg).c_str());
    if (idx < 1) {
        return "用法: cal rm <序号>（1 起始；先 cal list 查看编号）";
    }
    const std::vector<rlcd_ui::CalendarEvent> events = rlcd_ui::host::DeviceCalendar()->List();
    if (static_cast<size_t>(idx) > events.size()) {
        return "序号无效：当前共 " + std::to_string(events.size()) + " 条日程（cal list 查看）";
    }
    const std::string removed = events[static_cast<size_t>(idx - 1)].content;
    if (!rlcd_ui::host::DeviceCalendar()->RemoveAt(static_cast<size_t>(idx - 1))) {
        return "删除失败，请重试";
    }
    NotifyCalendarChanged();
    return "已删除日程: " + removed;
}

std::string HandleCalendarClear() {
    rlcd_ui::host::DeviceCalendar()->Clear();
    NotifyCalendarChanged();
    return "已清空全部日程";
}

// 串口 `cal` 子命令分发（raw_arg 保留原始大小写：日程内容不走 TrimLower）
std::string HandleCal(const std::string& raw_arg) {
    const size_t space = raw_arg.find(' ');
    const std::string sub =
        TrimLower(space == std::string::npos ? raw_arg : raw_arg.substr(0, space));
    std::string rest = (space == std::string::npos) ? "" : raw_arg.substr(space + 1);
    // rest 去首尾空白（内容尾部空白保留无意义，一并去掉）
    rest = TrimArg(rest);

    if (sub.empty() || sub == "list" || sub == "ls") {
        return HandleCalendarList();
    }
    if (sub == "clear") {
        return HandleCalendarClear();
    }
    if (sub == "rm" || sub == "remove") {
        return HandleCalendarRemove(rest);
    }
    if (sub == "add") {
        // add <YYYY-MM-DD> [HH:MM] <内容...>：第 2 个 token 含 ':' 视为时间，否则全天
        std::vector<std::string> tokens;
        size_t start = 0;
        while (start < rest.size()) {
            size_t sp = rest.find(' ', start);
            if (sp == std::string::npos) sp = rest.size();
            if (sp > start) tokens.push_back(rest.substr(start, sp - start));
            start = sp + 1;
        }
        if (tokens.empty()) {
            return "用法: cal add <YYYY-MM-DD> [HH:MM] <内容>";
        }
        const std::string date = tokens[0];
        size_t content_from = 1;
        std::string time_str;
        if (tokens.size() >= 2 && tokens[1].find(':') != std::string::npos) {
            time_str = tokens[1];
            content_from = 2;
        }
        std::string content;
        for (size_t i = content_from; i < tokens.size(); ++i) {
            if (!content.empty()) content += " ";
            content += tokens[i];
        }
        return HandleCalendarAdd(date, time_str, content);
    }
    return "未知 cal 子命令：'" + sub +
           "'。用法: cal add <YYYY-MM-DD> [HH:MM] <内容> | cal list | cal rm <序号> | cal clear";
}

// help 片段（与拆分前 HelpText 对应段逐字节一致）
const char* CalendarHelpFragment() {
    return " | cal add <YYYY-MM-DD> [HH:MM] <内容> / cal list / cal rm <序号> / cal clear"
           "（日程；add 不带时间参数=全天条目）";
}

}  // namespace

void RegisterCalendarCommands() {
    RegisterCommand("cal", HandleCal, true);        // 日程内容保留原始大小写
    RegisterCommand("calendar", HandleCal, true);
    RegisterHelpFragment(CalendarHelpFragment());
}

void RegisterCalendarMcpTools() {
    auto& mcp_server = McpServer::GetInstance();

    // ===== 日程（工单 10）：替代已移除的 self.memo.*（不做兼容层，spec 决策） =====
    // 描述里写死格式契约与换算责任（spec 用户故事 14/16：AI 必须拿到绝对日期格式，
    // 相对日期由 AI 先经 list 响应头的设备当前时间换算）。
    mcp_server.AddTool("self.calendar.add",
        "Add a calendar event / reminder with a FULL DATE and optional time. Persisted in "
        "device NVS; shown on the calendar app and the schedule card; timed events trigger an "
        "on-device alert at the exact minute (events are NOT deleted after alerting - they are "
        "persistent schedule data).\n"
        "Use when user says: '提醒我明天下午三点开会', '记个日程', '周五上午九点看牙医', "
        "'remind me to ...'.\n"
        "Args:\n"
        "  `date`: REQUIRED absolute date 'YYYY-MM-DD' (range 1901..2099). Convert relative "
        "words ('明天'/'下周五') to an absolute date yourself; if you don't know the device's "
        "current date, call self.calendar.list first (its header shows device date/time).\n"
        "  `time`: 'HH:MM' 24-hour format (e.g. '15:00') for a timed reminder, or empty string "
        "'' for an all-day event. NEVER pass natural language like '下午三点' or '5分钟后'.\n"
        "  `content`: short text, <= 48 bytes (~16 Chinese chars).\n"
        "Examples (device now 2026-12-05 14:00 周六):\n"
        "  '提醒我明天下午三点开会' -> self.calendar.add(date='2026-12-06', time='15:00', content='开会')\n"
        "  '记住周五买牛奶' -> self.calendar.add(date='2026-12-11', time='', content='买牛奶')",
        PropertyList({
            Property("date", kPropertyTypeString),
            Property("time", kPropertyTypeString, std::string("")),
            Property("content", kPropertyTypeString),
        }),
        [](const PropertyList& properties) -> ReturnValue {
            std::string date, time_str, content;
            try { date = properties["date"].value<std::string>(); } catch (...) { date = ""; }
            try { time_str = properties["time"].value<std::string>(); } catch (...) {
                time_str = "";
            }
            try { content = properties["content"].value<std::string>(); } catch (...) {
                content = "";
            }
            std::string result = HandleCalendarAdd(date, time_str, content);
            ESP_LOGI(TAG, "MCP self.calendar.add('%s','%s','%s') -> %s",
                      date.c_str(), time_str.c_str(), content.c_str(), result.c_str());
            return result;
        });

    mcp_server.AddTool("self.calendar.list",
        "List all calendar events, sorted by date+time, with 1-based indexes for "
        "self.calendar.remove. The response header shows the device's CURRENT date/time - "
        "call this first whenever you need the current date to convert relative expressions "
        "for self.calendar.add.\n"
        "Use when user asks: '我有什么日程', '看看日历', '接下来有什么安排', "
        "'what's on my schedule'.",
        PropertyList(),
        [](const PropertyList&) -> ReturnValue {
            std::string result = HandleCalendarList();
            ESP_LOGI(TAG, "MCP self.calendar.list -> %zu chars", result.size());
            return result;
        });

    mcp_server.AddTool("self.calendar.remove",
        "Remove ONE calendar event by its 1-based index from the self.calendar.list output.\n"
        "Use when user says: '删掉第一条日程', '取消明天的会议'. Call self.calendar.list "
        "first to find the right index.\n"
        "Args:\n"
        "  `index`: 1-based position in the list output (integer, 1..20).",
        PropertyList({
            Property("index", kPropertyTypeInteger, 1, 20),
        }),
        [](const PropertyList& properties) -> ReturnValue {
            int index = 0;
            try { index = properties["index"].value<int>(); } catch (...) { index = 0; }
            std::string result = HandleCalendarRemove(std::to_string(index));
            ESP_LOGI(TAG, "MCP self.calendar.remove(%d) -> %s", index, result.c_str());
            return result;
        });

    mcp_server.AddTool("self.calendar.clear",
        "Clear ALL calendar events (cannot be undone).\n"
        "Use when user says: '清空日程', '删掉所有日程', 'clear my calendar'.",
        PropertyList(),
        [](const PropertyList&) -> ReturnValue {
            std::string result = HandleCalendarClear();
            ESP_LOGI(TAG, "MCP self.calendar.clear -> %s", result.c_str());
            return result;
        });
}

}  // namespace control
}  // namespace host
}  // namespace rlcd_ui
