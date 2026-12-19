#ifndef RLCD_UI_HOST_CONTROL_CONTROL_CONTEXT_H
#define RLCD_UI_HOST_CONTROL_CONTROL_CONTEXT_H

// 控制面内部共享上下文（工单 34 域拆分自 control_plane.cc，行为逐字节不变）：
// 原单文件里的三个全局指针（display/router/registry）与小工具函数收敛到本模块，
// 各域命令模块（nav/settings/weather/...）经访问器只读访问。
//
// 内部头：仅供 ui/host/control/* 与 control_plane.cc include，不属对外 API；
// 对外契约不变（见 ui/host/control_plane.h）。
#include <string>

class CustomLcdDisplay;

namespace rlcd_ui {

class PageRegistry;
class UiRouter;

namespace host {
namespace control {

// 仅由 InitializeControlPlane 调用一次；此后各访问器只读（任意线程可调）。
void SetContext(CustomLcdDisplay* display, UiRouter* router, PageRegistry* registry);
CustomLcdDisplay* Display();
UiRouter* Router();
PageRegistry* Registry();

// ---------- 小工具（原 control_plane.cc 匿名命名空间同款实现） ----------

// 去首尾空白 + 全部转小写（命令名/子命令/枚举值参数用）。
std::string TrimLower(const std::string& s);

// 原始行去掉首尾空白后、首个空格之后的参数（保留大小写：settings 命令的
// POSIX TZ 串如 PST8PDT / GMT0BST 大小写敏感，不能走 TrimLower）。
std::string RawArgOf(const char* line);

// 仅去首尾空白（保留大小写：城市名/URL/日程内容等原文参数）。
std::string TrimArg(const std::string& s);

// 已注册页面 id 列表（注册顺序 = 主菜单顺序）；运行期只读，任意线程可查。
std::string PageIdList();

}  // namespace control
}  // namespace host
}  // namespace rlcd_ui

#endif  // RLCD_UI_HOST_CONTROL_CONTROL_CONTEXT_H
