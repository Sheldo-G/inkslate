#ifndef RLCD_UI_HOST_CONTROL_CALENDAR_COMMANDS_H
#define RLCD_UI_HOST_CONTROL_CALENDAR_COMMANDS_H

// 日程域命令（工单 34 自 control_plane.cc 拆分，行为逐字节不变）：
// 串口 cal/calendar add|list|rm|clear + MCP self.calendar.add/list/remove/clear。
namespace rlcd_ui {
namespace host {
namespace control {

void RegisterCalendarCommands();   // 串口命令 + help 片段
void RegisterCalendarMcpTools();   // MCP self.calendar.add/list/remove/clear

}  // namespace control
}  // namespace host
}  // namespace rlcd_ui

#endif  // RLCD_UI_HOST_CONTROL_CALENDAR_COMMANDS_H
