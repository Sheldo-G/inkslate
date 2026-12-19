#ifndef RLCD_UI_HOST_CONTROL_CLOCK_COMMANDS_H
#define RLCD_UI_HOST_CONTROL_CLOCK_COMMANDS_H

// 世界时钟域命令（工单 34 自 control_plane.cc 拆分，行为逐字节不变）：
// 串口 clock cities|list + MCP self.clock.set_cities。
namespace rlcd_ui {
namespace host {
namespace control {

void RegisterClockCommands();   // 串口命令 + help 片段
void RegisterClockMcpTools();   // MCP self.clock.set_cities

}  // namespace control
}  // namespace host
}  // namespace rlcd_ui

#endif  // RLCD_UI_HOST_CONTROL_CLOCK_COMMANDS_H
