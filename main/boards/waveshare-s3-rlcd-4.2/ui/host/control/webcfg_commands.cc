// Web 配置域命令实现（工单 34 自 control_plane.cc 原样搬移：处理函数/回执文案/
// selftest 检查项/日志格式串逐字节不变；仅全局指针改为 control_context 访问器）。
#include "ui/host/control/webcfg_commands.h"

#include <esp_http_client.h>  // webcfg selftest（loopback 端到端）
#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <cstring>
#include <string>

#include "custom_lcd_display.h"  // NotifyUserActivity
#include "mcp_server.h"          // McpServer::AddTool / PropertyList
#include "ui/apps/webcfg_model.h"  // WebConfigModel（selftest 文本 key 读回）
#include "ui/apps/webcfg_page.h"   // WebConfigPage::kPageId（webcfg on 跳页）
#include "ui/framework/ui_router.h"
#include "ui/host/control/command_registry.h"
#include "ui/host/control/control_context.h"
#include "ui/host/control_plane.h"  // ReadSettingValue（selftest 值类分发核对）
#include "ui/host/device_services.h"  // DeviceSettings
#include "ui/host/web_config_server.h"  // Web 配置服务（工单 08）

#define TAG "ControlPlane"

namespace rlcd_ui {
namespace host {
namespace control {
namespace {

std::string HandleWebCfgOn() {
    std::string message;
    OpenWebConfig(&message);
    return message;
}

std::string HandleWebCfgOff() {
    if (!WebConfigServer::Instance().IsRunning()) {
        return "Web 配置服务未在运行";
    }
    WebConfigServer::Instance().Stop();  // 内部联动退出 webcfg 页
    return "Web 配置服务已关闭";
}

std::string HandleWebCfgStatus() {
    return WebConfigServer::Instance().StatusText();
}

// ---------- webcfg selftest（工单 08 设备端端到端自检） ----------
// LAN 空口路径受环境制约（共享真机/AP 策略，见工单 Comments），故经 lwIP loopback
// （CONFIG_LWIP_NETIF_LOOPBACK=y）让设备以 esp_http_client 向自身发真实 HTTP 请求，
// 端到端跑全链路：内嵌 HTML 送达 / JSON 快照 / 值类分发（与串口/MCP 同一函数）/
// 文本 key 契约落盘 / 日程未就绪降级 / WiFi 校验拒绝。结果逐条记日志。
void WebCfgSelfTestTask(void*) {
    int pass = 0;
    int fail = 0;
    auto check = [&pass, &fail](bool ok, const char* name, const std::string& detail) {
        if (ok) {
            ++pass;
        } else {
            ++fail;
        }
        ESP_LOGI(TAG, "selftest %s: %s | %s", ok ? "PASS" : "FAIL", name, detail.c_str());
    };

    const std::string base = WebConfigServer::Instance().GetUrl();
    if (base.empty()) {
        ESP_LOGE(TAG, "selftest: 无 URL（未连 WiFi）");
        vTaskDelete(nullptr);
        return;
    }
    const std::string host = base.substr(0, base.size() - 1);  // 去尾 '/'

    // 同步 HTTP 请求（loopback → 本机 httpd 任务处理）；返回状态码，-1 = 连接失败
    auto request = [&host](const char* method, const char* path, const char* body,
                           std::string* out_body) -> int {
        esp_http_client_config_t cfg = {};
        const std::string url = host + path;
        cfg.url = url.c_str();
        cfg.method = (std::strcmp(method, "POST") == 0) ? HTTP_METHOD_POST : HTTP_METHOD_GET;
        cfg.timeout_ms = 5000;
        cfg.buffer_size = 2048;
        esp_http_client_handle_t client = esp_http_client_init(&cfg);
        if (client == nullptr) {
            return -1;
        }
        const size_t body_len = (body != nullptr) ? std::strlen(body) : 0;
        int status = -1;
        if (esp_http_client_open(client, static_cast<int>(body_len)) == ESP_OK) {
            if (body_len > 0) {
                esp_http_client_set_header(client, "Content-Type", "application/json");
                esp_http_client_write(client, body, static_cast<int>(body_len));
            }
            esp_http_client_fetch_headers(client);
            status = esp_http_client_get_status_code(client);
            if (out_body != nullptr) {
                char buf[1024];
                int n = 0;
                while ((n = esp_http_client_read(client, buf,
                                                 static_cast<int>(sizeof(buf)) - 1)) > 0) {
                    buf[n] = '\0';
                    if (out_body->size() < 8000) {
                        out_body->append(buf);
                    }
                }
            }
        }
        esp_http_client_cleanup(client);
        return status;
    };

    // 1. 内嵌单文件配置页送达
    std::string html;
    const int s1 = request("GET", "/", nullptr, &html);
    check(s1 == 200 && html.find("RLCD 设备配置") != std::string::npos &&
              html.find("<!DOCTYPE html>") != std::string::npos,
          "GET / 内嵌页", "status=" + std::to_string(s1) + " bytes=" + std::to_string(html.size()));

    // 2. 全量快照 JSON
    std::string cfg;
    const int s2 = request("GET", "/api/config", nullptr, &cfg);
    check(s2 == 200 && cfg.find("\"settings\"") != std::string::npos &&
              cfg.find("\"calendar\"") != std::string::npos &&
              cfg.find("weather.api_key") != std::string::npos,
          "GET /api/config 快照", "status=" + std::to_string(s2));

    // 3. 值类分发：与串口/MCP 同一 ApplySettingKeyValue；改后读回再还原
    const std::string vol_before = rlcd_ui::host::ReadSettingValue("volume");
    std::string resp;
    const int s3 = request("POST", "/api/settings", R"({"key":"volume","value":"65"})", &resp);
    const bool applied = rlcd_ui::host::ReadSettingValue("volume") == "65";
    check(s3 == 200 && resp.find("\"ok\":true") != std::string::npos && applied,
          "POST /api/settings volume=65", "resp=" + resp.substr(0, 80));
    const std::string restore = R"({"key":"volume","value":")" + vol_before + R"("})";
    request("POST", "/api/settings", restore.c_str(), nullptr);

    // 4. 文本 key 契约：weather.city 落盘 ns=ui key=weather.city（工单 12 消费点）
    const std::string city_before =
        WebConfigModel::GetTextValue(DeviceSettings(), "weather.city");
    const int s4 = request("POST", "/api/text", R"({"key":"weather.city","value":"苏州"})", &resp);
    const bool city_ok =
        WebConfigModel::GetTextValue(DeviceSettings(), "weather.city") == "苏州";
    check(s4 == 200 && resp.find("\"ok\":true") != std::string::npos && city_ok,
          "POST /api/text weather.city=苏州", "resp=" + resp.substr(0, 80));
    const std::string city_restore =
        R"({"key":"weather.city","value":")" + city_before + R"("})";
    request("POST", "/api/text", city_restore.c_str(), nullptr);

    // 5. 日程端点：工单 10 合入后 Ready()=true 服务真实 NVS 日程；未接入的实现
    //    （Ready()=false）优雅降级——两种状态都要求 200 + ready/events 字段齐全
    std::string cal;
    const int s5 = request("GET", "/api/calendar", nullptr, &cal);
    check(s5 == 200 && cal.find("\"ready\"") != std::string::npos &&
              cal.find("\"events\"") != std::string::npos,
          "GET /api/calendar 端点", "resp=" + cal.substr(0, 80));

    // 6. WiFi 校验：空 SSID 拒绝（不触发重连）
    const int s6 = request("POST", "/api/wifi", R"({"ssid":"","password":""})", &resp);
    check(s6 == 200 && resp.find("\"ok\":false") != std::string::npos,
          "POST /api/wifi 空SSID拒绝", "resp=" + resp.substr(0, 80));

    // 7. 固件信息
    std::string info;
    const int s7 = request("GET", "/api/info", nullptr, &info);
    check(s7 == 200 && info.find("\"version\"") != std::string::npos,
          "GET /api/info", "resp=" + info.substr(0, 80));

    ESP_LOGI(TAG, "selftest 完成: pass=%d fail=%d", pass, fail);
    vTaskDelete(nullptr);
}

std::string HandleWebCfgSelftest() {
    std::string message;
    if (!WebConfigServer::Instance().IsRunning()) {
        if (!WebConfigServer::Instance().Start(&message)) {
            return message;
        }
    }
    if (xTaskCreate(WebCfgSelfTestTask, "webcfg_selftest", 6144, nullptr, 3, nullptr) != pdPASS) {
        return "selftest 任务创建失败";
    }
    return "selftest 已启动（逐条结果见日志 selftest PASS/FAIL）";
}

// 串口 `webcfg on|off|status|selftest` 分发（不带参数 = status，与 screen 命令同款约定）
std::string HandleWebCfg(const std::string& arg) {
    const std::string sub = TrimLower(arg);
    if (sub.empty() || sub == "status") {
        return HandleWebCfgStatus();
    }
    if (sub == "on" || sub == "open" || sub == "start") {
        return HandleWebCfgOn();
    }
    if (sub == "off" || sub == "close" || sub == "stop") {
        return HandleWebCfgOff();
    }
    if (sub == "selftest") {
        return HandleWebCfgSelftest();
    }
    return "未知子命令：'" + sub + "'。用法: webcfg on|off|status|selftest";
}

// help 片段（与拆分前 HelpText 对应段逐字节一致）
const char* WebCfgHelpFragment() {
    return " | webcfg on|off|status|selftest（Web 配置服务，工单 08）";
}

}  // namespace

// Web 配置开启（工单 08）：三入口（串口 webcfg on / MCP self.webconfig.open /
// 设置页 textcfg 动作）共用——启动 HTTP 服务 + 跳转 webcfg 框架页（URL+二维码）。
bool OpenWebConfig(std::string* message) {
    if (!WebConfigServer::Instance().Start(message)) {
        return false;  // message 已由 Start 填失败原因（如未连 WiFi）
    }
    if (Display() != nullptr) {
        Display()->NotifyUserActivity();
    }
    if (Router() != nullptr) {
        Router()->NavigateTo(WebConfigPage::kPageId);  // 投递语义，任意线程安全
    }
    return true;
}

void RegisterWebCfgCommands() {
    RegisterCommand("webcfg", HandleWebCfg, false);
    RegisterHelpFragment(WebCfgHelpFragment());
}

void RegisterWebCfgMcpTools() {
    auto& mcp_server = McpServer::GetInstance();

    // ===== Web 配置页（工单 08）：按需开启的设备端 HTTP 配置入口 =====
    // spec 用户故事 39："打开网页配置" → 屏幕显示 URL + 二维码，手机扫码直达。
    mcp_server.AddTool("self.webconfig.open",
        "Open the on-device web configuration page: starts a LAN-only HTTP server "
        "and shows the URL + QR code on the e-ink screen so the user can scan and "
        "configure the device (WiFi credentials, weather API key/host/city, world "
        "clock cities, volume/contrast/timezone, calendar, reboot) from a phone.\n"
        "Use when user says: '打开网页配置', '打开Web配置', '我要用手机改设置', "
        "'open web config', 'open the config page'.\n"
        "The server auto-closes after 10 minutes without requests. LAN only, no auth.\n"
        "Equivalent serial command: webcfg on. Use self.settings.set(textcfg,'open') "
        "for the same effect.",
        PropertyList(),
        [](const PropertyList&) -> ReturnValue {
            std::string result = HandleWebCfgOn();
            ESP_LOGI(TAG, "MCP self.webconfig.open -> %s", result.c_str());
            return result;
        });
}

}  // namespace control
}  // namespace host
}  // namespace rlcd_ui
