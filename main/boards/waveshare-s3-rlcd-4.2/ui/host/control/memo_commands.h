#ifndef RLCD_UI_HOST_CONTROL_MEMO_COMMANDS_H
#define RLCD_UI_HOST_CONTROL_MEMO_COMMANDS_H

// 备忘域命令（工单 43）：MCP self.memo.add/list/done/clear 与串口 memo 命令
// 共用同一组处理函数（spec 用户故事 43 三通道同一分发）。注册入口由
// control_plane.cc 的 InitializeControlPlane 调用。
namespace rlcd_ui {
namespace host {
namespace control {

void RegisterMemoCommands();  // 串口 memo（备忘增删查/勾选）
void RegisterMemoMcpTools();  // MCP self.memo.add/list/done/clear

}  // namespace control
}  // namespace host
}  // namespace rlcd_ui

#endif  // RLCD_UI_HOST_CONTROL_MEMO_COMMANDS_H
