// Web 配置域命令实现（工单 34 自 control_plane.cc 原样搬移：处理函数/回执文案/
// selftest 检查项/日志格式串逐字节不变；仅全局指针改为 control_context 访问器）。
#include "ui/host/control/webcfg_commands.h"

#include <esp_http_client.h>  // webcfg selftest（loopback 端到端）
#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <cstring>
#include <string>

#include "application.h"             // 工单 72：查询对话活跃态
#include "custom_lcd_display.h"      // NotifyUserActivity
#include "mcp_server.h"              // McpServer::AddTool / PropertyList
#include "ui/apps/webcfg_model.h"    // WebConfigModel（selftest 文本 key 读回）
#include "ui/apps/webcfg_page.h"     // WebConfigPage::kPageId（webcfg on 跳页）
#include "ui/framework/confirm_modal_model.h"  // 工单 72：入口策略与确认浮框请求
#include "ui/framework/ui_router.h"
#include "ui/host/control/command_registry.h"
#include "ui/host/control/control_context.h"
#include "ui/host/control_plane.h"   // ReadSettingValue（selftest 值类分发核对）
#include "ui/host/device_services.h" // DeviceSettings
#include "ui/host/ui_host.h"         // PostShowConfirm（工单 72）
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

// ---------- webcfg selftest（工单 08 设备端端到端自检；工单 60 扩为持证契约） ----------
// LAN 空口路径受环境制约（共享真机/AP 策略，见工单 Comments），故经 lwIP loopback
// （CONFIG_LWIP_NETIF_LOOPBACK=y）让设备以 esp_http_client 向自身发真实 HTTP 请求，
// 端到端跑全链路：内嵌 HTML 送达 / JSON 快照 / 值类分发（与串口/MCP 同一函数）/
// 文本 key 契约落盘 / 日程未就绪降级 / WiFi 校验拒绝。结果逐条记日志。
//
// 工单 60（票 32 契约适配）：selftest **持 token**（不开豁免通道）——豁免 = 生产
// 代码里多一条"无 token 也放行"的分支，正是加固要消灭的东西；改走
// WebConfigServer::SessionToken() 取本窗口令牌拼 `?t=`，与手机扫码同一持证形态。
// 并新增三组反向断言（真机自证闸门生效）：① 无/错 token 的读与改一律 403 且状态
// 零改动；② `GET /` 静态页豁免（200，零秘密）；③ GET 响应 Key 掩码（原值零出现）
// 与非官方 host 拒写（NVS 零改动）。落档见 ADR-0002 与 ui/README §2.12。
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
    // 工单 60：本服务窗口的会话令牌（空 = 降级窗口，API 全拒 → 下方持证项会 FAIL
    // 并暴露异常，属期望行为：真机 Start 恒发 token）
    const std::string token = WebConfigServer::Instance().SessionToken();

    // 同步 HTTP 请求（loopback → 本机 httpd 任务处理）；返回状态码，-1 = 连接失败。
    // with_token=false → 完全不带 ?t=（未持证对端形态）；token_override 非空 →
    // 带指定值（错令牌形态）。
    auto request = [&host, &token](const char* method, const char* path, const char* body,
                                   std::string* out_body, bool with_token = true,
                                   const char* token_override = nullptr) -> int {
        esp_http_client_config_t cfg = {};
        std::string url = host + path;
        const std::string presented = (token_override != nullptr) ? token_override
                                     : (with_token ? token : std::string());
        if (!presented.empty()) {
            url += "?t=" + presented;
        }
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

    // 1. 内嵌单文件配置页送达（**无 token**：静态页是唯一豁免端点，零秘密）
    std::string html;
    const int s1 = request("GET", "/", nullptr, &html, /*with_token=*/false);
    check(s1 == 200 && html.find("RLCD 设备配置") != std::string::npos &&
              html.find("<!DOCTYPE html>") != std::string::npos,
          "GET / 内嵌页（无 token 豁免）",
          "status=" + std::to_string(s1) + " bytes=" + std::to_string(html.size()));

    // 2. 全量快照 JSON（持证）
    std::string cfg;
    const int s2 = request("GET", "/api/config", nullptr, &cfg);
    check(s2 == 200 && cfg.find("\"settings\"") != std::string::npos &&
              cfg.find("\"calendar\"") != std::string::npos &&
              cfg.find("weather.api_key") != std::string::npos,
          "GET /api/config 快照（持证）", "status=" + std::to_string(s2));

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

    // ===== 工单 60 新增：token 闸门 / 掩码 / host 白名单 真机自证 =====

    // 8. 无 token 读敏感 = 403（响应体零配置数据）
    std::string noauth;
    const int s8 = request("GET", "/api/config", nullptr, &noauth, /*with_token=*/false);
    check(s8 == 403 && noauth.find("\"ok\":false") != std::string::npos &&
              noauth.find("token_required") != std::string::npos &&
              noauth.find("\"settings\"") == std::string::npos,
          "无 token GET /api/config = 403", "status=" + std::to_string(s8));

    // 9. 无 token 改状态 = 403 且 NVS 零改动（音量保持原值）
    const std::string vol_now = rlcd_ui::host::ReadSettingValue("volume");
    const int s9 = request("POST", "/api/settings", R"({"key":"volume","value":"5"})",
                           &resp, /*with_token=*/false);
    check(s9 == 403 && rlcd_ui::host::ReadSettingValue("volume") == vol_now,
          "无 token POST /api/settings = 403（状态零改动）",
          "status=" + std::to_string(s9) + " volume=" +
              rlcd_ui::host::ReadSettingValue("volume"));

    // 10. 错 token（形态合法、值不符）= 403
    const int s10 = request("GET", "/api/config", nullptr, &resp, true, "ffffffffffff");
    check(s10 == 403, "错 token GET /api/config = 403", "status=" + std::to_string(s10));

    // 11. Key 掩码（S-05）：持证 GET 响应**零原值** + 掩码形/configured 就位
    const std::string raw_key =
        WebConfigModel::GetTextValue(DeviceSettings(), "weather.api_key");
    const std::string masked = WebConfigModel::MaskSecret(raw_key);
    const bool mask_ok = raw_key.empty()
        ? cfg.find("\"configured\":false") != std::string::npos
        : (cfg.find(raw_key) == std::string::npos && !masked.empty() &&
           cfg.find(masked) != std::string::npos &&
           cfg.find("\"configured\":true") != std::string::npos);
    check(mask_ok, "GET /api/config Key 掩码（原值零出现）",
          std::string("configured=") + (raw_key.empty() ? "false" : "true") +
              " masked=" + masked + " rawlen=" + std::to_string(raw_key.size()));

    // 12. host 白名单（S-06 配置面写入闸）：非官方域拒写 + NVS 零改动
    const std::string host_before =
        WebConfigModel::GetTextValue(DeviceSettings(), "weather.api_host");
    const int s12 = request("POST", "/api/text",
                            R"({"key":"weather.api_host","value":"evil.self-signed.example"})",
                            &resp);
    check(s12 == 200 && resp.find("\"ok\":false") != std::string::npos &&
              WebConfigModel::GetTextValue(DeviceSettings(), "weather.api_host") == host_before,
          "POST /api/text 非官方 host 拒绝（NVS 零改动）", "resp=" + resp.substr(0, 90));

    // 13. host 白名单放行 + 归一化（scheme/大小写/路径剥离）；随后还原原值
    const int s13 = request("POST", "/api/text",
                            R"({"key":"weather.api_host",)"
                            R"("value":"https://Test.QWeatherAPI.com/x"})", &resp);
    const std::string host_after =
        WebConfigModel::GetTextValue(DeviceSettings(), "weather.api_host");
    check(s13 == 200 && resp.find("\"ok\":true") != std::string::npos &&
              host_after == "test.qweatherapi.com",
          "POST /api/text 官方 host 放行+归一化", "stored=" + host_after);
    const std::string host_restore =
        R"({"key":"weather.api_host","value":")" + host_before + R"("})";
    request("POST", "/api/text", host_restore.c_str(), nullptr);

    ESP_LOGI(TAG, "selftest 完成: pass=%d fail=%d（含工单 60 token/掩码/白名单 6 项）",
             pass, fail);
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
    return "selftest 已启动（13 项逐条结果见日志 selftest PASS/FAIL；"
           "含工单 60 token 闸门/Key 掩码/host 白名单反向断言）";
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

// Web 配置直启（串口 webcfg on / selftest / 确认浮框 on_confirm）：
// 启动 HTTP 服务（内部自动退出语音会话+暂停唤醒词）+ 跳转 webcfg 框架页。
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

bool RequestWebConfigConfirmFromMcp(std::string* message) {
    auto set_msg = [message](const std::string& m) {
        if (message != nullptr) {
            *message = m;
        }
    };
    auto& srv = WebConfigServer::Instance();
    if (srv.IsRunning()) {
        if (Display() != nullptr) {
            Display()->NotifyUserActivity();
        }
        if (Router() != nullptr) {
            Router()->NavigateTo(WebConfigPage::kPageId);
        }
        set_msg("Web 配置已在运行: " + srv.GetUrl());
        return true;
    }
    if (srv.GetUrl().empty()) {
        set_msg("未连接 WiFi，无法开启 Web 配置（请先完成配网）");
        return false;
    }
    if (Display() != nullptr) {
        Display()->NotifyUserActivity();
    }
    const auto state = Application::GetInstance().GetDeviceState();
    const bool dialogue_active = (state == kDeviceStateListening ||
                                  state == kDeviceStateSpeaking ||
                                  state == kDeviceStateConnecting);
    if (DecideWebCfgStart(WebCfgTriggerSource::kVoiceMcp, dialogue_active) ==
        WebCfgStartDecision::kStartDirectly) {
        return OpenWebConfig(message);
    }
    auto req = MakeWebCfgConfirmRequest(
        dialogue_active,
        []() {
            std::string start_msg;
            if (!OpenWebConfig(&start_msg)) {
                ESP_LOGW(TAG, "确认框开启 Web 配置失败: %s", start_msg.c_str());
            }
        });
    if (!PostShowConfirm(std::move(req))) {
        set_msg("屏幕已有待确认弹窗，请先在设备上按 KEY 确认或 BOOT 取消");
        return false;
    }
    set_msg("已在设备屏幕弹出开启网页配置确认框，请在 15 秒内短按 KEY 键确认开启"
            "（短按 BOOT 键取消）");
    return true;
}

void RegisterWebCfgCommands() {
    RegisterCommand("webcfg", HandleWebCfg, false);
    RegisterHelpFragment(WebCfgHelpFragment());
}

void RegisterWebCfgMcpTools() {
    auto& mcp_server = McpServer::GetInstance();

    // ===== Web 配置页（工单 08 / 工单 72）：按需开启的设备端 HTTP 配置入口 =====
    // 工单 72：MCP 入口仅弹出设备端确认浮框（不自启 httpd、不自动退对话），
    // 让语音回复完整播报并提示用户在 15 秒内手动短按设备 KEY 键确认开启。
    mcp_server.AddTool("self.webconfig.open",
        "Request opening the on-device web configuration page (LAN-only HTTP server "
        "with URL + QR code on the e-ink screen so the user can scan and configure "
        "WiFi, weather API key/host/city, world clock cities, settings, calendar, "
        "memos, or reboot from a phone).\n"
        "Use when user says: '打开网页配置', '打开Web配置', '我要用手机改设置', "
        "'open web config', 'open the config page'.\n"
        "This tool pops up an on-screen confirmation modal on the device and does NOT "
        "start the server immediately; tell the user to press the KEY button within "
        "15 seconds to confirm (or press BOOT to cancel). Once confirmed, the server "
        "auto-closes after 10 minutes without requests and uses a per-window QR "
        "session token (never included in this reply).\n"
        "Equivalent serial command: webcfg on (direct start without modal). "
        "Use self.settings.set(textcfg,'open') for the same effect.",
        PropertyList(),
        [](const PropertyList&) -> ReturnValue {
            std::string result;
            RequestWebConfigConfirmFromMcp(&result);
            ESP_LOGI(TAG, "MCP self.webconfig.open -> %s", result.c_str());
            return result;
        });
}

}  // namespace control
}  // namespace host
}  // namespace rlcd_ui
