// 设备端按需 HTTP 配置服务实现（工单 08）。契约见 web_config_server.h 头注释。
//
// 分发一致性（spec 用户故事 43）：值类设置走 control_plane 的
// ApplySettingKeyValue——与串口 `settings set` / MCP self.settings.set **同一
// 函数**；文本类配置走 WebConfigModel::SetTextValue（weather.*/clock.* NVS key
// 契约，工单 11/12 消费）；WiFi 凭据走 SsidManager + WifiManager 重连（与现有
// 配网机制同一 NVS wifi 命名空间）；日程走 CalendarStore（工单 10 设备实现
// 未接入时端点优雅返回"未就绪"）。
#include "ui/host/web_config_server.h"

#include <esp_http_server.h>
#include <esp_log.h>
#include <esp_system.h>  // esp_restart
#include <esp_timer.h>
#include <cJSON.h>
#include <ssid_manager.h>
#include <wifi_manager.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "custom_lcd_display.h"
#include "ui/apps/memo_model.h"         // 备忘校验/Trim（工单 43，Web 端点同一判据）
#include "ui/apps/webcfg_page.h"
#include "ui/framework/ui_router.h"
#include "ui/host/control_plane.h"   // ApplySettingKeyValue / ReadSettingValue
#include "ui/host/device_services.h"  // DeviceSettings / DeviceSystem / DeviceCalendar

#define TAG "WebConfig"

// 内嵌单文件配置页（main/CMakeLists EMBED_FILES → build/webcfg_index.html.S，
// 符号按文件基名生成；零外部 CDN，内网离线可用）
extern "C" {
extern const char _binary_webcfg_index_html_start[];
extern const char _binary_webcfg_index_html_end[];
}

namespace rlcd_ui {
namespace host {
namespace {

constexpr size_t kMaxBodyBytes = 8192;   // POST JSON 上限（配置项都是短文本）
constexpr int kHttpStackBytes = 8192;    // handler 用 cJSON + std::string，默认 4K 偏紧
constexpr uint32_t kIdleCheckPeriodUs = 5 * 1000 * 1000;  // 空闲检查 5s 周期

uint32_t NowMs() {
    return static_cast<uint32_t>(esp_timer_get_time() / 1000);
}

// ---------- JSON 小工具 ----------

esp_err_t SendJson(httpd_req_t* req, cJSON* root) {
    char* text = cJSON_PrintUnformatted(root);
    httpd_resp_set_type(req, "application/json; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    const esp_err_t err = (text != nullptr)
                              ? httpd_resp_send(req, text, HTTPD_RESP_USE_STRLEN)
                              : httpd_resp_send_500(req);
    if (text != nullptr) cJSON_free(text);
    cJSON_Delete(root);
    return err;
}

cJSON* MakeResult(bool ok, const std::string& message) {
    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", ok);
    cJSON_AddStringToObject(root, "message", message.c_str());
    return root;
}

// 读全请求体（含超时重试）；超限/失败返回 false
bool ReadBody(httpd_req_t* req, std::string* out) {
    const int total = req->content_len;
    if (total <= 0 || static_cast<size_t>(total) > kMaxBodyBytes) {
        return false;
    }
    out->clear();
    out->reserve(static_cast<size_t>(total));
    char buf[512];
    int received = 0;
    while (received < total) {
        const int n = httpd_req_recv(req, buf,
                                     std::min(sizeof(buf), static_cast<size_t>(total - received)));
        if (n > 0) {
            out->append(buf, static_cast<size_t>(n));
            received += n;
        } else if (n == HTTPD_SOCK_ERR_TIMEOUT) {
            continue;
        } else {
            return false;
        }
    }
    return true;
}

std::string JsonStr(const cJSON* obj, const char* field) {
    const cJSON* item = cJSON_GetObjectItemCaseSensitive(obj, field);
    return (cJSON_IsString(item) && item->valuestring != nullptr) ? item->valuestring : "";
}

int JsonInt(const cJSON* obj, const char* field, int def) {
    const cJSON* item = cJSON_GetObjectItemCaseSensitive(obj, field);
    return cJSON_IsNumber(item) ? item->valueint : def;
}

// 固件信息（与 MCP self.system.info 同数据源：DeviceSystemControl::GetSystemInfo）
cJSON* BuildInfoJson() {
    const SystemInfoSnapshot s = DeviceSystem()->GetSystemInfo();
    cJSON* info = cJSON_CreateObject();
    cJSON_AddStringToObject(info, "version", s.firmware_version.c_str());
    cJSON_AddNumberToObject(info, "cpu_mhz", s.cpu_freq_mhz);
    cJSON_AddNumberToObject(info, "uptime_s", static_cast<double>(s.uptime_seconds));
    cJSON_AddNumberToObject(info, "heap_used_kb", s.heap_used_kb);
    cJSON_AddNumberToObject(info, "heap_total_kb", s.heap_total_kb);
    cJSON_AddNumberToObject(info, "psram_used_kb", s.psram_used_kb);
    cJSON_AddNumberToObject(info, "psram_total_kb", s.psram_total_kb);
    cJSON_AddNumberToObject(info, "battery", s.battery_percent);
    cJSON_AddBoolToObject(info, "charging", s.battery_charging);
    cJSON_AddStringToObject(info, "wifi_status", s.wifi_status.c_str());
    return info;
}

// 值类设置 key 快照（与设置页/MCP 同一活值来源，ReadSettingValue）
const char* kSettingsKeys[] = {"volume", "contrast", "menu_layout", "timezone",
                               "hour_format"};
// 文本类 key 契约（工单 11/12 消费同名 ns/key；表在 WebConfigModel::kTextKeys）
const char* kTextKeys[] = {"weather.api_key", "weather.api_host", "weather.city",
                           "clock.city1", "clock.city2", "clock.city3"};

// ---------- HTTP handlers（httpd 任务上下文；每请求刷新空闲计时） ----------

esp_err_t HandleIndex(httpd_req_t* req) {
    WebConfigServer::Instance().NotifyRequest();
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    const char* html = _binary_webcfg_index_html_start;
    const size_t len = static_cast<size_t>(_binary_webcfg_index_html_end -
                                           _binary_webcfg_index_html_start);
    return httpd_resp_send(req, html, len);
}

esp_err_t HandleConfigGet(httpd_req_t* req) {
    auto& srv = WebConfigServer::Instance();
    srv.NotifyRequest();
    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "running", srv.IsRunning());
    cJSON_AddNumberToObject(root, "idle_remaining_s", srv.IdleRemainingSeconds());

    cJSON* settings = cJSON_AddObjectToObject(root, "settings");
    for (const char* key : kSettingsKeys) {
        cJSON_AddStringToObject(settings, key, ReadSettingValue(key).c_str());
    }
    cJSON* text = cJSON_AddObjectToObject(root, "text");
    for (const char* key : kTextKeys) {
        cJSON_AddStringToObject(text, key,
                                WebConfigModel::GetTextValue(DeviceSettings(), key).c_str());
    }

    // WiFi：当前连接 + 已存 SSID 列表（**不回传密码**，页面只做新增/覆盖）
    cJSON* wifi = cJSON_AddObjectToObject(root, "wifi");
    auto& wm = WifiManager::GetInstance();
    cJSON_AddStringToObject(wifi, "ssid", wm.GetSsid().c_str());
    cJSON_AddBoolToObject(wifi, "connected", wm.IsConnected());
    cJSON* saved = cJSON_AddArrayToObject(wifi, "saved");
    for (const auto& item : SsidManager::GetInstance().GetSsidList()) {
        cJSON_AddItemToArray(saved, cJSON_CreateString(item.ssid.c_str()));
    }

    // 日程：设备实现（工单 10）未接入时 ready=false，页面区块显示"未就绪"
    cJSON* cal = cJSON_AddObjectToObject(root, "calendar");
    CalendarStore* store = DeviceCalendar();
    const bool ready = store != nullptr && store->Ready();
    cJSON_AddBoolToObject(cal, "ready", ready);
    cJSON* events = cJSON_AddArrayToObject(cal, "events");
    if (ready) {
        for (const auto& ev : store->List()) {
            cJSON* item = cJSON_CreateObject();
            cJSON_AddNumberToObject(item, "year", ev.year);
            cJSON_AddNumberToObject(item, "month", ev.month);
            cJSON_AddNumberToObject(item, "day", ev.day);
            cJSON_AddNumberToObject(item, "hour", ev.hour);
            cJSON_AddNumberToObject(item, "minute", ev.minute);
            cJSON_AddStringToObject(item, "content", ev.content.c_str());
            cJSON_AddItemToArray(events, item);
        }
    }

    cJSON_AddItemToObject(root, "info", BuildInfoJson());
    return SendJson(req, root);
}

// POST /api/settings {key,value}：与 MCP/串口同一 ApplySettingKeyValue 分发
esp_err_t HandleSettingsPost(httpd_req_t* req) {
    WebConfigServer::Instance().NotifyRequest();
    std::string body;
    if (!ReadBody(req, &body)) {
        return SendJson(req, MakeResult(false, "请求体无效（过大或读取失败）"));
    }
    cJSON* json = cJSON_Parse(body.c_str());
    if (json == nullptr) {
        return SendJson(req, MakeResult(false, "JSON 解析失败"));
    }
    const std::string key = JsonStr(json, "key");
    const std::string value = JsonStr(json, "value");
    cJSON_Delete(json);
    // 映射表闸门：仅值类设置 key 走本端点（webcfg_model 与 Web 页同源契约）
    if (WebConfigModel::ClassifyKey(key.c_str()) != WebConfigModel::KeyKind::kSettings) {
        return SendJson(req, MakeResult(false, "非值类设置项: " + key));
    }
    std::string message;
    const bool ok = ApplySettingKeyValue(key.c_str(), value.c_str(), &message);
    return SendJson(req, MakeResult(ok, message));
}

// POST /api/text {key,value}：weather.*/clock.* 文本配置（NVS key 契约）
esp_err_t HandleTextPost(httpd_req_t* req) {
    WebConfigServer::Instance().NotifyRequest();
    std::string body;
    if (!ReadBody(req, &body)) {
        return SendJson(req, MakeResult(false, "请求体无效（过大或读取失败）"));
    }
    cJSON* json = cJSON_Parse(body.c_str());
    if (json == nullptr) {
        return SendJson(req, MakeResult(false, "JSON 解析失败"));
    }
    const std::string key = JsonStr(json, "key");
    const std::string value = JsonStr(json, "value");
    cJSON_Delete(json);
    std::string error;
    if (WebConfigModel::SetTextValue(DeviceSettings(), key.c_str(), value, &error)) {
        return SendJson(req, MakeResult(true, "已保存 " + key));
    }
    return SendJson(req, MakeResult(false, error));
}

// WiFi 重连延迟触发：先让 HTTP 应答送达，再切网（切网瞬间连接必断，属预期）
void WifiReconnectTimerCb(void*) {
    ESP_LOGI(TAG, "应用新 WiFi 凭据：重启 station 扫描重连");
    auto& wm = WifiManager::GetInstance();
    wm.StopStation();
    wm.StartStation();  // 非阻塞：扫描→按 RSSI 在已存列表中逐个尝试
}

void ScheduleWifiReconnect() {
    static esp_timer_handle_t timer = nullptr;
    if (timer == nullptr) {
        const esp_timer_create_args_t args = {
            .callback = &WifiReconnectTimerCb,
            .arg = nullptr,
            .dispatch_method = ESP_TIMER_TASK,
            .name = "webcfg_wifi",
            .skip_unhandled_events = true,
        };
        if (esp_timer_create(&args, &timer) != ESP_OK) {
            timer = nullptr;
            WifiReconnectTimerCb(nullptr);  // 定时器创建失败：立即重连兜底
            return;
        }
    }
    esp_timer_start_once(timer, 1000 * 1000);  // 1s 后重连（应答先送达）
}

// POST /api/wifi {ssid,password}：写 SsidManager（NVS wifi 命名空间，与现有
// 配网机制同一存储）+ 延迟重连。password 空 = 开放网络；WPA2 最短 8 位。
esp_err_t HandleWifiPost(httpd_req_t* req) {
    WebConfigServer::Instance().NotifyRequest();
    std::string body;
    if (!ReadBody(req, &body)) {
        return SendJson(req, MakeResult(false, "请求体无效（过大或读取失败）"));
    }
    cJSON* json = cJSON_Parse(body.c_str());
    if (json == nullptr) {
        return SendJson(req, MakeResult(false, "JSON 解析失败"));
    }
    const std::string ssid = JsonStr(json, "ssid");
    const std::string password = JsonStr(json, "password");
    cJSON_Delete(json);
    if (ssid.empty() || ssid.size() > 32) {
        return SendJson(req, MakeResult(false, "SSID 无效（1-32 字节）"));
    }
    if (password.size() > 64 || (!password.empty() && password.size() < 8)) {
        return SendJson(req, MakeResult(false, "密码无效（空=开放网络，否则 8-64 字节）"));
    }
    // 与现有配网机制同一路径：SsidManager（NVS ns="wifi"）落盘，同名覆盖
    SsidManager::GetInstance().AddSsid(ssid, password);
    ScheduleWifiReconnect();
    ESP_LOGI(TAG, "WiFi 凭据已保存: %s（1s 后重连）", ssid.c_str());
    return SendJson(req, MakeResult(true,
        "WiFi 凭据已保存，正在重连…设备 IP 可能变化，页面稍后需重新打开"));
}

// GET /api/calendar：{ready, events[]}（工单 10 未接入 → ready=false）
esp_err_t HandleCalendarGet(httpd_req_t* req) {
    WebConfigServer::Instance().NotifyRequest();
    cJSON* root = cJSON_CreateObject();
    CalendarStore* store = DeviceCalendar();
    const bool ready = store != nullptr && store->Ready();
    cJSON_AddBoolToObject(root, "ok", true);
    cJSON_AddBoolToObject(root, "ready", ready);
    cJSON* events = cJSON_AddArrayToObject(root, "events");
    if (ready) {
        for (const auto& ev : store->List()) {
            cJSON* item = cJSON_CreateObject();
            cJSON_AddNumberToObject(item, "year", ev.year);
            cJSON_AddNumberToObject(item, "month", ev.month);
            cJSON_AddNumberToObject(item, "day", ev.day);
            cJSON_AddNumberToObject(item, "hour", ev.hour);
            cJSON_AddNumberToObject(item, "minute", ev.minute);
            cJSON_AddStringToObject(item, "content", ev.content.c_str());
            cJSON_AddItemToArray(events, item);
        }
    }
    return SendJson(req, root);
}

// POST /api/calendar {action:"add"|"remove"|"clear", date,time,content | index}
// date="YYYY-MM-DD"，time="HH:MM"（空=全天），index=0 基（按 List 顺序）。
esp_err_t HandleCalendarPost(httpd_req_t* req) {
    WebConfigServer::Instance().NotifyRequest();
    std::string body;
    if (!ReadBody(req, &body)) {
        return SendJson(req, MakeResult(false, "请求体无效（过大或读取失败）"));
    }
    cJSON* json = cJSON_Parse(body.c_str());
    if (json == nullptr) {
        return SendJson(req, MakeResult(false, "JSON 解析失败"));
    }
    const std::string action = JsonStr(json, "action");
    CalendarStore* store = DeviceCalendar();
    if (store == nullptr || !store->Ready()) {
        cJSON_Delete(json);
        // 工单 10 并行开发中：设备实现未接入时优雅降级（页面区块同样提示）
        return SendJson(req, MakeResult(false, "日程功能未就绪（设备实现开发中，工单 10）"));
    }
    if (action == "add") {
        const std::string date = JsonStr(json, "date");
        const std::string time = JsonStr(json, "time");
        const std::string content = JsonStr(json, "content");
        cJSON_Delete(json);
        CalendarEvent ev;
        int y = 0, mo = 0, d = 0;
        if (content.empty() || std::sscanf(date.c_str(), "%d-%d-%d", &y, &mo, &d) != 3 ||
            y < 2000 || y > 2099 || mo < 1 || mo > 12 || d < 1 || d > 31) {
            return SendJson(req, MakeResult(false, "日期/内容无效（YYYY-MM-DD + 内容必填）"));
        }
        ev.year = y;
        ev.month = mo;
        ev.day = d;
        if (!time.empty()) {
            int h = 0, mi = 0;
            if (std::sscanf(time.c_str(), "%d:%d", &h, &mi) != 2 || h > 23 || mi > 59) {
                return SendJson(req, MakeResult(false, "时间无效（HH:MM，24 小时制）"));
            }
            ev.hour = h;
            ev.minute = mi;
        }
        ev.content = content;
        const bool ok = store->Add(ev);
        return SendJson(req, MakeResult(ok, ok ? "日程已添加" : "日程添加失败（存储不可用）"));
    }
    if (action == "remove") {
        const int index = JsonInt(json, "index", -1);
        cJSON_Delete(json);
        if (index < 0) {
            return SendJson(req, MakeResult(false, "index 无效（0 基）"));
        }
        const bool ok = store->RemoveAt(static_cast<size_t>(index));
        return SendJson(req, MakeResult(ok, ok ? "日程已删除" : "删除失败（下标越界？）"));
    }
    cJSON_Delete(json);
    if (action == "clear") {
        store->Clear();
        return SendJson(req, MakeResult(true, "日程已清空"));
    }
    return SendJson(req, MakeResult(false, "未知 action（add|remove|clear）"));
}

// GET /api/memo：{ok, ready, items[{content,done}]}（工单 43 备忘批量编辑区）
esp_err_t HandleMemoGet(httpd_req_t* req) {
    WebConfigServer::Instance().NotifyRequest();
    cJSON* root = cJSON_CreateObject();
    MemoStore* store = DeviceMemo();
    const bool ready = store != nullptr && store->Ready();
    cJSON_AddBoolToObject(root, "ok", true);
    cJSON_AddBoolToObject(root, "ready", ready);
    cJSON* items = cJSON_AddArrayToObject(root, "items");
    if (ready) {
        for (const auto& item : store->List()) {
            cJSON* el = cJSON_CreateObject();
            cJSON_AddStringToObject(el, "content", item.content.c_str());
            cJSON_AddBoolToObject(el, "done", item.done);
            cJSON_AddItemToArray(items, el);
        }
    }
    return SendJson(req, root);
}

// POST /api/memo {action:"add"|"done"|"undone"|"remove"|"clear", content | index}
// index = 0 基（按 List 顺序）。校验走 MemoModel（与语音/串口/App 同一判据）。
// 即时性纪律与日程端点一致（工单 10）：Web 写入不投递 UI 失效——备忘 App
// 250ms 轮询签名比较自同步，主页右列分钟 tick 重建（语音/串口入口另有
// NotifyMemoChanged 即时投递，见 control/memo_commands.cc）。
esp_err_t HandleMemoPost(httpd_req_t* req) {
    WebConfigServer::Instance().NotifyRequest();
    std::string body;
    if (!ReadBody(req, &body)) {
        return SendJson(req, MakeResult(false, "请求体无效（过大或读取失败）"));
    }
    cJSON* json = cJSON_Parse(body.c_str());
    if (json == nullptr) {
        return SendJson(req, MakeResult(false, "JSON 解析失败"));
    }
    const std::string action = JsonStr(json, "action");
    MemoStore* store = DeviceMemo();
    if (store == nullptr || !store->Ready()) {
        cJSON_Delete(json);
        return SendJson(req, MakeResult(false, "备忘功能未就绪"));
    }
    if (action == "add") {
        const std::string content = MemoModel::TrimContent(JsonStr(json, "content"));
        cJSON_Delete(json);
        if (!MemoModel::ValidateContent(content.c_str())) {
            return SendJson(req, MakeResult(false, "内容无效（非空且 ≤48 字节）"));
        }
        const bool ok = store->Add(content);
        return SendJson(req, MakeResult(ok, ok ? "备忘已添加"
                                               : "添加失败（已满 8 条？）"));
    }
    if (action == "done" || action == "undone" || action == "remove") {
        const int index = JsonInt(json, "index", -1);
        cJSON_Delete(json);
        if (index < 0) {
            return SendJson(req, MakeResult(false, "index 无效（0 基）"));
        }
        const size_t idx = static_cast<size_t>(index);
        bool ok = false;
        if (action == "remove") {
            ok = store->RemoveAt(idx);
        } else {
            ok = store->SetDone(idx, action == "done");
        }
        return SendJson(req, MakeResult(ok, ok ? "备忘已更新" : "操作失败（下标越界？）"));
    }
    cJSON_Delete(json);
    if (action == "clear") {
        store->Clear();
        return SendJson(req, MakeResult(true, "备忘已清空"));
    }
    return SendJson(req, MakeResult(false, "未知 action（add|done|undone|remove|clear）"));
}

esp_err_t HandleInfoGet(httpd_req_t* req) {
    WebConfigServer::Instance().NotifyRequest();
    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);
    cJSON_AddItemToObject(root, "info", BuildInfoJson());
    return SendJson(req, root);
}

void RebootTimerCb(void*) {
    ESP_LOGW(TAG, "Web 配置页触发重启");
    esp_restart();
}

// POST /api/reboot：应答先送达，1s 后 esp_restart
esp_err_t HandleRebootPost(httpd_req_t* req) {
    WebConfigServer::Instance().NotifyRequest();
    static esp_timer_handle_t timer = nullptr;
    if (timer == nullptr) {
        const esp_timer_create_args_t args = {
            .callback = &RebootTimerCb,
            .arg = nullptr,
            .dispatch_method = ESP_TIMER_TASK,
            .name = "webcfg_reboot",
            .skip_unhandled_events = true,
        };
        if (esp_timer_create(&args, &timer) != ESP_OK) {
            timer = nullptr;
            return SendJson(req, MakeResult(false, "重启定时器创建失败"));
        }
    }
    esp_timer_start_once(timer, 1000 * 1000);
    return SendJson(req, MakeResult(true, "设备将在 1 秒后重启"));
}

void RegisterHandlers(httpd_handle_t server) {
    const httpd_uri_t uris[] = {
        {.uri = "/", .method = HTTP_GET, .handler = HandleIndex, .user_ctx = nullptr},
        {.uri = "/api/config", .method = HTTP_GET, .handler = HandleConfigGet, .user_ctx = nullptr},
        {.uri = "/api/settings", .method = HTTP_POST, .handler = HandleSettingsPost,
         .user_ctx = nullptr},
        {.uri = "/api/text", .method = HTTP_POST, .handler = HandleTextPost, .user_ctx = nullptr},
        {.uri = "/api/wifi", .method = HTTP_POST, .handler = HandleWifiPost, .user_ctx = nullptr},
        {.uri = "/api/calendar", .method = HTTP_GET, .handler = HandleCalendarGet,
         .user_ctx = nullptr},
        {.uri = "/api/calendar", .method = HTTP_POST, .handler = HandleCalendarPost,
         .user_ctx = nullptr},
        {.uri = "/api/memo", .method = HTTP_GET, .handler = HandleMemoGet,
         .user_ctx = nullptr},
        {.uri = "/api/memo", .method = HTTP_POST, .handler = HandleMemoPost,
         .user_ctx = nullptr},
        {.uri = "/api/info", .method = HTTP_GET, .handler = HandleInfoGet, .user_ctx = nullptr},
        {.uri = "/api/reboot", .method = HTTP_POST, .handler = HandleRebootPost,
         .user_ctx = nullptr},
    };
    for (const auto& uri : uris) {
        if (httpd_register_uri_handler(server, &uri) != ESP_OK) {
            ESP_LOGE(TAG, "注册 URI handler 失败: %s", uri.uri);
        }
    }
}

void IdleTimerCb(void*) {
    WebConfigServer::Instance().OnIdleTick();
}

}  // namespace

// ---------- WebConfigServer ----------

WebConfigServer& WebConfigServer::Instance() {
    static WebConfigServer instance;
    return instance;
}

void WebConfigServer::Bind(UiRouter* router, CustomLcdDisplay* display) {
    std::lock_guard<std::mutex> lock(mutex_);
    router_ = router;
    display_ = display;
}

bool WebConfigServer::Start(std::string* message) {
    httpd_handle_t server = nullptr;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const uint32_t now = NowMs();
        if (server_ != nullptr) {
            model_.NotifyRequest(now);  // 幂等：重复开启仅刷新空闲计时
            if (message != nullptr) {
                *message = "Web 配置已在运行: " + GetUrl();
            }
            return true;
        }
        const std::string ip = WifiManager::GetInstance().GetIpAddress();
        const std::string url = WebConfigModel::BuildUrl(ip);
        if (url.empty()) {
            if (message != nullptr) {
                *message = "未连接 WiFi，无法开启 Web 配置（请先完成配网）";
            }
            return false;
        }
        httpd_config_t config = HTTPD_DEFAULT_CONFIG();
        config.server_port = 80;
        config.max_uri_handlers = 12;
        config.stack_size = kHttpStackBytes;
        config.lru_purge_enable = true;
        if (httpd_start(&server, &config) != ESP_OK) {
            if (message != nullptr) {
                *message = "HTTP 服务启动失败（资源不足，请稍后再试）";
            }
            return false;
        }
        RegisterHandlers(server);
        server_ = server;
        model_.Open(now);
        // 空闲检查定时器（5s 周期，仅服务运行期间跑）
        if (idle_timer_ == nullptr) {
            const esp_timer_create_args_t args = {
                .callback = &IdleTimerCb,
                .arg = nullptr,
                .dispatch_method = ESP_TIMER_TASK,
                .name = "webcfg_idle",
                .skip_unhandled_events = true,
            };
            esp_timer_handle_t timer = nullptr;
            if (esp_timer_create(&args, &timer) == ESP_OK) {
                idle_timer_ = timer;
            }
        }
        if (idle_timer_ != nullptr) {
            esp_timer_start_periodic(static_cast<esp_timer_handle_t>(idle_timer_),
                                     kIdleCheckPeriodUs);
        }
        if (message != nullptr) {
            *message = "Web 配置已开启: " + url + "（10 分钟无请求自动关闭）";
        }
    }
    ESP_LOGI(TAG, "Web 配置服务已开启: %s", GetUrl().c_str());
    return true;
}

void WebConfigServer::Stop() {
    StopInternal(nullptr);
}

void WebConfigServer::StopInternal(const char* exit_notice) {
    ESP_LOGI(TAG, "Stop 调用（task=%s, notice=%s）", pcTaskGetName(nullptr),
             exit_notice != nullptr ? exit_notice : "-");
    httpd_handle_t server = nullptr;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (server_ == nullptr) {
            return;  // 幂等
        }
        server = static_cast<httpd_handle_t>(server_);
        server_ = nullptr;
        model_.Close();
    }
    // 定时器与 httpd_stop 都在锁外：handler 结束需拿同一把锁（NotifyRequest），
    // esp_timer_stop 需等回调返回——持锁调用会死锁。
    if (idle_timer_ != nullptr) {
        esp_timer_stop(static_cast<esp_timer_handle_t>(idle_timer_));
    }
    if (server != nullptr) {
        httpd_stop(server);
    }
    ESP_LOGI(TAG, "Web 配置服务已关闭");
    PostExitPage(exit_notice);
}

void WebConfigServer::OnIdleTick() {
    bool timed_out = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        timed_out = model_.Tick(NowMs());  // 10 分钟无请求 → 恰好一次 true
    }
    if (timed_out) {
        ESP_LOGW(TAG, "10 分钟无请求，Web 配置自动关闭");
        StopInternal("Web 配置已自动关闭（10 分钟无请求）");
        return;
    }
}

void WebConfigServer::PostExitPage(const char* notice) {
    UiRouter* router = router_;
    CustomLcdDisplay* display = display_;
    if (router == nullptr) {
        return;  // 未 Bind：只停服务，不做 UI 联动
    }
    const std::string note = (notice != nullptr) ? notice : "";
    // 投递 UI 线程（持显示锁）执行：webcfg 页在前台则退出（工单 14 起返回栈
    // 底是主菜单，退出后必有活动页面 → 提示不再上屏，避免盖住当前页；
    // 仅框架无活动页的罕见态才写 ChatFeed 留痕）。
    router->PostTask([router, display, note] {
        if (std::strcmp(router->GetCurrentPageId(), WebConfigPage::kPageId) == 0) {
            router->ExecuteBack();
        }
        if (display != nullptr && !note.empty() && !router->HasActivePage()) {
            display->SetChatMessage("system", note.c_str());
        }
    });
}

void WebConfigServer::NotifyRequest() {
    std::lock_guard<std::mutex> lock(mutex_);
    model_.NotifyRequest(NowMs());
}

bool WebConfigServer::IsRunning() {
    std::lock_guard<std::mutex> lock(mutex_);
    return server_ != nullptr;
}

std::string WebConfigServer::GetUrl() {
    return WebConfigModel::BuildUrl(WifiManager::GetInstance().GetIpAddress());
}

uint32_t WebConfigServer::IdleRemainingSeconds() {
    std::lock_guard<std::mutex> lock(mutex_);
    return server_ != nullptr ? model_.IdleRemainingMs(NowMs()) / 1000 : 0;
}

std::string WebConfigServer::StatusText() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (server_ == nullptr) {
        return "Web 配置: 未运行（webcfg on 开启，或设置页「Web 配置」条目）";
    }
    const uint32_t remain = model_.IdleRemainingMs(NowMs()) / 1000;
    char buf[224];
    std::snprintf(buf, sizeof(buf), "Web 配置: 运行中 %s | 请求 %u 次 | 自动关闭剩余 %u:%02u",
                  GetUrl().c_str(), static_cast<unsigned>(model_.request_count()),
                  static_cast<unsigned>(remain / 60), static_cast<unsigned>(remain % 60));
    return buf;
}

}  // namespace host
}  // namespace rlcd_ui

