// 天气域命令实现（工单 34 自 control_plane.cc 原样搬移：处理函数/回执文案/
// MCP 工具描述/日志格式串逐字节不变；仅全局指针改为 control_context 访问器）。
#include "ui/host/control/weather_commands.h"

#include <esp_log.h>

#include <string>

#include "custom_lcd_display.h"  // NotifyUserActivity
#include "mcp_server.h"          // McpServer::AddTool / PropertyList
#include "ui/apps/weather_model.h"  // WeatherCityOr（串口 weather 查询/引导文案）
#include "ui/apps/webcfg_model.h"   // WebConfigModel（文本 key 契约读写）
#include "ui/host/control/command_registry.h"
#include "ui/host/control/control_context.h"
#include "ui/host/device_services.h"  // DeviceSettings / DeviceWeather
#include "ui/host/qweather_client.h"  // QWeatherClient（天气 MCP 工具/串口命令数据源）

#define TAG "ControlPlane"

namespace rlcd_ui {
namespace host {
namespace control {
namespace {

// ---------- 天气（工单 12）：MCP self.weather.* 与串口 weather 共用分发 ----------
//
// 数据源 = QWeatherClient（WeatherProvider 真机绑定，后台 30 分钟周期 + 手动
// 触发）。城市/Key/Host 写入走 WebConfigModel 文本 key 契约（ns="ui"，
// weather.city / weather.api_key / weather.api_host），与 Web 配置页同一批
// NVS key——三通道（语音/串口/Web）零漂移（spec 用户故事 43）。

std::string HandleWeatherStatus() {
    return QWeatherClient::Instance().StatusText();
}

std::string HandleWeatherCity(const std::string& arg) {
    if (arg.empty()) {
        return "当前天气城市: " + WeatherCityOr(DeviceSettings()) +
               "（weather city <名字> 修改；后台 GeoAPI 解析定位并刷新）";
    }
    std::string error;
    if (!WebConfigModel::SetTextValue(DeviceSettings(), "weather.city", arg, &error)) {
        return "设置失败: " + error;
    }
    DeviceWeather()->RequestRefresh();
    if (Display() != nullptr) {
        Display()->NotifyUserActivity();
    }
    if (!DeviceWeather()->IsConfigured()) {
        return "城市已保存: " + arg + "。未配置和风 API Key——串口 webcfg on 打开 Web "
               "配置页填 Key/Host（无需重编译），或让 AI 调 self.weather.update 写入";
    }
    return "天气城市已设置: " + arg + "（后台解析定位并刷新中）";
}

std::string HandleWeatherRefresh() {
    const bool configured = DeviceWeather()->IsConfigured();
    DeviceWeather()->RequestRefresh();
    if (!configured) {
        return "和风未配置（缺 Key/Host）：webcfg on 打开 Web 配置页填写；刷新请求已投递";
    }
    return "已触发天气刷新（后台获取，数秒后上屏）";
}

std::string HandleWeatherTextKey(const char* web_key, const std::string& value) {
    if (value.empty()) {
        return WebConfigModel::GetTextValue(DeviceSettings(), web_key).empty()
                   ? std::string(web_key) + " 未设置"
                   : std::string(web_key) + " 已设置";
    }
    std::string error;
    if (!WebConfigModel::SetTextValue(DeviceSettings(), web_key, value, &error)) {
        return "设置失败: " + error;
    }
    DeviceWeather()->RequestRefresh();
    return std::string(web_key) + " 已保存并触发刷新（换 Key 无需重编译）";
}

std::string HandleWeatherSet(const std::string& arg) {
    // 串口等价 self.weather.update（AI 覆盖入口的验收通道）：
    // weather set <city> <text> <temp> [update_time...]
    std::string city, text, temp, update_time;
    size_t pos = 0;
    for (int i = 0; i < 3; ++i) {
        while (pos < arg.size() && arg[pos] == ' ') ++pos;
        const size_t sp = arg.find(' ', pos);
        if (sp == std::string::npos) {
            if (pos >= arg.size()) break;
            std::string tok = arg.substr(pos);
            if (i == 0) city = tok; else if (i == 1) text = tok; else temp = tok;
            pos = arg.size();
            continue;
        }
        const std::string tok = arg.substr(pos, sp - pos);
        if (i == 0) city = tok; else if (i == 1) text = tok; else temp = tok;
        pos = sp + 1;
    }
    update_time = TrimArg(arg.substr(pos));
    if (city.empty() || text.empty() || temp.empty()) {
        return "用法: weather set <city> <text> <temp> [update_time]（等价 self.weather.update）";
    }
    if (!QWeatherClient::Instance().WriteFromAi(city, text, temp, update_time)) {
        return "天气写入失败：请检查 city/text/temp 是否为空";
    }
    return "天气已更新：" + city + " " + text + " " + temp + "°C（框架天气页即时刷新）";
}

std::string HandleWeather(const std::string& arg) {
    const size_t space = arg.find(' ');
    const std::string sub = TrimLower(space == std::string::npos ? arg : arg.substr(0, space));
    const std::string rest = (space == std::string::npos) ? "" : arg.substr(space + 1);
    if (sub.empty() || sub == "status") {
        return HandleWeatherStatus();
    }
    if (sub == "city") {
        return HandleWeatherCity(TrimArg(rest));  // 城市名保留原文（中文/大小写）
    }
    if (sub == "refresh") {
        return HandleWeatherRefresh();
    }
    if (sub == "set" || sub == "update") {
        return HandleWeatherSet(rest);  // 串口等价 self.weather.update
    }
    if (sub == "key") {
        return HandleWeatherTextKey("weather.api_key", TrimArg(rest));
    }
    if (sub == "host") {
        return HandleWeatherTextKey("weather.api_host", TrimArg(rest));
    }
    return "未知 weather 子命令：'" + sub +
           "'。用法: weather [status|city [名字]|refresh|set <city> <text> <temp> [time]"
           "|key <值>|host <值>]";
}

// help 片段（与拆分前 HelpText 对应段逐字节一致）
const char* WeatherHelpFragment() {
    return " | weather [status|city [名字]|refresh|key <值>|host <值>"
           "|set <city> <text> <temp> [time]]"
           "（天气状态/城市/手动刷新/Key/Host/AI覆盖写入，工单 12）";
}

}  // namespace

void RegisterWeatherCommands() {
    RegisterCommand("weather", HandleWeather, true);  // 城市名/Key 保留原文
    RegisterHelpFragment(WeatherHelpFragment());
}

void RegisterWeatherMcpTools() {
    auto& mcp_server = McpServer::GetInstance();

    // ===== 天气（工单 12）：refresh / set_city / update（AI 覆盖入口保留） =====
    mcp_server.AddTool("self.weather.refresh",
        "Trigger a background QWeather refresh (now + 7-day forecast) on the device; "
        "the weather page updates when the fetch lands (a few seconds).\n"
        "Use when user says: '刷新天气', '更新一下天气', 'refresh weather'.",
        PropertyList(),
        [](const PropertyList&) -> ReturnValue {
            std::string result = HandleWeatherRefresh();
            ESP_LOGI(TAG, "MCP self.weather.refresh -> %s", result.c_str());
            return result;
        });

    mcp_server.AddTool("self.weather.get",
        "Get the user's configured weather city and the device's cached live/today weather.\n"
        "IMPORTANT: Whenever the user asks about today's weather or local weather without "
        "specifying another city (e.g. '今天天气怎么样', '查一下天气', 'what is the weather'), "
        "ALWAYS call this tool FIRST to use the device's configured city instead of guessing "
        "or assuming a default city.",
        PropertyList(),
        [](const PropertyList&) -> ReturnValue {
            const std::string city = WeatherCityOr(DeviceSettings());
            const WeatherNow now = DeviceWeather()->GetNow();
            const std::vector<WeatherForecastDay> fc = DeviceWeather()->GetForecast();
            if (!now.valid || (!now.city.empty() && now.city != city)) {
                DeviceWeather()->RequestRefresh();
            }
            const std::string result = FormatWeatherForAi(city, now, fc);
            // 工单 51（审计 P2 日志隐私）：城市名（位置信息）只记长度
            ESP_LOGI(TAG, "MCP self.weather.get(city_len=%u valid=%d) -> %u chars",
                     static_cast<unsigned>(city.size()), static_cast<int>(now.valid),
                     static_cast<unsigned>(result.size()));
            return result;
        });

    mcp_server.AddTool("self.weather.set_city",
        "Set the city used by the device weather app; persisted in NVS and re-resolved "
        "via QWeather GeoAPI in the background (spec user story 15).\n"
        "Use when user says: '天气城市改成杭州', '把天气城市换成北京', 'change weather city'.\n"
        "Args:\n"
        "  `city`: Chinese city name (e.g. '北京'/'上海'/'杭州'); GeoAPI fuzzy-matches.",
        PropertyList({
            Property("city", kPropertyTypeString),
        }),
        [](const PropertyList& properties) -> ReturnValue {
            std::string city;
            try {
                city = properties["city"].value<std::string>();
            } catch (...) {
                return std::string("缺少参数：city");
            }
            std::string result = HandleWeatherCity(city);
            // 工单 51（审计 P2 日志隐私）：城市名（位置信息）只记长度
            ESP_LOGI(TAG, "MCP self.weather.set_city(len=%u) -> %u chars",
                     static_cast<unsigned>(city.size()),
                     static_cast<unsigned>(result.size()));
            return result;
        });

    mcp_server.AddTool("self.weather.update",
        "Write weather data to the device screen cache.\n"
        "Use this after AI gets weather from an external MCP/weather source.\n"
        "Args:\n"
        "  `city`: City name matching the requested/configured city\n"
        "  `text`: Weather text (e.g. '晴', '多云', '小雨')\n"
        "  `temp`: Temperature string without unit (e.g. '5', '-2', '26')\n"
        "  `update_time`: Optional time text (e.g. '2026-02-11 23:45')",
        PropertyList({
            Property("city", kPropertyTypeString),
            Property("text", kPropertyTypeString),
            Property("temp", kPropertyTypeString),
            Property("update_time", kPropertyTypeString, std::string(""))
        }),
        [](const PropertyList& properties) -> ReturnValue {
            auto city = properties["city"].value<std::string>();
            auto text = properties["text"].value<std::string>();
            auto temp = properties["temp"].value<std::string>();
            auto update_time = properties["update_time"].value<std::string>();

            bool ok = QWeatherClient::Instance().WriteFromAi(city, text, temp, update_time);
            if (!ok) {
                return std::string("天气写入失败：请检查 city/text/temp 是否为空");
            }

            // 工单 51（审计 P2 日志隐私）：城市名（位置信息）不进串口日志
            ESP_LOGI(TAG, "AI写入天气成功: %s %s°C", text.c_str(), temp.c_str());
            return std::string("天气已更新：") + city + " " + text + " " + temp + "°C";
        });
}

}  // namespace control
}  // namespace host
}  // namespace rlcd_ui
