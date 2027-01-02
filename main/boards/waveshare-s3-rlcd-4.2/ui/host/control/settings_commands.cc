// 设置域命令实现（工单 34 自 control_plane.cc 原样搬移：处理函数/回执文案/
// MCP 工具描述/日志格式串逐字节不变；仅全局指针改为 control_context 访问器）。
#include "ui/host/control/settings_commands.h"

#include <esp_log.h>

#include <cstdio>
#include <string>

#include "custom_lcd_display.h"  // NotifyUserActivity
#include "mcp_server.h"          // McpServer::AddTool / PropertyList
#include "ui/apps/settings_model.h"
#include "ui/host/control/command_registry.h"
#include "ui/host/control/control_context.h"
#include "ui/host/control/webcfg_commands.h"  // OpenWebConfig（textcfg 动作项）
#include "ui/host/control_plane.h"  // ApplySettingKeyValue / ReadSettingValue 公开声明
#include "ui/host/device_services.h"  // DeviceSettings / DeviceAudio / DeviceSystem

#define TAG "ControlPlane"

namespace rlcd_ui {
namespace host {
namespace control {
namespace {

// ---------- 设置读写（工单 07）：MCP self.settings.get/set 与串口 settings 共用 ----------
//
// 值类 key 的校验/持久化复用 SettingsModel（与设置页 UI 完全同一套值域与落盘
// 契约，spec 用户故事 43"三种入口同一分发函数"）；落盘后经 DeviceSystem()->
// ApplySetting 即时生效（对比度 VCOM / 菜单排布投递 UI 线程；时区 setenv+tzset）。
// 动作类 key（wifi/sdcard/textcfg）在此执行硬件动作；信息类 key（sysinfo/version）
// 只读，数据源与 self.system.info 一致（DeviceSystemControl::GetSystemInfo）。

// 进程内共享的校验模型（无状态缓存：值每次现读 NVS/AudioControl，线程安全）
SettingsModel& SharedSettingsModel() {
    static SettingsModel model(DeviceSettings(), DeviceAudio());
    return model;
}

std::string FormatSysinfo() {
    SystemInfoSnapshot s = DeviceSystem()->GetSystemInfo();
    const int heap_pct = s.heap_total_kb > 0
                             ? static_cast<int>(s.heap_used_kb * 100 / s.heap_total_kb) : 0;
    const int psram_pct = s.psram_total_kb > 0
                              ? static_cast<int>(s.psram_used_kb * 100 / s.psram_total_kb) : 0;
    char buf[320];
    std::snprintf(buf, sizeof(buf),
                  "CPU %uMHz | 运行 %uh%02umin | SRAM %d/%dKB (%d%%) | PSRAM %d/%dKB (%d%%)"
                  " | 电池 %d%% (%s) | WiFi %s",
                  static_cast<unsigned>(s.cpu_freq_mhz),
                  static_cast<unsigned>(s.uptime_seconds / 3600),
                  static_cast<unsigned>((s.uptime_seconds % 3600) / 60),
                  static_cast<int>(s.heap_used_kb), static_cast<int>(s.heap_total_kb), heap_pct,
                  static_cast<int>(s.psram_used_kb), static_cast<int>(s.psram_total_kb), psram_pct,
                  s.battery_percent, s.battery_charging ? "充电中" : "放电中",
                  s.wifi_status.c_str());
    return buf;
}

std::string HandleSettingsGet(const std::string& raw_key) {
    const std::string key = TrimLower(raw_key);
    if (key.empty()) {
        // 不带参数：列出全部值类设置（动作/信息类只标注类别）
        std::string out = "当前设置: ";
        for (size_t i = 0; i < SettingsModel::kEntryCount; ++i) {
            const auto& e = SettingsModel::kEntries[i];
            if (i > 0) out += " | ";
            out += e.key;
            out += "=";
            if (e.kind == SettingsModel::Kind::kInt || e.kind == SettingsModel::Kind::kChoice) {
                out += SharedSettingsModel().GetValueAsString(e.key);
            } else if (e.kind == SettingsModel::Kind::kAction) {
                out += "(动作)";
            } else {
                out += "(只读信息)";
            }
        }
        return out;
    }
    if (key == "sysinfo") {
        return FormatSysinfo();
    }
    if (key == "version") {
        const SystemInfoSnapshot s = DeviceSystem()->GetSystemInfo();
        return "固件版本 v" + s.firmware_version + " | Waveshare ESP32-S3-RLCD-4.2 | 400x300 1-bit 反射屏";
    }
    const SettingsModel::Entry* entry = SettingsModel::FindEntry(key.c_str());
    if (entry == nullptr) {
        return "未知设置项：'" + key + "'。可用: " + SettingsModel::KeysList();
    }
    if (entry->kind == SettingsModel::Kind::kAction) {
        return std::string(key) + " 为动作项，用 settings set " + key +
               " <值> 触发（如 wifi reconfig|disconnect / sdcard remount / textcfg open）";
    }
    return key + "=" + SharedSettingsModel().GetValueAsString(key.c_str());
}

// 动作/值类 key 的统一分发实现见文件底部 ApplySettingKeyValue（公开接口，
// Web 配置页 HTTP 端点与串口/MCP 共用，spec 用户故事 43）。

std::string HandleSettingsSet(const std::string& arg) {
    // arg = "<key> <value...>"（value 保留原始大小写：POSIX TZ 串大小写敏感）
    const size_t space = arg.find(' ');
    if (space == std::string::npos) {
        return "用法: settings set <key> <值>。设置项: " + SettingsModel::KeysList();
    }
    std::string message;
    rlcd_ui::host::ApplySettingKeyValue(arg.substr(0, space).c_str(), arg.substr(space + 1).c_str(),
                                        &message);
    return message;
}

// 串口 `settings` 子命令分发（arg 保留原始大小写）
std::string HandleSettings(const std::string& arg) {
    const size_t space = arg.find(' ');
    const std::string sub = TrimLower(space == std::string::npos ? arg : arg.substr(0, space));
    const std::string rest = (space == std::string::npos) ? "" : arg.substr(space + 1);
    if (sub.empty() || sub == "get") {
        return HandleSettingsGet(rest);
    }
    if (sub == "set") {
        return HandleSettingsSet(rest);
    }
    // 允许 `settings <key>` 直查单项（与 get 等价）
    return HandleSettingsGet(arg);
}

// help 片段（与拆分前 HelpText 对应段逐字节一致）
const char* SettingsHelpFragment() {
    return " | settings [get <key>|set <key> <值>]（设置读写；不带参数=列出全部）";
}

}  // namespace

void RegisterSettingsCommands() {
    RegisterCommand("settings", HandleSettings, true);  // 参数保留原始大小写
    RegisterHelpFragment(SettingsHelpFragment());
}

void RegisterSettingsMcpTools() {
    auto& mcp_server = McpServer::GetInstance();

    // ===== 设置读写（工单 07）：key 枚举与取值范围写进描述 =====
    // spec 用户故事 13/16：'音量大一点''改成 24 小时制'——AI 需要读得到值域才能
    // 准确填参；相对语义（大一点）先 get 现值再 set 计算后的绝对值。
    mcp_server.AddTool("self.settings.get",
        "Get device setting value(s), persisted in NVS.\n"
        "Use when user asks: '当前音量多少', '看下设置', 'what is the contrast'.\n"
        "For relative changes ('音量大一点') get the current value first, then call "
        "self.settings.set with the computed absolute value.\n"
        "Args:\n"
        "  `key`: one of: volume (int 0-100), contrast (int 13-21, e-ink VCOM, default 17), "
        "menu_layout ('slide'|'grid'), timezone (POSIX TZ string e.g. 'CST-8'), "
        "hour_format ('24'|'12'), sysinfo (read-only: CPU/memory/battery/WiFi), "
        "version (read-only: firmware version). "
        "Empty string lists all settings.",
        PropertyList({
            Property("key", kPropertyTypeString, std::string("")),
        }),
        [](const PropertyList& properties) -> ReturnValue {
            std::string key;
            try {
                key = properties["key"].value<std::string>();
            } catch (...) {
                key = "";
            }
            std::string result = HandleSettingsGet(key);
            ESP_LOGI(TAG, "MCP self.settings.get('%s') -> %s", key.c_str(), result.c_str());
            return result;
        });

    mcp_server.AddTool("self.settings.set",
        "Set a device setting; persisted to NVS and applied immediately.\n"
        "Use when user says: '音量设为80/音量大一点', '对比度调高一点', '改成24小时制', "
        "'菜单换成网格排布', '时区改成日本', '重新配网', '断开WiFi', '重新挂载SD卡'.\n"
        "Args:\n"
        "  `key`: volume | contrast | menu_layout | timezone | hour_format | wifi | sdcard "
        "| textcfg\n"
        "  `value` (per key):\n"
        "    volume: integer 0-100 (out-of-range values are clamped)\n"
        "    contrast: integer 13-21 (e-ink VCOM, higher = darker, default 17)\n"
        "    menu_layout: 'slide' | 'grid'\n"
        "    timezone: 'CST-8'(中国) 'JST-9'(日本) 'KST-9'(韩国) 'PST8PDT'(美西) "
        "'MST7MDT'(美山) 'CST6CDT'(美中) 'EST5EDT'(美东) 'UTC0', or any POSIX TZ string\n"
        "    hour_format: '24' | '12'\n"
        "    wifi: action, 'reconfig' (start provisioning hotspot) | 'disconnect' "
        "(stop, keep credentials)\n"
        "    sdcard: action, 'remount'\n"
        "    textcfg: action, 'open' (open the on-device web config page; preferred for "
        "WiFi password / weather API key / city names and other text settings)\n"
        "For relative requests ('大一点'), call self.settings.get first and set the "
        "computed absolute value (e.g. volume 70 -> set 80).",
        PropertyList({
            Property("key", kPropertyTypeString),
            Property("value", kPropertyTypeString),
        }),
        [](const PropertyList& properties) -> ReturnValue {
            std::string key, value;
            try {
                key = properties["key"].value<std::string>();
                value = properties["value"].value<std::string>();
            } catch (...) {
                return std::string("缺少参数：需要 key 与 value");
            }
            std::string result;
            // 工单 72：语音 MCP 触发 textcfg=open 走确认浮框（不自启 httpd、
            // 不自动退对话），与 self.webconfig.open 保持一致；串口 settings set
            // textcfg open 仍走 ApplySettingKeyValue 直启。
            if (TrimLower(key) == "textcfg" && TrimLower(value) == "open") {
                RequestWebConfigConfirmFromMcp(&result);
            } else {
                result = HandleSettingsSet(key + " " + value);
            }
            ESP_LOGI(TAG, "MCP self.settings.set('%s','%s') -> %s",
                     key.c_str(), value.c_str(), result.c_str());
            return result;
        });
}

}  // namespace control

// ===== Web 配置页共用分发（工单 08，公开接口见 control_plane.h） =====
// 串口 `settings set`、MCP self.settings.set、Web 配置页 POST /api/settings
// 三通道**同一函数**（spec 用户故事 43）。key 大小写不敏感；value 保留原始
// 大小写（POSIX TZ 串大小写敏感）。
bool ApplySettingKeyValue(const char* raw_key, const char* raw_value,
                          std::string* message) {
    auto set_msg = [message](const std::string& m) {
        if (message != nullptr) *message = m;
    };
    const std::string key = control::TrimLower(raw_key != nullptr ? raw_key : "");
    const std::string value = (raw_value != nullptr) ? raw_value : "";
    const SettingsModel::Entry* entry = SettingsModel::FindEntry(key.c_str());
    if (entry == nullptr) {
        set_msg("未知设置项：'" + key + "'。可用: " + SettingsModel::KeysList());
        return false;
    }
    if (entry->kind == SettingsModel::Kind::kInfo) {
        set_msg(key + " 为只读信息项（用 settings get " + key + " 查询）");
        return false;
    }
    if (control::Display() != nullptr) {
        control::Display()->NotifyUserActivity();
    }

    // 动作项：校验选项后执行（WiFi 配网/断开、SD 重挂载、Web 配置开启）
    if (entry->kind == SettingsModel::Kind::kAction) {
        int matched = -1;
        for (size_t i = 0; i < entry->option_count; ++i) {
            if (control::TrimLower(value) == entry->options[i].value) {
                matched = static_cast<int>(i);
                break;
            }
        }
        if (matched < 0) {
            std::string opts;
            for (size_t i = 0; i < entry->option_count; ++i) {
                if (!opts.empty()) opts += "|";
                opts += entry->options[i].value;
            }
            set_msg("动作 '" + value + "' 无效。" + key + " 可用: " + opts);
            return false;
        }
        const std::string action = entry->options[matched].value;
        if (key == "wifi" && action == "reconfig") {
            DeviceSystem()->WifiReconfigure();
            set_msg("WiFi 重新配网已触发（热点配网，请用手机连接）");
            return true;
        }
        if (key == "wifi" && action == "disconnect") {
            DeviceSystem()->WifiDisconnect();
            set_msg("WiFi 已断开（凭据保留）");
            return true;
        }
        if (key == "sdcard" && action == "remount") {
            std::string result;
            const bool ok = DeviceSystem()->RemountSdcard(&result);
            set_msg(result);
            return ok;
        }
        if (key == "textcfg" && action == "open") {
            // 工单 08：设置页"打开 Web 配置"条目与串口/MCP 同分发
            return control::OpenWebConfig(message);
        }
        set_msg("未知动作");
        return false;
    }

    // 值类项：模型统一校验+落盘（与设置页 UI 同一套），随后即时生效
    std::string error;
    if (!control::SharedSettingsModel().SetValueFromString(key.c_str(), value.c_str(), &error)) {
        set_msg("设置失败: " + error);
        return false;
    }
    DeviceSystem()->ApplySetting(key.c_str());
    set_msg("已设置 " + key + "=" + control::SharedSettingsModel().GetValueAsString(key.c_str()) +
            "（已持久化并生效）");
    return true;
}

std::string ReadSettingValue(const char* key) {
    return control::SharedSettingsModel().GetValueAsString(key != nullptr ? key : "");
}

}  // namespace host
}  // namespace rlcd_ui
