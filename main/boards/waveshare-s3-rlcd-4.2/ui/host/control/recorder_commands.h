#ifndef RLCD_UI_HOST_CONTROL_RECORDER_COMMANDS_H
#define RLCD_UI_HOST_CONTROL_RECORDER_COMMANDS_H

// 录音机域命令（工单 34 自 control_plane.cc 拆分，行为逐字节不变）：
// 串口 rec/recorder status|start|stop|list|play|stopplay|del|tap。
namespace rlcd_ui {
namespace host {
namespace control {

void RegisterRecorderCommands();  // 串口命令 + help 片段

}  // namespace control
}  // namespace host
}  // namespace rlcd_ui

#endif  // RLCD_UI_HOST_CONTROL_RECORDER_COMMANDS_H
