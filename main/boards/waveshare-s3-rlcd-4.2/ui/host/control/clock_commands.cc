// 世界时钟域命令实现（工单 34 自 control_plane.cc 原样搬移：处理函数/回执文案/
// MCP 工具描述/日志格式串逐字节不变；仅全局指针改为 control_context 访问器）。
#include "ui/host/control/clock_commands.h"

#include <esp_log.h>

#include <string>

#include "custom_lcd_display.h"  // NotifyUserActivity
#include "mcp_server.h"          // McpServer::AddTool / PropertyList
#include "ui/apps/worldclock_model.h"
#include "ui/apps/worldclock_page.h"
#include "ui/framework/page.h"
#include "ui/framework/page_registry.h"
#include "ui/framework/ui_router.h"
#include "ui/host/control/command_registry.h"
#include "ui/host/control/control_context.h"
#include "ui/host/device_services.h"  // DeviceSettings

#define TAG "ControlPlane"

namespace rlcd_ui {
namespace host {
namespace control {
namespace {

// ---------- 世界时钟三城市（工单 11）：MCP self.clock.set_cities 与串口 clock 共用 ----------
//
// NVS 契约（工单 08 Web 页写同名 key）：ns="ui" key=clock.city1/2/3，值=城市规范中文名。
// 校验/持久化复用 WorldClockModel（与页面同一套值域）；落盘后经 UiRouter::PostTask
// 投递世界时钟页 ReloadCities 即时生效（与 menuview/settings 同模式）。
WorldClockModel& SharedWorldClockModel() {
    static WorldClockModel model(DeviceSettings());
    return model;
}

void PostWorldClockReload() {
    if (Router() == nullptr || Registry() == nullptr) return;
    Page* page = Registry()->Find(rlcd_ui::WorldClockPage::kPageId);
    if (page == nullptr) return;
    auto* wc = static_cast<rlcd_ui::WorldClockPage*>(page);
    Router()->PostTask([wc] { wc->ReloadCities(); });
}

std::string ApplyCities(const std::string& c1, const std::string& c2, const std::string& c3) {
    if (Router() == nullptr || Registry() == nullptr) {
        return "UI 框架未初始化，无法修改世界时钟城市";
    }
    auto& model = SharedWorldClockModel();
    model.Reload();  // 先与 NVS 同步（Web 页/设置页可能外部改过）
    std::string error;
    if (!model.SetCities(c1, c2, c3, &error)) {
        return error;
    }
    PostWorldClockReload();
    if (Display() != nullptr) {
        Display()->NotifyUserActivity();
    }
    return "世界时钟城市已设置: " + c1 + " / " + c2 + " / " + c3 + "（已持久化）";
}

// 串口 `clock cities [c1 c2 c3]`：不带参数=查询当前三城市
std::string HandleClockCities(const std::string& arg) {
    auto& model = SharedWorldClockModel();
    model.Reload();
    if (arg.empty()) {
        return "当前世界时钟城市: " + std::string(model.city(0)->zh) + " / " +
               model.city(1)->zh + " / " + model.city(2)->zh +
               "（clock cities <c1> <c2> <c3> 修改；clock list 看候选）";
    }
    std::string names[3];
    std::string error;
    if (!WorldClockModel::ParseCityArgs(arg, names, &error)) {
        return error;
    }
    return ApplyCities(names[0], names[1], names[2]);
}

// 串口 `clock list [关键词]`：全表城市名 / 关键词候选
std::string HandleClockList(const std::string& kw) {
    if (kw.empty()) {
        std::string all;
        for (size_t i = 0; i < rlcd_ui::kWorldCityCount; ++i) {
            if (i > 0) all += "、";
            all += rlcd_ui::kWorldCities[i].zh;
        }
        return "可用城市（" + std::to_string(rlcd_ui::kWorldCityCount) + " 个，中英文/别名均可）: " + all;
    }
    return "候选: " + rlcd_ui::CityCandidates(kw);
}

std::string HandleClock(const std::string& arg) {
    const size_t space = arg.find(' ');
    const std::string sub = TrimLower(space == std::string::npos ? arg : arg.substr(0, space));
    const std::string rest = (space == std::string::npos) ? "" : arg.substr(space + 1);
    if (sub.empty() || sub == "cities") {
        return HandleClockCities(rest);
    }
    if (sub == "list") {
        return HandleClockList(rest);
    }
    return "未知 clock 子命令：'" + sub + "'。用法: clock cities [c1 c2 c3] | clock list [关键词]";
}

// help 片段（与拆分前 HelpText 对应段逐字节一致）
const char* ClockHelpFragment() {
    return " | clock cities [c1 c2 c3]（世界时钟三城市；不带参数=查询）"
           " | clock list [关键词]（世界时钟可用城市）";
}

}  // namespace

void RegisterClockCommands() {
    RegisterCommand("clock", HandleClock, true);  // 城市名保留原始大小写
    RegisterHelpFragment(ClockHelpFragment());
}

void RegisterClockMcpTools() {
    auto& mcp_server = McpServer::GetInstance();

    // ===== 世界时钟三城市（工单 11）：描述带可用城市名示例（spec 用户故事 15/16） =====
    mcp_server.AddTool("self.clock.set_cities",
        "Set the three cities shown on the device world clock page (dot-matrix world map "
        "with markers + local time/date per city); persisted in NVS and applied immediately.\n"
        "Use when user says: '世界时钟显示东京纽约巴黎', '把世界时钟城市换成伦敦巴黎悉尼', "
        "'world clock cities to Tokyo, New York, Paris'.\n"
        "Args:\n"
        "  `c1`,`c2`,`c3`: city names, Chinese or English (case/space insensitive), e.g. "
        "北京/上海/香港/东京/首尔/新德里/孟买/新加坡/曼谷/迪拜/莫斯科/伊斯坦布尔/开罗/"
        "约翰内斯堡/伦敦/巴黎/柏林/马德里/罗马/阿姆斯特丹/纽约/芝加哥/洛杉矶/多伦多/"
        "圣保罗/悉尼/奥克兰 (or Beijing, Tokyo, New York, London, Paris, Berlin, ...).\n"
        "Unknown names are rejected with candidate suggestions; serial `clock list` shows "
        "the full built-in city table.",
        PropertyList({
            Property("c1", kPropertyTypeString),
            Property("c2", kPropertyTypeString),
            Property("c3", kPropertyTypeString),
        }),
        [](const PropertyList& properties) -> ReturnValue {
            std::string c1, c2, c3;
            try {
                c1 = properties["c1"].value<std::string>();
                c2 = properties["c2"].value<std::string>();
                c3 = properties["c3"].value<std::string>();
            } catch (...) {
                return std::string("缺少参数：需要 c1/c2/c3 三个城市名");
            }
            std::string result = ApplyCities(c1, c2, c3);
            ESP_LOGI(TAG, "MCP self.clock.set_cities('%s','%s','%s') -> %s",
                      c1.c_str(), c2.c_str(), c3.c_str(), result.c_str());
            return result;
        });
}

}  // namespace control
}  // namespace host
}  // namespace rlcd_ui
