#ifndef RLCD_UI_HOST_CONTROL_PLANE_H
#define RLCD_UI_HOST_CONTROL_PLANE_H

// 控制面（工单 04 首版；后续工单在此扩展 settings/weather/calendar/webcfg 通道）：
// MCP 语音工具与串口命令收敛到同一个 UiRouter 投递入口，与实体按键行为完全一致
// （spec 用户故事 43：语音、串口、按键三种入口走同一个分发函数）。
//
// - MCP：`self.ui.navigate(page)` / `self.ui.back`。回调运行在协议接收线程，
//   只做注册表校验 + 投递（NavigateTo/GoBack 皆投递语义），绝不直接触 LVGL；
//   线程安全由 UiRouter 的 executor（Application::Schedule + 显示锁）保证。
// - 串口：`screen <page>` / `back` / `status` / `help`。
//   共存决策（本板 USB-Serial-JTAG 口同时是日志口，sdkconfig 为
//   primary=UART0 + secondary=USB_SERIAL_JTAG）：esp_console REPL 仅在
//   primary console 为 USB-JTAG 时可用（IDF 约束），且不必要地引入 linenoise；
//   故自写静默行监听——RX 走 usb_serial_jtag 驱动环形缓冲，输出全走日志通道
//   （ESP_LOGI "CMD> ..." + 结果行），命令与回显都留在串口抓取日志里，
//   与日志输出天然共存、不回显字符、不打扰 idf.py 之外的日志分析脚本。
//
// 本文件属 host 层：允许依赖 xiaozhi 核心头；framework/apps 绝不 include 它。
#include <string>

class CustomLcdDisplay;

namespace rlcd_ui {

class PageRegistry;
class UiRouter;

namespace host {

// 由 ui_host::Initialize 末尾调用（幂等，仅第一次生效）：
// 注册 MCP 工具 + 启动串口命令监听任务。
void InitializeControlPlane(CustomLcdDisplay* display, UiRouter* router,
                            PageRegistry* registry);

// 文本命令分发（串口监听调用；预留 Web 配置页动作等未来文本通道复用）：
// 解析一行命令 → 校验 → 经同一 UiRouter 投递入口执行 → 返回可读结果串。
// 支持：screen [page] / navigate <page> / back / webcfg on|off|status / status / help。
// 线程安全：任意线程可调（内部只做注册表只读查询 + 投递）。
std::string DispatchTextCommand(const char* line);

// ===== Web 配置页共用分发（工单 08） =====
// HTTP 端点与串口 `settings set` / MCP self.settings.set 走**同一**校验+落盘+
// 即时生效函数（spec 用户故事 43）。key 大小写不敏感，value 保留原始大小写
// （POSIX TZ 串大小写敏感）。message 收可读结果文案（成功/失败原因）。
// 线程安全：任意线程可调（值写 NVS/codec；UI 动作经 PostTask 投递）。
bool ApplySettingKeyValue(const char* key, const char* value, std::string* message);

// 值类设置 key 的当前值字符串（volume 活读 codec；动作/信息/未知 key 返回 ""）。
std::string ReadSettingValue(const char* key);

}  // namespace host
}  // namespace rlcd_ui

#endif  // RLCD_UI_HOST_CONTROL_PLANE_H
