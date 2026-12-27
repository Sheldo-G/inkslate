#ifndef RLCD_UI_HOST_QWEATHER_CLIENT_H
#define RLCD_UI_HOST_QWEATHER_CLIENT_H

// 和风天气设备直连客户端（工单 12，真机层）。
//
// 架构（fork 旧 weather_manager 直连代码仅作参考，本文件按新架构重写）：
// - 实现 rlcd_ui::WeatherProvider：天气页/控制面的唯一数据源；
// - 后台 FreeRTOS 任务拉取（30 分钟周期 + RequestRefresh 手动触发），
//   **不阻塞 UI 线程**；完成后经 ui_host::RequestRedraw（UiRouter::PostRedraw）
//   投递 UI 线程即时上屏，页面 1Hz OnRedraw 亦兜底轮询缓存快照；
// - 请求链（天气 API v1，工单 58 自 WebAPI v7 迁移——v7 于 2027-08-31 停服、
//   2026-12-20 起新用户不可用；三查结论见票 58 Comments）：
//     GeoAPI  /geo/v2/city/lookup?location=<城市>&lang=zh   城市名→经纬度
//             （不在停服清单不动；结果缓存 NVS loclat/loclon/locid/lcity，
//             城市不变不重复请求。LocationID 退役为缓存参照——v1 只认经纬度）
//     实况    /weather/v1/current/{lat}/{lon}?lang=zh&localTime=true
//     预报    /weather/v1/daily/{lat}/{lon}?days=5&lang=zh&localTime=true
//             （days 参数化只取所需 5 天；今天条目回填日出日落 astro.*，
//             UV 已由 current.uvIndex 直填——票 58 撤销 7d 回填路径）
//     逐小时  /weather/v1/hourly/{lat}/{lon}?hours=24&lang=zh&localTime=true
//             （工单 44 折线图；localTime=true 必带——小时标签/日期取本地时间）
//   配额记录（工单 44，票 58 更新）：周期请求数 3（30 分钟周期不变）= 144 次/天
//   /端点组 ≈ 4.4k 次/月。和风已改按量计费：天气和基础服务每月前 50000 次
//   = 0 元（三查①），current/hourly/daily 同档无差别——v7 时代"24h 需高档位"
//   的档位拆分不复存在。HTTP 4xx/5xx（401 鉴权/403 额度/429 限流）由 HttpGet
//   拒绝 → Parse* 不触及 → 缓存保留/折线图区隐藏，降级语义与 v7 时代一致
//   （票 44/53 契约）。⚠️ 官方公告 2027-01-01 起限制 API KEY 认证每日请求量
//   （额度未公布，跟踪项——本项目 ~144 次/天预计远低于限额）。
//   鉴权 header `X-QW-Api-Key: <key>`（官方 authentication 文档对 v1 端点示例
//   同款，三查③；JWT 需 Ed25519 签名，ESP32 侧不引入）；TLS 经 esp_crt_bundle；
//   响应 gzip 经 zlib 解压；
// - 配置链（交付物 4）：NVS（ns="ui"，weather.api_key/weather.api_host/
//   weather.city，经 WebConfigModel 文本 key 契约读写）为准；未设置回退编译期
//   secret_config.h 出厂默认；占位值（your_*）视为未配置 → 页面引导页；
// - 唯一数据源（工单 14 contract）：旧 legacy 镜像缓存已随天气站拆除，
//   框架天气页/语音工具/串口命令全部读本客户端缓存；
// - self.weather.update（AI 覆盖入口）经 WriteFromAi 写同一缓存并刷屏。
//
// 降级（交付物 6）：无 Key → IsConfigured=false（引导页）；断网/超时 →
// 保留上次缓存（fetched_unix 不变 → 页面显示"缓存 · 更新于 HH:MM /
// MM-DD HH:MM 更新"，工单 40），失败退避重试见下；语音会话期间推迟 60s
// 避免抢网。
//
// 单请求失败退避重试（工单 57，策略纯函数 weather_retry_policy.h 宿主可测）：
// - 三子请求（current/daily/hourly）+ geo 独立记账 consecutive fails；
// - 失败端点 2/3.5/5 分钟退避重试（+0..30s jitter 防风暴），重试轮**只重拉
//   失败端点**（配额节约 + 成功区缓存零扰动）；连续 3 轮仍败 → exhausted，
//   交回 30 分钟大周期（全量轮，成功清零重新武装）——上限双重动机：配额
//   有界（最坏 576 次/天 ≈ 免费档 35%，policy 头文件核算）+ 和风错误码文档
//   纪律（持续错误请求 → 429/账号冻结风险）；
// - 手动刷新（串口/语音/页内长按）恒全量轮 + 计数重置（用户意图 + 逃生门）；
// - 缓存提交 = 逐端点独立"成功才覆盖"（票 49 语义保持；票 57 细化粒度——
//   v7 时代 current 失败丢弃同轮 daily/hourly 结果的耦合一并解除）；任一端点
//   成功 → RequestRedraw（数据到达活刷新，票 57 缺口②客户端侧：页面侧
//   home 250ms 轮询 / weather 1Hz OnRedraw + 内容 diff 已是活刷新，sim §24
//   两场景断言固化契约）；
// - 最后错误 + 各端点连续失败计数入 StatusText（weather status 可见）。

#include <atomic>
#include <mutex>
#include <string>
#include <vector>

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include "ui/framework/services.h"

namespace rlcd_ui {
namespace host {

class QWeatherClient : public WeatherProvider {
public:
    static constexpr uint32_t kRefreshCycleMs = 30 * 60 * 1000;  // spec 用户故事 19
    // 工单 57：旧 kRetryMs（从未成功时 2 分钟短重试）退役——失败重试统一走
    // weather_retry_policy.h 退避序列（首档恰为同款 2min，行为连续；上限/jitter
    // 为新增保护）。
    static constexpr uint32_t kAudioDeferMs = 60 * 1000;         // 语音会话推迟

    // 进程单例；构造即启动后台任务（幂等）。ui_host::Initialize 经
    // DeviceWeather() 触发（NVS/网络栈就绪后）。
    static QWeatherClient& Instance();

    // ---- WeatherProvider ----
    WeatherNow GetNow() override;
    std::vector<WeatherForecastDay> GetForecast() override;
    std::vector<WeatherHour> GetHourly() override;  // 工单 44：24h 折线图数据
    void RequestRefresh() override;  // 任意线程：唤醒后台任务立即拉取（工单 57：
                                     // 恒全量轮 + 退避计数重置——exhausted 逃生门）
    void SetCity(const std::string& city) override;  // 持久化 + 触发重解析/刷新
    bool IsConfigured() override;
    bool IsRefreshing() override;

    // self.weather.update（AI 覆盖入口，保留工具语义）：写统一缓存 + 投递刷屏
    //（工单 14 起无 legacy 镜像）。city/text/temp 任一空 → false。
    bool WriteFromAi(const std::string& city, const std::string& text,
                     const std::string& temp, const std::string& update_time);

    // 串口 `weather status` 用摘要（配置/数据/最近错误，单行）
    std::string StatusText();

private:
    QWeatherClient();
    ~QWeatherClient() = default;
    QWeatherClient(const QWeatherClient&) = delete;
    QWeatherClient& operator=(const QWeatherClient&) = delete;

    struct Config {
        std::string key;
        std::string host;
        std::string city;
        bool ok() const { return !key.empty() && !host.empty(); }
    };

    static void TaskMain(void* arg);
    Config LoadConfig();
    // 一轮拉取。retry_only=true（工单 57 退避重试轮）→ 只重拉连续失败 >0 的
    // 端点；false（30min 大周期 / 手动刷新）→ 全量三端点。缓存提交逐端点
    // "成功才覆盖"（票 49）；任一端点成功 → RequestRedraw（活刷新）。
    // 端点/geo 连续失败计数在内部更新（退避调度由 TaskMain 按 policy 计算）。
    void RunFetchCycle(const Config& cfg, bool retry_only);
    // 工单 57：是否存在待退避重试的失败端点（fails ∈ [1, kWeatherRetryMax]）
    bool AnyRetryPending() const;
    // 工单 57：全端点+geo 计数清零（手动刷新/全量轮成功武装复位）
    void ResetRetryCounters();
    // GeoAPI 解析 + NVS 缓存（城市不变零请求）；返回 v1 路径式定位段
    // "<lat>/<lon>"（两位小数；NVS loclat/loclon 缺失时触发 geo 重解析补存——
    // v7 时代仅存 locid 的旧缓存自动升级）；失败返回空串（geo_fails_ 记账）。
    std::string ResolveLocation(const Config& cfg);
    // HTTPS GET + gzip 解压；成功（HTTP 200 且 body 非空）返回 true。
    bool HttpGet(const std::string& url, const std::string& api_key, std::string* body);

    std::mutex mutex_;                      // 保护 now_/forecast_/hourly_/last_error_
    WeatherNow now_;
    std::vector<WeatherForecastDay> forecast_;
    std::vector<WeatherHour> hourly_;       // 工单 44：24h 逐小时（空 = 折线图区隐藏）
    std::string last_error_;
    std::atomic<bool> configured_{false};
    std::atomic<bool> refreshing_{false};
    std::atomic<bool> ever_succeeded_{false};
    // 工单 57：端点级连续失败记账（0=current 1=daily 2=hourly；atomic——任务
    // 线程写 / StatusText 任意线程读）+ geo 记账 + 手动刷新全量标志
    std::atomic<int> ep_fails_[3] = {{0}, {0}, {0}};
    std::atomic<int> geo_fails_{0};
    std::atomic<bool> force_full_{false};
    SemaphoreHandle_t wake_ = nullptr;
    TaskHandle_t task_ = nullptr;
};

}  // namespace host
}  // namespace rlcd_ui

#endif  // RLCD_UI_HOST_QWEATHER_CLIENT_H
