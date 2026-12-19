#ifndef RLCD_UI_HOST_CONTROL_WEATHER_COMMANDS_H
#define RLCD_UI_HOST_CONTROL_WEATHER_COMMANDS_H

// 天气域命令（工单 34 自 control_plane.cc 拆分，行为逐字节不变）：
// 串口 weather status|city|refresh|set|key|host + MCP self.weather.refresh/set_city/update。
namespace rlcd_ui {
namespace host {
namespace control {

void RegisterWeatherCommands();   // 串口命令 + help 片段
void RegisterWeatherMcpTools();   // MCP self.weather.refresh/set_city/update

}  // namespace control
}  // namespace host
}  // namespace rlcd_ui

#endif  // RLCD_UI_HOST_CONTROL_WEATHER_COMMANDS_H
