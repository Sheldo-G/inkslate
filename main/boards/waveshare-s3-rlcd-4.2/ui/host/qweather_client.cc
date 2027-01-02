// 和风天气设备直连客户端实现（工单 12）。架构/契约见 qweather_client.h 头注释。
#include "ui/host/qweather_client.h"

#include <esp_crt_bundle.h>
#include <esp_http_client.h>
#include <esp_log.h>
#include <esp_random.h>
#include <zlib.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

#include "application.h"             // 语音会话态判定（拉取让路）
#include "secret_config.h"           // 出厂默认 Key/Host（NVS 未设置时回退）
#include "ui/apps/weather_model.h"   // 纯解析/格式化（宿主同源）
#include "ui/apps/webcfg_model.h"    // 文本 key 契约（weather.api_key/api_host/city）
#include "ui/host/device_services.h" // DeviceSettings()
#include "ui/host/ui_host.h"         // RequestRedraw（PostRedraw 投递 UI 线程）
#include "ui/host/weather_retry_policy.h"  // 工单 57：退避重试纯策略（宿主断言同源）

#define TAG "QWeather"

namespace rlcd_ui {
namespace host {
namespace {

// query 参数百分号编码（中文城市名 UTF-8 逐字节；未保留字符集照 RFC 3986）
std::string UrlEncode(const std::string& value) {
    static const char* kHex = "0123456789ABCDEF";
    std::string out;
    out.reserve(value.size() * 3);
    for (const unsigned char c : value) {
        const bool unreserved = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                                (c >= '0' && c <= '9') || c == '-' || c == '_' ||
                                c == '.' || c == '~';
        if (unreserved) {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(kHex[c >> 4]);
            out.push_back(kHex[c & 0x0F]);
        }
    }
    return out;
}

// gzip 解压（和风响应默认 gzip；magic 不匹配返回 false）
bool InflateGzip(const std::string& raw, std::string* out) {
    if (raw.size() < 18 || static_cast<uint8_t>(raw[0]) != 0x1f ||
        static_cast<uint8_t>(raw[1]) != 0x8b) {
        return false;
    }
    z_stream strm = {};
    strm.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(raw.data()));
    strm.avail_in = static_cast<uInt>(raw.size());
    if (inflateInit2(&strm, 15 + 16) != Z_OK) {
        return false;
    }
    out->clear();
    // 工单 25：解压 chunk 缓冲从任务栈迁堆（2048B ≥ SPIRAM_MALLOC_ALWAYSINTERNAL
    // → 落 PSRAM）。这是 qweather 任务栈最大已知消费者，迁走后栈从 10240 下调
    // 8192（未拉取路径实测水位用量 1856B；拉取路径含 TLS/解析按构造推理，
    // 配置真实 Key 后应经 heapstat 复测栈余量，见工单 25 Comments）。
    std::string chunk;
    chunk.resize(2048);
    int ret = Z_OK;
    while (ret != Z_STREAM_END) {
        strm.next_out = reinterpret_cast<Bytef*>(&chunk[0]);
        strm.avail_out = static_cast<uInt>(chunk.size());
        ret = inflate(&strm, Z_NO_FLUSH);
        if (ret != Z_OK && ret != Z_STREAM_END) {
            inflateEnd(&strm);
            return false;
        }
        out->append(chunk.data(), chunk.size() - strm.avail_out);
        if (out->size() > 262144) {  // 防爆内存上限
            inflateEnd(&strm);
            return false;
        }
    }
    inflateEnd(&strm);
    return true;
}

std::string StripScheme(const std::string& host) {
    const size_t pos = host.find("://");
    if (pos == std::string::npos) {
        return host;
    }
    std::string rest = host.substr(pos + 3);
    const size_t slash = rest.find('/');
    if (slash != std::string::npos) {
        rest = rest.substr(0, slash);
    }
    return rest;
}

}  // namespace

QWeatherClient& QWeatherClient::Instance() {
    static QWeatherClient instance;  // 构造即起后台任务（C++11 静态局部线程安全）
    return instance;
}

QWeatherClient::QWeatherClient() {
    // 构造即预读配置态（零网络/零 Board 依赖）：避免开机 45s 错峰窗内
    // IsConfigured() 误报 false 让天气页闪现"天气未配置"引导页。
    LoadConfig();
    wake_ = xSemaphoreCreateBinary();
    if (wake_ == nullptr) {
        ESP_LOGE(TAG, "wake 信号量创建失败，天气后台任务不启动");
        return;
    }
    // 工单 25：栈 10240 → 8192（内部 SRAM 常驻 −2KB，boot 基线回收项）。
    // 依据：heapstat 实测未拉取路径用量 1856B（水位 8384/10240）；拉取路径的
    // 最大栈消费者（InflateGzip 2KB chunk）已迁 PSRAM 堆；余量 ≥3.5KB 覆盖
    // esp_http_client/TLS/cJSON 解析链。和风 Key 未配置时无法实测拉取水位——
    // 配置真实 Key 后需 heapstat 复测（工单 Comments 记录为待复测项）。
    if (xTaskCreate(TaskMain, "qweather", 8192, this, 2, &task_) != pdPASS) {
        ESP_LOGE(TAG, "天气后台任务创建失败");
        task_ = nullptr;
        return;
    }
    rlcd_ui::host::LogHeapProbe("qweather_task_created");  // 工单 25：栈 10KB 内部 SRAM 归因点
    ESP_LOGI(TAG, "天气后台任务启动：%lu 分钟周期 + 手动触发（和风 v1 直连，X-QW-Api-Key）",
             static_cast<unsigned long>(kRefreshCycleMs / 60000));
}

// ---------- WeatherProvider ----------

WeatherNow QWeatherClient::GetNow() {
    std::lock_guard<std::mutex> lock(mutex_);
    return now_;
}

std::vector<WeatherForecastDay> QWeatherClient::GetForecast() {
    std::lock_guard<std::mutex> lock(mutex_);
    return forecast_;
}

std::vector<WeatherHour> QWeatherClient::GetHourly() {
    std::lock_guard<std::mutex> lock(mutex_);
    return hourly_;
}

void QWeatherClient::RequestRefresh() {
    force_full_.store(true);  // 工单 57：手动触发 = 全量轮 + 退避计数重置（逃生门）
    if (wake_ != nullptr) {
        xSemaphoreGive(wake_);  // 多余 give 被二值信号量吸收，安全
    }
}

bool QWeatherClient::AnyRetryPending() const {
    for (int i = 0; i < 3; ++i) {
        const int f = ep_fails_[i].load();
        if (f >= 1 && f <= kWeatherRetryMax) {
            return true;
        }
    }
    const int g = geo_fails_.load();
    return g >= 1 && g <= kWeatherRetryMax;
}

void QWeatherClient::ResetRetryCounters() {
    for (int i = 0; i < 3; ++i) {
        ep_fails_[i].store(0);
    }
    geo_fails_.store(0);
}

void QWeatherClient::SetCity(const std::string& city) {
    std::string error;
    if (!WebConfigModel::SetTextValue(DeviceSettings(), "weather.city", city, &error)) {
        ESP_LOGW(TAG, "天气城市写入被拒: %s", error.c_str());
        return;
    }
    ESP_LOGI(TAG, "天气城市已保存: %s（后台重解析定位并刷新）", city.c_str());
    RequestRefresh();
}

bool QWeatherClient::IsConfigured() {
    return configured_.load();
}

bool QWeatherClient::IsRefreshing() {
    return refreshing_.load();
}

bool QWeatherClient::WriteFromAi(const std::string& city, const std::string& text,
                                 const std::string& temp, const std::string& update_time) {
    if (city.empty() || text.empty() || temp.empty()) {
        return false;
    }
    WeatherNow now;
    now.city = city;
    now.text = text;
    now.temp_c = std::strtof(temp.c_str(), nullptr);
    now.feels_like_c = now.temp_c;
    now.icon_code = -1;  // AI 写入无现象代码：页面按 text 关键词映射图标
    now.update_time = update_time;
    now.fetched_unix = static_cast<int64_t>(std::time(nullptr));
    now.valid = true;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        now_ = now;
        forecast_.clear();  // 城市可能变化：旧预报不混显
        hourly_.clear();    // 工单 44：24h 同理（折线图区隐藏直至下次直连成功）
        last_error_.clear();
    }
    char temp_s[16];
    std::snprintf(temp_s, sizeof(temp_s), "%d", static_cast<int>(std::lroundf(now.temp_c)));
    RequestRedraw();  // 投递 UI 线程即时刷屏（框架天气页经 WeatherProvider 读本缓存）
    ESP_LOGI(TAG, "AI 写入天气: %s %s %s°C", city.c_str(), text.c_str(), temp_s);
    return true;
}

std::string QWeatherClient::StatusText() {
    WeatherNow now;
    std::vector<WeatherForecastDay> forecast;
    std::vector<WeatherHour> hourly;
    std::string error;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        now = now_;
        forecast = forecast_;
        hourly = hourly_;
        error = last_error_;
    }
    const Config cfg = LoadConfig();
    // 工单 57：端点级连续失败计数入 status（0=正常；>上限 3 = exhausted 等大周期）
    const char* retry_fmt = " | 连败: 实况%d 每日%d 逐时%d geo%d(上限%d)";
    char retry_seg[96];
    std::snprintf(retry_seg, sizeof(retry_seg), retry_fmt, ep_fails_[0].load(),
                  ep_fails_[1].load(), ep_fails_[2].load(), geo_fails_.load(),
                  kWeatherRetryMax);
    char buf[400];
    if (now.valid) {
        std::snprintf(buf, sizeof(buf),
                      "城市: %s | Key: %s | 数据: %s %s %.0f°C | 预报: %d 天 | 逐小时: %d 条 | "
                      "刷新中: %s | 最近错误: %s%s",
                      cfg.city.c_str(), cfg.ok() ? "已配置" : "未配置",
                      now.city.c_str(), now.text.c_str(), now.temp_c,
                      static_cast<int>(forecast.size()),
                      static_cast<int>(hourly.size()),
                      refreshing_.load() ? "是" : "否",
                      error.empty() ? "-" : error.c_str(), retry_seg);
    } else {
        std::snprintf(buf, sizeof(buf),
                      "城市: %s | Key: %s | 数据: 无 | 刷新中: %s | 最近错误: %s%s",
                      cfg.city.c_str(), cfg.ok() ? "已配置" : "未配置",
                      refreshing_.load() ? "是" : "否",
                      error.empty() ? "-" : error.c_str(), retry_seg);
    }
    return buf;
}

// ---------- 后台任务 ----------

void QWeatherClient::TaskMain(void* arg) {
    auto* self = static_cast<QWeatherClient*>(arg);
    // 开机错峰（工单 18/17）：默认仍等 45s 避开激活 TLS / MCP tools/list / NTP
    // burst 窗口，但改由 wake_ 可中断等待——用户手动刷新或语音查天气立刻响应，
    // 不再死等 45s vTaskDelay。
    uint32_t wait_ms = 45000;
    bool complained_unconfigured = false;
    for (;;) {
        xSemaphoreTake(self->wake_, pdMS_TO_TICKS(wait_ms));
        wait_ms = kRefreshCycleMs;

        const Config cfg = self->LoadConfig();
        if (!cfg.ok()) {
            if (!complained_unconfigured) {
                ESP_LOGW(TAG, "和风未配置（Key/Host 缺失或为占位值）：天气页显示引导；"
                              "串口 webcfg on 或 Web 配置页填写后自动恢复直连");
                complained_unconfigured = true;
            }
            continue;  // 等手动唤醒或下一周期（配置写入后 refresh 由 SetCity/工具触发）
        }
        complained_unconfigured = false;

        // 语音会话/网络未就绪让路（对齐 data_update_task 的 idle 保护语义）
        const DeviceState ds = Application::GetInstance().GetDeviceState();
        if (ds == kDeviceStateConnecting || ds == kDeviceStateListening ||
            ds == kDeviceStateSpeaking) {
            wait_ms = kAudioDeferMs;
            continue;
        }
        // 工单 15：AI 推流音乐播放中同样让路——天气 HTTPS TLS 握手与推流 TLS
        // 双会话重叠曾把 internal minimal 打到 12KB（15KB 红线内），推流窗口
        // 推迟天气拉取（语音会话同款 kAudioDeferMs 退避，推流结束自动恢复）。
        if (Application::GetInstance().IsMusicPlaying()) {
            wait_ms = kAudioDeferMs;
            continue;
        }
        if (ds == kDeviceStateStarting || ds == kDeviceStateWifiConfiguring ||
            ds == kDeviceStateUnknown) {
            wait_ms = self->force_full_.load() ? 5000 : 30000;
            continue;
        }

        // 工单 57：轮次模式——存在退避待重试的失败端点即重试轮（只重拉失败
        // 端点，成功区缓存零扰动）；手动刷新（force_full_）恒全量轮且计数重置
        // （用户意图=立即全量 + exhausted 逃生门）。
        const bool forced = self->force_full_.exchange(false);
        if (forced) {
            self->ResetRetryCounters();
        }
        const bool retry_round = !forced && self->AnyRetryPending();
        self->refreshing_ = true;
        // 工单 25：拉取窗口打点——量化 HTTPS TLS 握手 + gzip 解压 + cJSON 解析的
        // 内部 SRAM 瞬态（boot 首拉 t≈20s 与 MQTT/NTP burst 的叠加是 boot min
        // 归因的关键变量；周期拉取每次一对日志，噪声可接受）
        LogHeapProbe("qweather_fetch_begin");
        self->RunFetchCycle(cfg, retry_round);
        LogHeapProbe("qweather_fetch_end");
        self->refreshing_ = false;
        // 退避调度（工单 57，policy 纯函数宿主断言同源）：失败端点最早重试点 +
        // jitter 防风暴；无待重试（全成功 / 全 exhausted）→ 30min 全量大周期。
        // 旧"从未成功 2min 短重试"语义由 backoff 首档（恰 2min）连续承接。
        uint32_t earliest = 0;
        const uint32_t jitter = esp_random() % (kWeatherRetryJitterMaxMs + 1);
        for (int i = 0; i < 3; ++i) {
            const uint32_t d = WeatherRetryDelayMs(self->ep_fails_[i].load(), jitter);
            if (d > 0 && (earliest == 0 || d < earliest)) {
                earliest = d;
            }
        }
        const uint32_t gd = WeatherRetryDelayMs(self->geo_fails_.load(), jitter);
        if (gd > 0 && (earliest == 0 || gd < earliest)) {
            earliest = gd;
        }
        if (earliest > 0) {
            wait_ms = earliest;
            ESP_LOGW(TAG, "退避重试：%lu 秒后重拉失败端点（重试轮只拉失败项，上限 %d 轮）",
                     static_cast<unsigned long>(earliest / 1000), kWeatherRetryMax);
        }
    }
}

QWeatherClient::Config QWeatherClient::LoadConfig() {
    Config cfg;
    SettingsStore* store = DeviceSettings();
    cfg.key = WebConfigModel::GetTextValue(store, "weather.api_key");
    cfg.host = StripScheme(WebConfigModel::GetTextValue(store, "weather.api_host"));
    if (IsWeatherPlaceholder(cfg.key)) cfg.key.clear();
    if (IsWeatherPlaceholder(cfg.host)) cfg.host.clear();
    // 工单 60 S-06 **客户端执行闸**（第二道；第一道 = 配置面 WebConfigModel::
    // SetTextValue 写入闸，Web/串口/MCP 三通道共用）。NVS 可能被旧固件、其它写入
    // 路径或脏数据带进非官方域——执行侧独立复核：非和风官方域一律忽略（回落出厂
    // 默认），**绝不把 X-QW-Api-Key 发往该域**（断"改 host 指向自签 TLS 域名外带
    // Key"链，ADR-0002）。副作用：host 被忽略 → cfg.ok()=false → 天气页走未配置
    // 引导态（降级契约，不伪造数据）。
    if (!cfg.host.empty() && !IsOfficialWeatherHost(cfg.host)) {
        ESP_LOGW(TAG, "weather.api_host 非和风官方域，已忽略（视同未配置）：%s",
                 cfg.host.c_str());
        cfg.host.clear();
    }
    if (cfg.key.empty()) {
        const std::string fallback = WEATHER_API_KEY;
        if (!IsWeatherPlaceholder(fallback)) cfg.key = fallback;
    }
    if (cfg.host.empty()) {
        const std::string fallback = StripScheme(WEATHER_API_HOST);
        // 出厂默认（编译期 secret_config.h）同样过白名单：占位值与非官方域都不采用
        if (!IsWeatherPlaceholder(fallback) && IsOfficialWeatherHost(fallback)) {
            cfg.host = fallback;
        } else if (!fallback.empty() && !IsWeatherPlaceholder(fallback)) {
            ESP_LOGW(TAG, "出厂默认 weather host 非官方域，已忽略：%s", fallback.c_str());
        }
    }
    cfg.city = WeatherCityOr(store);
    configured_.store(cfg.ok());
    return cfg;
}

std::string QWeatherClient::ResolveLocation(const Config& cfg) {
    SettingsStore* store = DeviceSettings();
    const std::string cached_city = store->GetString("ui", "weather.lcity", "");
    const std::string loc_lat = store->GetString("ui", "weather.loclat", "");
    const std::string loc_lon = store->GetString("ui", "weather.loclon", "");
    // 工单 58：v1 路径式经纬度定位——缓存命中条件收紧为 lat+lon 双非空
    //（v7 时代仅存 locid 的旧缓存自动触发 geo 重解析补存；locid 继续落 NVS
    // 作缓存参照，不再进请求 URL）。返回 "{lat}/{lon}" 路径段（两位小数）。
    if (cached_city == cfg.city && !loc_lat.empty() && !loc_lon.empty()) {
        geo_fails_.store(0);  // 工单 57：缓存命中 = 定位链健康，记账即清
        return loc_lat + "/" + loc_lon;
    }
    const std::string url = "https://" + cfg.host +
                            "/geo/v2/city/lookup?location=" + UrlEncode(cfg.city) +
                            "&lang=zh&number=1";
    std::string body;
    if (!HttpGet(url, cfg.key, &body)) {
        geo_fails_.store(geo_fails_.load() + 1);  // 工单 57：geo 失败记账（退避调度）
        return "";
    }
    double lat = 0, lon = 0;
    std::string name, id;
    if (!ParseCityLookup(body, &lat, &lon, &name, &id)) {
        geo_fails_.store(geo_fails_.load() + 1);
        std::lock_guard<std::mutex> lock(mutex_);
        last_error_ = "GeoAPI 无匹配: " + cfg.city;
        ESP_LOGW(TAG, "GeoAPI 城市解析失败（city=%s）", cfg.city.c_str());
        return "";
    }
    geo_fails_.store(0);
    char lat_s[16], lon_s[16];
    std::snprintf(lat_s, sizeof(lat_s), "%.2f", lat);  // v1 路径参数：最多两位小数
    std::snprintf(lon_s, sizeof(lon_s), "%.2f", lon);
    store->SetString("ui", "weather.locid", id);
    store->SetString("ui", "weather.loclat", lat_s);
    store->SetString("ui", "weather.loclon", lon_s);
    store->SetString("ui", "weather.lcity", cfg.city);
    ESP_LOGI(TAG, "GeoAPI 定位: %s -> %s (%s,%s) id=%s", cfg.city.c_str(), name.c_str(),
             lat_s, lon_s, id.c_str());
    return std::string(lat_s) + "/" + lon_s;
}

bool QWeatherClient::HttpGet(const std::string& url, const std::string& api_key,
                             std::string* body) {
    esp_http_client_config_t cfg = {};
    cfg.url = url.c_str();
    cfg.timeout_ms = 10000;
    cfg.buffer_size = 2048;
    cfg.crt_bundle_attach = esp_crt_bundle_attach;  // TLS 证书链
    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (client == nullptr) {
        return false;
    }
    esp_http_client_set_header(client, "X-QW-Api-Key", api_key.c_str());
    esp_http_client_set_header(client, "Accept-Encoding", "gzip");
    esp_http_client_set_header(client, "User-Agent", "rlcd-esp32-weather/1.0");
    bool ok = false;
    if (esp_http_client_open(client, 0) == ESP_OK) {
        // 工单 51（审计 P2）：留存 Content-Length（chunked/未知时为 0）供读完
        // 后核对字节数——截断响应不再冒充成功。
        const int content_length = esp_http_client_fetch_headers(client);
        if (content_length >= 0) {
            // 工单 33：拉取瞬态归因打点——boot 全程 min 的最深谷点实测出现在本窗口
            // （evidence/t33 base_boot1/2：fetch 期 minimal 632-2808B）。headers 完成
            // = DNS+TCP+TLS 握手已支付；body 完成 = 响应体（gzip 原文）已入堆。
            // 与 fetch_begin/end 组合可把瞬态拆到 握手/下载/解析 三段。
            LogHeapProbe("qw_http_headers");
            const int status = esp_http_client_get_status_code(client);
            if (status == 200) {
                std::string raw;
                char buf[1024];
                int n = 0;
                bool read_error = false;   // 工单 51：esp_http_client_read <0 = 传输错误，
                bool oversize = false;     //  与 0（EOF）区分；超限=异常而非静默丢弃
                while ((n = esp_http_client_read(client, buf, static_cast<int>(sizeof(buf)))) > 0) {
                    if (raw.size() + static_cast<size_t>(n) > 131072) {
                        oversize = true;
                        break;
                    }
                    raw.append(buf, static_cast<size_t>(n));
                }
                if (n < 0) {
                    read_error = true;
                }
                if (!read_error && !oversize && content_length > 0 &&
                    raw.size() != static_cast<size_t>(content_length)) {
                    read_error = true;  // 字节数与 Content-Length 不符 = 截断/协议异常
                }
                LogHeapProbe("qw_http_body");
                if (read_error || oversize || raw.empty()) {
                    std::lock_guard<std::mutex> lock(mutex_);
                    last_error_ = oversize ? "响应超限(>128KiB)"
                                           : (read_error ? "响应读取错误/截断" : "空响应");
                    ESP_LOGW(TAG, "响应异常: %s (%s)", url.c_str(), last_error_.c_str());
                } else {
                    // gzip 严格判（工单 51）：带 gzip magic → 解压必须成功，失败不再
                    // 回退把压缩字节当 body（旧回退使坏 gzip 响应以 ok 进解析层，失败
                    // 归因混乱）；无 magic = identity 响应直接采用（本端恒发
                    // Accept-Encoding: gzip，服务器可自选编码，两态均合法）。
                    const bool gzipped = raw.size() >= 2 &&
                                         static_cast<uint8_t>(raw[0]) == 0x1f &&
                                         static_cast<uint8_t>(raw[1]) == 0x8b;
                    if (gzipped) {
                        std::string inflated;
                        if (InflateGzip(raw, &inflated)) {
                            *body = std::move(inflated);
                            ok = true;
                        } else {
                            std::lock_guard<std::mutex> lock(mutex_);
                            last_error_ = "gzip 解压失败";
                            ESP_LOGW(TAG, "gzip 解压失败 (raw=%u B): %s",
                                     static_cast<unsigned>(raw.size()), url.c_str());
                        }
                    } else {
                        *body = std::move(raw);
                        ok = true;
                    }
                }
            } else {
                std::lock_guard<std::mutex> lock(mutex_);
                char err[64];
                std::snprintf(err, sizeof(err), "HTTP %d", status);
                last_error_ = err;
                ESP_LOGW(TAG, "请求失败 %s (HTTP %d)", url.c_str(), status);
            }
        } else {
            std::lock_guard<std::mutex> lock(mutex_);
            last_error_ = "响应头读取失败";
            ESP_LOGW(TAG, "请求失败（headers）: %s", url.c_str());
        }
    } else {
        std::lock_guard<std::mutex> lock(mutex_);
        last_error_ = "网络错误";
        ESP_LOGW(TAG, "请求失败（网络/TLS）: %s", url.c_str());
    }
    esp_http_client_cleanup(client);
    return ok;
}

void QWeatherClient::RunFetchCycle(const Config& cfg, bool retry_only) {
    // 工单 57：端点粒度独立拉取/记账/提交。retry_only = 退避重试轮，只重拉
    // 连败计数 >0 的端点（配额节约 + 成功区缓存零扰动）；全量轮（30min 大
    // 周期 / 手动刷新）拉全三端点。缓存提交保持"成功才覆盖"（票 49）且逐
    // 端点独立——v7 时代 current 失败即丢弃同轮 daily/hourly 结果的三区
    // 寿命耦合一并解除（票 57 缺口①的提交侧配套）。
    const bool want[3] = {
        !retry_only || ep_fails_[0].load() > 0,
        !retry_only || ep_fails_[1].load() > 0,
        !retry_only || ep_fails_[2].load() > 0,
    };
    const std::string location = ResolveLocation(cfg);  // "{lat}/{lon}"（geo 记账内置）
    if (location.empty()) {
        return;  // 全端点依赖经纬度：geo 失败本轮零天气请求（退避由 geo_fails_ 调度）
    }
    // 工单 58：v1 路径式 URL（localTime=true 本地时间形态——update_time/日期/
    // 日出日落语义依赖；lang=zh 现象文案本地化）。路径段为纯数字无需编码。
    const std::string base = "https://" + cfg.host + "/weather/v1/";

    WeatherNow now;
    bool now_ok = false;
    std::string body;
    if (want[0]) {
        if (HttpGet(base + "current/" + location + "?lang=zh&localTime=true",
                    cfg.key, &body)) {
            now_ok = ParseWeatherCurrent(body, &now);
            if (!now_ok) {
                std::lock_guard<std::mutex> lock(mutex_);
                last_error_ = "实况响应解析失败";
                ESP_LOGW(TAG, "实况响应解析失败 (len=%zu)", body.size());
            }
        }
        ep_fails_[0].store(now_ok ? 0 : ep_fails_[0].load() + 1);
    }
    std::vector<WeatherForecastDay> days;
    WeatherNow daily_sun;  // 独立接收 daily 日出/日落（重试轮 now_ok=false 亦不丢）
    bool days_ok = false;
    if (want[1]) {
        if (HttpGet(base + "daily/" + location + "?days=5&lang=zh&localTime=true",
                    cfg.key, &body)) {
            days_ok = ParseWeatherDaily(body, 5, &days, &daily_sun);
            if (!days_ok) {
                ESP_LOGW(TAG, "每日预报解析失败/为空 (len=%zu)", body.size());
            }
        }
        ep_fails_[1].store(days_ok ? 0 : ep_fails_[1].load() + 1);
    }
    // 工单 44（票 58 切 v1）：逐小时（折线图数据源）。独立请求、独立成败——
    // 失败/HTTP 4xx（403 额度/429 限流 → HttpGet 拒绝，Parse 不触及）只影响
    // 折线图区：保留上次成功的 hourly 缓存，current/daily 区完全不受影响。
    std::vector<WeatherHour> hours;
    bool hours_ok = false;
    if (want[2]) {
        if (HttpGet(base + "hourly/" + location + "?hours=24&lang=zh&localTime=true",
                    cfg.key, &body)) {
            hours_ok = ParseWeatherHourly(body, 24, &hours);
            if (!hours_ok) {
                ESP_LOGW(TAG, "逐小时解析失败/为空 (len=%zu)：折线图区维持缓存/隐藏",
                         body.size());
            }
        } else {
            ESP_LOGW(TAG, "逐小时请求失败：折线图区维持缓存/隐藏（不影响 current/daily）");
        }
        ep_fails_[2].store(hours_ok ? 0 : ep_fails_[2].load() + 1);
    }

    // ---- 逐端点独立提交（票 49 "成功才覆盖"语义在端点粒度保持）----
    const bool any_ok = now_ok || days_ok || hours_ok;
    const bool scope_all_ok = (!want[0] || now_ok) && (!want[1] || days_ok) &&
                              (!want[2] || hours_ok);
    const bool fails_clear = ep_fails_[0].load() == 0 && ep_fails_[1].load() == 0 &&
                             ep_fails_[2].load() == 0 && geo_fails_.load() == 0;
    if (now_ok) {
        now.city = cfg.city;  // 展示用户配置城市（GeoAPI 规范名仅日志）
        now.fetched_unix = static_cast<int64_t>(std::time(nullptr));
    }
    // 日志计数在 move 前取（moved-from vector 的 size 不可依赖）
    const int days_n = days_ok ? static_cast<int>(days.size()) : 0;
    const int hours_n = hours_ok ? static_cast<int>(hours.size()) : 0;
    // 工单 58 Phase D：v1 复核四项的首条值同样在 move 前取（拷贝小结构，成本可忽略）
    const WeatherForecastDay d0 = (days_n > 0) ? days[0] : WeatherForecastDay();
    const WeatherHour h0 = (hours_n > 0) ? hours[0] : WeatherHour();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        CommitWeatherSun(&now_, now_ok ? &now : nullptr, now_ok, daily_sun, days_ok);
        if (days_ok) {
            forecast_ = std::move(days);
        }
        if (hours_ok) {
            hourly_ = std::move(hours);
        }
        if (scope_all_ok && fails_clear) {
            last_error_.clear();  // 本轮范围全成 + 无遗留连败：错误态清零
        }
    }
    if (!any_ok) {
        return;  // 全败：缓存保留降级显示（退避调度由 TaskMain 按 policy 计算）
    }
    if (now_ok) {
        ever_succeeded_ = true;
    }
    // 工单 57 数据到达活刷新（缺口②客户端侧）：任一端点成功 → PostRedraw 即时
    // 上屏——重试轮 daily/hourly 单独回填也触发（旧实现仅 now_ok 才刷）。
    // 页面侧活刷新（home 250ms 轮询 / weather 1Hz OnRedraw 内容 diff）为另
    // 一半，sim §24 两场景断言固化契约。
    RequestRedraw();
    if (now_ok) {
        char temp_s[16];
        std::snprintf(temp_s, sizeof(temp_s), "%d",
                      static_cast<int>(std::lroundf(now.temp_c)));
        ESP_LOGI(TAG, "天气更新成功: %s %s %s°C（预报 %d 天，逐小时 %d 条）",
                 now.city.c_str(), now.text.c_str(), temp_s, days_n, hours_n);
        // 工单 53 Phase D 真凭据实调留证：三字段非空+量级核对（-1 = 缺字段/null，逐项降级）
        ESP_LOGI(TAG, "天气三字段: 气压=%dhPa 能见度=%dkm 云量=%d%%", now.pressure_hpa,
                 now.visibility_km, now.cloud_percent);
        // 工单 58 Phase D 真凭据实调留证（v1 复核四项，对照 R1 文档构造样）：
        // ① 更新=validTime 本地形态 HH:MM（localTime=true；空串 = ExtractHHMM 不兼容现网形态）
        // ② 首条日期 vs 今日=daily 本地日界（localTime=true 下首条应=设备当天，时区 +8）
        // ③ 现象码三段（current/daily 首条/hourly 首条）=condition.code 值域抽样，应落
        //    61 码映射表（100..999）；首时 vs 现时=hourly 本地小时对齐（差 0..1h 正常）
        // ④ UV=current.uvIndex 直填（-1=缺字段；v1 起不依赖 daily 成功，票 58 路径简化）
        std::time_t now_t = std::time(nullptr);
        struct tm lt = {};
        localtime_r(&now_t, &lt);
        ESP_LOGI(TAG,
                 "天气v1复核: UV=%d 更新=%s 现象码=%d/%d/%d 首条=%04d-%02d-%02d(今日%04d-%02d-%02d)"
                 " 首时=%d(现%d时)",
                 now.uv_index, now.update_time.c_str(), now.icon_code, d0.icon_code,
                 h0.icon_code, d0.year, d0.month, d0.day, lt.tm_year + 1900, lt.tm_mon + 1,
                 lt.tm_mday, h0.hour, lt.tm_hour);
        // 工单 59 R3 增补：归因透传现网实证（决策点活数据；R4 起屏上文案为
        // PageChrome 静态 "By QWeather"，本行仍是现网 attributions 形态审计通道）
        ESP_LOGI(TAG, "天气归因: [%s]", now.attribution.c_str());
    } else {
        // 工单 57：重试轮 current 未参与/未成功但 daily/hourly 有回填——留痕
        ESP_LOGI(TAG, "重试轮回填: 预报 %d 天，逐小时 %d 条（实况缓存保留，活刷新已投递）",
                 days_n, hours_n);
    }
}

}  // namespace host
}  // namespace rlcd_ui
