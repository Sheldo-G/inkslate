#ifndef RLCD_UI_HOST_CONTROL_POMODORO_COMMANDS_H
#define RLCD_UI_HOST_CONTROL_POMODORO_COMMANDS_H

// 番茄钟域命令（工单 34 自 control_plane.cc 拆分，行为逐字节不变）：
// 串口 pomo/pomodoro start|pause|stop|status（MCP self.pomodoro.* 在板级
// waveshare-s3-rlcd-4.2.cc 注册，与本源共用 PomodoroManager，不在本模块）。
namespace rlcd_ui {
namespace host {
namespace control {

void RegisterPomodoroCommands();  // 串口命令 + help 片段

}  // namespace control
}  // namespace host
}  // namespace rlcd_ui

#endif  // RLCD_UI_HOST_CONTROL_POMODORO_COMMANDS_H
