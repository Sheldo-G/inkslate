// 番茄钟域命令实现（工单 34 自 control_plane.cc 原样搬移：处理函数/回执文案/
// 日志格式串逐字节不变；仅全局指针改为 control_context 访问器）。
#include "ui/host/control/pomodoro_commands.h"

#include <cstdio>
#include <string>

#include "custom_lcd_display.h"  // NotifyUserActivity
#include "managers/pomodoro_manager.h"  // pomo 串口命令（工单 13，与 MCP 工具同源）
#include "ui/apps/pomodoro_page.h"  // PomodoroPage::kPageId（pomo start/stop 导航决策）
#include "ui/framework/ui_router.h"
#include "ui/host/control/command_registry.h"
#include "ui/host/control/control_context.h"

#define TAG "ControlPlane"

namespace rlcd_ui {
namespace host {
namespace control {
namespace {

// 番茄钟命令（工单 13，真机验收入口）：与板级 self.pomodoro.* MCP 工具共用
// PomodoroManager 与同一套导航决策（start→自动跳番茄钟页；stop→身处番茄钟页时
// GoBack，返回栈空则回主菜单，工单 14），保证串口/语音两通道行为一致
//（spec 用户故事 43）。返回文案与 MCP 工具逐字一致。
std::string HandlePomodoro(const std::string& arg) {
    const size_t space = arg.find(' ');
    const std::string sub = arg.substr(0, space);
    const std::string rest = (space == std::string::npos) ? "" : arg.substr(space + 1);

    auto& pomo = PomodoroManager::getInstance();

    if (sub == "start") {
        int minutes = 25;
        int noise_arg = 1;  // 缺省白噪音开（与 MCP 工具默认一致）
        int m = 0;
        int n = -1;
        const int got = std::sscanf(rest.c_str(), "%d %d", &m, &n);
        if (got >= 1 && m > 0) minutes = m;
        if (got >= 2 && n >= 0) noise_arg = (n != 0);
        if (minutes < 1) minutes = 1;
        if (minutes > 120) minutes = 120;
        bool ok = pomo.start(minutes, noise_arg != 0);
        if (ok) {
            if (Display() != nullptr) {
                Display()->NotifyUserActivity();
            }
            if (Router() != nullptr) {
                Router()->NavigateTo(rlcd_ui::PomodoroPage::kPageId);  // 自动跳页（与工具一致）
            }
            char buf[128];
            std::snprintf(buf, sizeof(buf), "番茄钟已启动：%d 分钟倒计时，白噪音%s",
                          minutes, noise_arg != 0 ? "已开启" : "已关闭");
            return buf;
        }
        return "番茄钟启动失败";
    }
    if (sub == "stop") {
        if (pomo.getState() == PomodoroManager::IDLE) {
            return "番茄钟当前没有在运行";
        }
        pomo.stop();
        if (Router() != nullptr &&
            std::string(Router()->GetCurrentPageId()) == rlcd_ui::PomodoroPage::kPageId) {
            Router()->GoBack();  // 在番茄钟页 → 返回上一级（与工具 stop 决策一致）
        }
        return "番茄钟已停止";
    }
    if (sub == "pause") {
        if (pomo.getState() == PomodoroManager::IDLE) {
            return "番茄钟当前未运行，无法暂停";
        }
        pomo.togglePause();
        return pomo.getState() == PomodoroManager::PAUSED ? "番茄钟已暂停" : "番茄钟已恢复";
    }
    if (sub == "status") {
        auto state = pomo.getState();
        if (state == PomodoroManager::IDLE) {
            return "番茄钟当前未运行。你可以说「开始番茄钟」来启动。";
        }
        char buf[256];
        std::snprintf(buf, sizeof(buf), "番茄钟状态：%s，剩余 %s，共设定 %d 分钟",
                      pomo.getStateText().c_str(), pomo.getRemainingTimeStr().c_str(),
                      pomo.getMinutes());
        return buf;
    }
    return "用法: pomo start [分钟] [0|1] | pause | stop | status";
}

// help 片段（与拆分前 HelpText 对应段逐字节一致）
const char* PomodoroHelpFragment() {
    return " | pomo start [分钟] [0|1] | pause | stop | status（番茄钟，工单 13）";
}

}  // namespace

void RegisterPomodoroCommands() {
    RegisterCommand("pomo", HandlePomodoro, false);
    RegisterCommand("pomodoro", HandlePomodoro, false);
    RegisterHelpFragment(PomodoroHelpFragment());
}

}  // namespace control
}  // namespace host
}  // namespace rlcd_ui
