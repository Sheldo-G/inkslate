#ifndef RLCD_UI_HOST_CONTROL_DIAG_COMMANDS_H
#define RLCD_UI_HOST_CONTROL_DIAG_COMMANDS_H

// 诊断/验收入口域命令（工单 34 自 control_plane.cc 拆分，行为逐字节不变）：
// 串口 key（远程按键注入）/ voicetrig / qstat（工单 26）/ micmap / refgain（工单 27）/
// heapstat（工单 25/33）/ heapdump（工单 33）。全部为常设验收基建，无 MCP 工具。
namespace rlcd_ui {
namespace host {
namespace control {

void RegisterDiagCommands();  // 串口命令 + help 片段

}  // namespace control
}  // namespace host
}  // namespace rlcd_ui

#endif  // RLCD_UI_HOST_CONTROL_DIAG_COMMANDS_H
