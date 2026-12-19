// 导航域命令实现（工单 34 自 control_plane.cc 原样搬移：处理函数/回执文案/
// MCP 工具描述/日志格式串逐字节不变；仅全局指针改为 control_context 访问器）。
#include "ui/host/control/nav_commands.h"

#include <esp_log.h>
#include <esp_system.h>  // esp_get_free_heap_size

#include <cstdio>
#include <string>

#include "custom_lcd_display.h"  // NotifyUserActivity / GetFlushStats
#include "mcp_server.h"          // McpServer::AddTool / PropertyList
#include "ui/apps/menu_model.h"
#include "ui/apps/menu_page.h"
#include "ui/framework/page.h"
#include "ui/framework/page_registry.h"
#include "ui/framework/ui_router.h"
#include "ui/host/control/command_registry.h"
#include "ui/host/control/control_context.h"
#include "ui/host/device_services.h"  // DeviceSettings（menuview 持久化）

#define TAG "ControlPlane"

namespace rlcd_ui {
namespace host {
namespace control {
namespace {

// ---------- 命令处理（MCP 工具与串口命令共用，保证两通道行为一致） ----------

std::string HandleNavigate(const std::string& raw_page) {
    if (Router() == nullptr || Registry() == nullptr) {
        return "UI 框架未初始化，无法导航";
    }
    std::string page = TrimLower(raw_page);
    // 工单 43：主页别名（语音"回主页/打开主页/回到首页"直达仪表盘）；
    // 主菜单别名保留工单 30 语义（home 命令 = GoHome 同分发，这里兼容中文）。
    if (page == "主页" || page == "首页") {
        page = "home";
    } else if (page == "主菜单" || page == "菜单") {
        page = "menu";
    }
    if (page.empty()) {
        return std::string("缺少页面 id。可用页面：") + PageIdList();
    }
    Page* target = Registry()->Find(page.c_str());
    if (target == nullptr) {
        return "未知页面 id：'" + page + "'。可用页面：" + PageIdList();
    }
    if (Display() != nullptr) {
        Display()->NotifyUserActivity();
    }
    Router()->NavigateTo(target->Id());  // 与按键/串口同一投递入口（任意线程安全）
    return std::string("已打开页面：") + target->Id();
}

std::string HandleBack() {
    if (Router() == nullptr) {
        return "UI 框架未初始化";
    }
    if (!Router()->HasActivePage()) {
        return "当前没有打开的 App 页面";
    }
    if (Display() != nullptr) {
        Display()->NotifyUserActivity();
    }
    Router()->GoBack();  // 无历史时退出框架，宿主回调自动回主菜单（工单 14）
    return std::string("已返回上一页");
}

// 回主菜单（工单 30，spec 修订终稿）：与 BOOT 长按全局兜底同一分发（GoHome）——
// 直达主菜单并清空返回栈；已在主菜单则无操作。MCP self.ui.home 与串口 home 共用。
std::string HandleHome() {
    if (Router() == nullptr || Registry() == nullptr) {
        return "UI 框架未初始化，无法回主菜单";
    }
    if (Registry()->Find(rlcd_ui::MenuPage::kPageId) == nullptr) {
        return "主菜单页未注册";
    }
    if (Display() != nullptr) {
        Display()->NotifyUserActivity();
    }
    Router()->GoHome();  // 与按键长按兜底同一投递入口（任意线程安全）
    return std::string("已回到主菜单");
}

std::string HandleStatus() {
    char buf[384];
    const char* page = (Router() != nullptr) ? Router()->GetCurrentPageId() : "";
    std::snprintf(buf, sizeof(buf),
                  "当前页面: %s | 框架: %s | 可用页面: %s | 空闲内存: %uKB",
                  (page != nullptr && page[0] != '\0') ? page : "(无)",
                  (Router() != nullptr && Router()->HasActivePage()) ? "激活" : "休眠",
                  PageIdList().c_str(),
                  static_cast<unsigned>(esp_get_free_heap_size() / 1024));
    // 工单 05：1-bit 刷新实测统计（flush 批处理优化验收数据源）
    if (Display() != nullptr) {
        const auto& st = Display()->GetFlushStats();
        const uint32_t refreshes = st.panel_refreshes;
        const uint32_t us = st.panel_us_total;
        char tail[160];
        std::snprintf(tail, sizeof(tail),
                      " | 刷新: flush %u/整屏 %u/末帧 %u/峰 %u/均 %u.%03ums/帧隔 %ums",
                      static_cast<unsigned>(st.flush_calls),
                      static_cast<unsigned>(refreshes),
                      static_cast<unsigned>(st.last_frame_flushes),
                      static_cast<unsigned>(st.max_frame_flushes),
                      static_cast<unsigned>(refreshes ? us / refreshes / 1000 : 0),
                      static_cast<unsigned>(refreshes ? (us / refreshes) % 1000 : 0),
                      static_cast<unsigned>(st.last_frame_gap_ms));
        return std::string(buf) + tail;
    }
    return buf;
}

// 主菜单排布切换（工单 05）：写 SettingsStore（NVS ns="ui" key="menu_layout"）+
// 经 UiRouter::PostTask 把"重读并应用排布"投递到 UI 线程（持锁执行，页面不自锁）。
// 设置页 UI（工单 07）与 MCP self.settings.set 未来走同一 ns/key 即自动生效。
std::string HandleMenuView(const std::string& arg) {
    if (Router() == nullptr || Registry() == nullptr) {
        return "UI 框架未初始化";
    }
    Page* page = Registry()->Find(rlcd_ui::MenuPage::kPageId);
    if (page == nullptr) {
        return "主菜单页未注册";
    }
    if (arg.empty()) {
        const std::string cur = rlcd_ui::host::DeviceSettings()->GetString(
            rlcd_ui::MenuModel::kSettingsNs, rlcd_ui::MenuModel::kLayoutKey, "slide");
        return "当前主菜单排布: " + cur + "（menuview slide|grid 切换）";
    }
    if (arg != "slide" && arg != "grid") {
        return "未知排布：'" + arg + "'。用法: menuview slide|grid";
    }
    rlcd_ui::host::DeviceSettings()->SetString(
        rlcd_ui::MenuModel::kSettingsNs, rlcd_ui::MenuModel::kLayoutKey, arg);
    auto* menu = static_cast<rlcd_ui::MenuPage*>(page);
    Router()->PostTask([menu] { menu->ReloadLayoutFromSettings(); });
    if (Display() != nullptr) {
        Display()->NotifyUserActivity();
    }
    return std::string("主菜单排布已切换: ") + arg;
}

// ---------- 串口命令适配（注册表 handler 签名） ----------

std::string CmdScreen(const std::string& arg) {
    if (arg.empty()) {
        // 不带参数：列出当前页与可用页面（等价轻量 status，原实现同款约定）
        return HandleStatus();
    }
    return HandleNavigate(arg);
}

std::string CmdBack(const std::string& arg) {
    (void)arg;
    return HandleBack();
}

std::string CmdHome(const std::string& arg) {
    (void)arg;
    return HandleHome();
}

std::string CmdStatus(const std::string& arg) {
    (void)arg;
    return HandleStatus();
}

std::string CmdMenuView(const std::string& arg) {
    return HandleMenuView(arg);
}

// help 片段（注册顺序 = 拼接顺序）
const char* NavHelpFragment() {
    return "命令: screen <页面id>（打开页面；home/主页 = 主页仪表盘；不带参数=列出页面）"
           " | back（返回上一页）"
           " | home（回主菜单并清返回栈；= BOOT 长按兜底，工单 30）"
           " | menuview slide|grid（主菜单排布）";
}

}  // namespace

void RegisterNavCommands() {
    RegisterCommand("screen", CmdScreen, false);
    RegisterCommand("navigate", CmdScreen, false);
    RegisterCommand("back", CmdBack, false);
    RegisterCommand("home", CmdHome, false);
    RegisterCommand("menuview", CmdMenuView, false);
    RegisterCommand("status", CmdStatus, false);
    RegisterHelpFragment(NavHelpFragment());
}

void RegisterNavMcpTools() {
    auto& mcp_server = McpServer::GetInstance();

    // 描述里带页面 id 枚举（spec 用户故事 16：参数带取值说明，AI 才能准确填参）。
    // 工单 25：AddTool 描述已指针化（McpTool 不再堆拷贝）——本描述是唯一运行期
    // 拼接项，static 保证进程生命周期有效（页面注册完成后调用，id 列表已稳定）。
    // 工单 30：navigate/home/back 三工具描述互相指路——"回主菜单"类话语必须稳定
    // 命中 home（直达+清栈）而非 back（仅上一级），back 描述含负向引导防误选。
    static const std::string navigate_desc =
        "Navigate the device e-ink screen to a specific app page (open/switch pages).\n"
        "Use when user says: '打开xx', '去xx页面', '切换到xx', 'open the xx page'.\n"
        "Args:\n"
        "  `page`: page id, one of: " + PageIdList() + ".\n"
        "Page id hints: `home` = the HOME DASHBOARD (boot page: big clock + AI avatar + "
        "schedule/memo; it IS the AI chat page - for '回主页/打开主页/回到首页/打开首页' "
        "use home; Chinese aliases '主页'/'首页' also accepted). `calendar` = month "
        "calendar; `dayview` = Outlook-style single-day timeline (opens TODAY; for "
        "'打开日视图/今天的时间线/单日日程' use dayview). It is reachable only via this "
        "tool / serial / the calendar page (not a main-menu entry).\n"
        "Note: page id `menu` is the MAIN MENU (app launcher grid), so this tool can also "
        "open it; but for '回主菜单/back to the main menu' prefer self.ui.home (it also "
        "resets navigation history). Use self.ui.back for '返回/go back' (one page up only).";
    mcp_server.AddTool("self.ui.navigate", navigate_desc.c_str(),
        PropertyList({
            Property("page", kPropertyTypeString),
        }),
        [](const PropertyList& properties) -> ReturnValue {
            std::string page;
            try {
                page = properties["page"].value<std::string>();
            } catch (...) {
                page = "";
            }
            std::string result = HandleNavigate(page);
            ESP_LOGI(TAG, "MCP self.ui.navigate('%s') -> %s", page.c_str(), result.c_str());
            return result;
        });

    mcp_server.AddTool("self.ui.home",
        "Go straight back to the MAIN MENU (app launcher grid) of the device e-ink screen "
        "from any app page, in a single step, and reset the navigation history.\n"
        "Use when user says: '回主菜单', '回到主菜单', '返回主菜单', '打开菜单', "
        "'回到菜单', 'go home', 'back to the main menu'.\n"
        "NOTE (ticket 43): the MAIN MENU is NOT the home dashboard - for '回主页/打开主页/"
        "回到首页' use self.ui.navigate(page='home') instead (the boot dashboard page).\n"
        "This is the only tool that reaches the main menu directly; self.ui.back just "
        "steps back ONE page and usually does NOT land on the main menu.",
        PropertyList(),
        [](const PropertyList&) -> ReturnValue {
            std::string result = HandleHome();
            ESP_LOGI(TAG, "MCP self.ui.home -> %s", result.c_str());
            return result;
        });

    mcp_server.AddTool("self.ui.back",
        "Go back ONE page to the previous app page on the device screen (a single step up "
        "the navigation history, NOT a jump to the main menu). Only when there is no "
        "history does it fall back to the main menu.\n"
        "Use when user says: '返回', '返回上一页', '回到上一级', 'go back'.\n"
        "Do NOT use this tool for '回主菜单/back to the main menu' — use self.ui.home "
        "instead.",
        PropertyList(),
        [](const PropertyList&) -> ReturnValue {
            std::string result = HandleBack();
            ESP_LOGI(TAG, "MCP self.ui.back -> %s", result.c_str());
            return result;
        });
}

}  // namespace control
}  // namespace host
}  // namespace rlcd_ui
