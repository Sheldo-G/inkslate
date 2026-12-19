// 串口文本命令注册表 + help 组装 + 串口监听任务（工单 34 域拆分，
// Dispatch/SerialListenTask/StartSerialConsole 逻辑自 control_plane.cc 原样搬移）。
#include "ui/host/control/command_registry.h"

#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <driver/usb_serial_jtag.h>

#include <cstddef>
#include <cstdint>
#include <vector>

#include "ui/apps/settings_model.h"  // HelpText 尾段（设置项清单）
#include "ui/host/control/control_context.h"

#define TAG "ControlPlane"

namespace rlcd_ui {
namespace host {
namespace control {
namespace {

struct Command {
    const char* name;      // 命令名（小写；整行 TrimLower 后首 token 精确匹配）
    TextHandler handler;   // 处理函数
    bool raw_arg;          // true = 处理函数收 RawArgOf(原始行)（保留大小写）
};

// 函数级 static：注册发生在 InitializeControlPlane 单线程阶段，运行期只读。
std::vector<Command>& CommandTable() {
    static std::vector<Command> table;
    return table;
}

std::vector<const char*>& HelpFragmentList() {
    static std::vector<const char*> fragments;
    return fragments;
}

std::string CmdHelp(const std::string& arg) {
    (void)arg;
    return HelpText();
}

// ---------- 串口命令监听（USB-Serial-JTAG，与日志共口的静默策略见 control_plane.h） ----------

constexpr int kSerialRxRingBytes = 1024;
constexpr size_t kMaxLineLen = 127;
constexpr uint32_t kSerialTaskStack = 4096;

void SerialListenTask(void*) {
    static char line[kMaxLineLen + 1];
    size_t len = 0;
    uint8_t chunk[64];
    while (true) {
        int n = usb_serial_jtag_read_bytes(chunk, sizeof(chunk), portMAX_DELAY);
        for (int i = 0; i < n; ++i) {
            const char c = static_cast<char>(chunk[i]);
            if (c == '\n' || c == '\r') {
                if (len > 0) {
                    line[len] = '\0';
                    len = 0;
                    // 命令与结果都走日志通道：串口抓取工具（rlcd_serial_capture.py）可完整留痕
                    ESP_LOGI(TAG, "CMD> %s", line);
                    const std::string reply = Dispatch(line);
                    ESP_LOGI(TAG, "%s", reply.c_str());
                }
                continue;
            }
            if (len < kMaxLineLen) {
                line[len++] = c;
            } else {
                len = 0;  // 超长行（粘贴的二进制/乱码）：整行丢弃
            }
        }
    }
}

}  // namespace

void RegisterCommand(const char* name, TextHandler handler, bool raw_arg) {
    CommandTable().push_back(Command{name, handler, raw_arg});
}

void RegisterHelpFragment(const char* fragment) {
    HelpFragmentList().push_back(fragment);
}

void RegisterCoreCommands() {
    RegisterCommand("help", CmdHelp, false);
}

// help 尾段（status/help 词条 + 动态页面/设置项清单；与拆分前 HelpText 尾部逐字节一致）
std::string HelpFragmentTail() {
    return " | status（状态） | help。可用页面: " + PageIdList() +
           "。设置项: " + SettingsModel::KeysList();
}

std::string HelpText() {
    std::string out;
    for (const char* fragment : HelpFragmentList()) {
        out += fragment;
    }
    return out + HelpFragmentTail();
}

std::string Dispatch(const char* line) {
    if (line == nullptr) {
        return "空命令";
    }
    const std::string trimmed = TrimLower(line);
    if (trimmed.empty()) {
        return "空命令";
    }
    const size_t space = trimmed.find(' ');
    const std::string cmd = trimmed.substr(0, space);
    const std::string arg = (space == std::string::npos) ? "" : trimmed.substr(space + 1);

    // 注册表线性查找（命令名互不重复，命中即分发 = 原 if 链语义）
    for (const Command& command : CommandTable()) {
        if (cmd == command.name) {
            return command.handler(command.raw_arg ? RawArgOf(line) : arg);
        }
    }
    return "未知命令：'" + cmd + "'。输入 help 查看用法";
}

void StartSerialConsole() {
    if (usb_serial_jtag_is_driver_installed()) {
        ESP_LOGW(TAG, "usb_serial_jtag 驱动已被占用，串口命令监听跳过");
        return;
    }
    usb_serial_jtag_driver_config_t drv_cfg = {
        .tx_buffer_size = 256,  // 回执全走日志通道，不用驱动 TX；置最小合理值
        .rx_buffer_size = kSerialRxRingBytes,
    };
    esp_err_t err = usb_serial_jtag_driver_install(&drv_cfg);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "usb_serial_jtag 驱动安装失败(%s)，串口命令不可用", esp_err_to_name(err));
        return;
    }
    if (xTaskCreate(SerialListenTask, "ui_console", kSerialTaskStack, nullptr, 2, nullptr) !=
        pdPASS) {
        ESP_LOGW(TAG, "串口命令监听任务创建失败");
        return;
    }
    ESP_LOGI(TAG, "串口命令监听已启动（USB-Serial-JTAG 与日志共口）: screen <页面> / back / status / help");
}

}  // namespace control
}  // namespace host
}  // namespace rlcd_ui
