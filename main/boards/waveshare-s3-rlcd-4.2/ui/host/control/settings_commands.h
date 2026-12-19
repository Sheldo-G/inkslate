#ifndef RLCD_UI_HOST_CONTROL_SETTINGS_COMMANDS_H
#define RLCD_UI_HOST_CONTROL_SETTINGS_COMMANDS_H

// 设置域命令（工单 34 自 control_plane.cc 拆分，行为逐字节不变）：
// 串口 settings [get|set] + MCP self.settings.get/set。
// 公开接口 ApplySettingKeyValue / ReadSettingValue（control_plane.h 声明，
// Web 配置页 HTTP 端点与串口/MCP 共用）的实现落在本模块 settings_commands.cc。
namespace rlcd_ui {
namespace host {
namespace control {

void RegisterSettingsCommands();   // 串口命令 + help 片段
void RegisterSettingsMcpTools();   // MCP self.settings.get/set

}  // namespace control
}  // namespace host
}  // namespace rlcd_ui

#endif  // RLCD_UI_HOST_CONTROL_SETTINGS_COMMANDS_H
