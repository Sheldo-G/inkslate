#ifndef RLCD_UI_HOST_CONTROL_NAV_COMMANDS_H
#define RLCD_UI_HOST_CONTROL_NAV_COMMANDS_H

// 导航域命令（工单 34 自 control_plane.cc 拆分，行为逐字节不变）：
// 串口 screen/navigate/back/home/menuview/status + MCP self.ui.navigate/home/back。
namespace rlcd_ui {
namespace host {
namespace control {

void RegisterNavCommands();   // 串口命令 + help 片段（注册顺序 = help 拼接顺序）
void RegisterNavMcpTools();   // MCP self.ui.navigate/home/back（注册顺序 = tools/list 顺序）

}  // namespace control
}  // namespace host
}  // namespace rlcd_ui

#endif  // RLCD_UI_HOST_CONTROL_NAV_COMMANDS_H
