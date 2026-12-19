#ifndef RLCD_UI_HOST_CONTROL_WEBCFG_COMMANDS_H
#define RLCD_UI_HOST_CONTROL_WEBCFG_COMMANDS_H

// Web 配置域命令（工单 34 自 control_plane.cc 拆分，行为逐字节不变）：
// 串口 webcfg on|off|status|selftest + MCP self.webconfig.open + 设备端 loopback 自检。
#include <string>

namespace rlcd_ui {
namespace host {
namespace control {

// Web 配置开启（工单 08）：三入口（串口 webcfg on / MCP self.webconfig.open /
// 设置页 textcfg 动作）共用——启动 HTTP 服务 + 跳转 webcfg 框架页（URL+二维码）。
// 跨域导出：settings 域 ApplySettingKeyValue 的 textcfg=open 动作调用。
bool OpenWebConfig(std::string* message);

void RegisterWebCfgCommands();   // 串口命令 + help 片段
void RegisterWebCfgMcpTools();   // MCP self.webconfig.open

}  // namespace control
}  // namespace host
}  // namespace rlcd_ui

#endif  // RLCD_UI_HOST_CONTROL_WEBCFG_COMMANDS_H
