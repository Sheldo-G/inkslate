#ifndef RLCD_UI_HOST_CONTROL_MUSIC_COMMANDS_H
#define RLCD_UI_HOST_CONTROL_MUSIC_COMMANDS_H

// 音乐域命令（工单 34 自 control_plane.cc 拆分，行为逐字节不变）：
// 串口 music scan|play|pause|next|stop|mode|status + music stream/streamstop（AI 推流）。
namespace rlcd_ui {
namespace host {
namespace control {

void RegisterMusicCommands();  // 串口命令 + help 片段

}  // namespace control
}  // namespace host
}  // namespace rlcd_ui

#endif  // RLCD_UI_HOST_CONTROL_MUSIC_COMMANDS_H
