#ifndef RLCD_UI_HOST_CONTROL_WEBCFG_COMMANDS_H
#define RLCD_UI_HOST_CONTROL_WEBCFG_COMMANDS_H

// Web 配置域命令（工单 34 自 control_plane.cc 拆分，行为逐字节不变）：
// 串口 webcfg on|off|status|selftest + MCP self.webconfig.open + 设备端 loopback 自检。
#include <string>

namespace rlcd_ui {
namespace host {
namespace control {

// Web 配置直启（串口 webcfg on / selftest / 确认浮框 on_confirm 回调）：
// 启动 HTTP 服务（内部自动退出语音会话+暂停唤醒词）+ 跳转 webcfg 框架页。
bool OpenWebConfig(std::string* message);

// 工单 72：语音 MCP 入口专用（self.webconfig.open / self.settings.set(textcfg,open)）。
// 仅向 UI 线程投递确认浮框，不立即启动 httpd、不自动退出当前对话——让 TTS 完整
// 播报提示后，由用户手动短按 KEY 键触发 OpenWebConfig（BOOT 短按或 15s 超时取消）。
bool RequestWebConfigConfirmFromMcp(std::string* message);

void RegisterWebCfgCommands();   // 串口命令 + help 片段
void RegisterWebCfgMcpTools();   // MCP self.webconfig.open

}  // namespace control
}  // namespace host
}  // namespace rlcd_ui

#endif  // RLCD_UI_HOST_CONTROL_WEBCFG_COMMANDS_H
