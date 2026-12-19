#ifndef RLCD_UI_HOST_CONTROL_COMMAND_REGISTRY_H
#define RLCD_UI_HOST_CONTROL_COMMAND_REGISTRY_H

// 串口文本命令注册表（工单 34 域拆分自 control_plane.cc，行为逐字节不变）：
// 原 DispatchTextCommand 的 if 链收敛为注册表——各域命令模块在 InitializeControlPlane
// 单线程阶段注册 命令名/处理函数/help 片段，分发语义与原实现逐字节一致：
// - 整行 TrimLower → 首个空格切分 cmd/arg；
// - raw_arg=true 的命令（music/settings/cal/calendar/clock/weather/voicetrig）
//   处理函数收 RawArgOf(原始行)（保留原始大小写：POSIX TZ 串/URL/日程内容/城市名）；
//   其余收小写化 arg；
// - 空指针/空行 = "空命令"；未命中 = "未知命令：'<cmd>'。输入 help 查看用法"。
// help 输出 = 各域注册顺序的片段拼接 + 固定尾段（与原 HelpText 逐字节一致）。
// 线程安全：注册仅发生在初始化单线程阶段；Dispatch 只读，任意线程可调。
#include <string>

namespace rlcd_ui {
namespace host {
namespace control {

// 命令处理函数：收命令参数串（见上），返回可读回执文案。
using TextHandler = std::string (*)(const std::string& arg);

void RegisterCommand(const char* name, TextHandler handler, bool raw_arg);
// help 片段：必须为编译期字符串字面量（进程生命周期有效，注册表只存指针）。
void RegisterHelpFragment(const char* fragment);
// 注册核心命令（help；由 InitializeControlPlane 最先调用）。
void RegisterCoreCommands();

// 文本命令分发（= 原 control_plane.cc DispatchTextCommand 的实现体）。
std::string Dispatch(const char* line);
// help 全文（各域片段 + 尾段，= 原 HelpText 输出）。
std::string HelpText();

// 串口命令监听任务（USB-Serial-JTAG，与日志共口的静默策略见 control_plane.h 头注释；
// 实现自 control_plane.cc 原样搬移）。
void StartSerialConsole();

}  // namespace control
}  // namespace host
}  // namespace rlcd_ui

#endif  // RLCD_UI_HOST_CONTROL_COMMAND_REGISTRY_H
