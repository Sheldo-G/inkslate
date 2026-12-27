#ifndef RLCD_UI_HOST_WEATHER_RETRY_POLICY_H
#define RLCD_UI_HOST_WEATHER_RETRY_POLICY_H

// 天气单请求失败退避策略（工单 57，纯判定段——设备 qweather_client 与宿主
// 断言测试同一事实来源，micmap_policy.h 先例；零依赖仅 <cstdint>）。
//
// 背景（票 57 缺口①）：44 号"单请求独立失败→该区隐藏"降级正确，但失败子
// 请求要等 30 分钟大周期才重试——一次瞬态失败 = 最长 30 分钟信息缺失（47
// 终验期用户现场撞见：单 boot daily/hourly 瞬态失败，主页三格 + 天气页预报带/
// 折线图空窗）。
//
// 策略（票面 2-5 分钟退避窗 + jitter + 连续失败上限）：
// - 退避序列：第 1/2/3 次连续失败后分别 2min / 3.5min / 5min 重试（恰覆盖
//   票面 2-5 分钟窗）；jitter ∈ [0, 30s] 由调用方注入（设备 esp_random()，
//   防多端点/多设备同步风暴；策略函数取 jitter 入参 → 宿主可测确定性）。
// - 连续失败上限 kWeatherRetryMax = 3：第 3 次重试仍失败（fails=4）→ 退避
//   函数归 0 = exhausted，停短周期重试交回 30min 大周期（大周期为全量轮，
//   成功即清零重新武装）。上限双重动机：配额有界 + QWeather 错误码文档
//   纪律（持续错误请求被视为攻击 → 429/账号冻结风险，尤其 403 欠费/无权限
//   类持久错误）。手动刷新（串口/语音/页内长按 → RequestRefresh）恒为全量
//   轮且重置计数 = 用户侧逃生门。
// - "成功才覆盖"语义不变（票 49）：本策略只调度重试时机，缓存提交纪律在
//   qweather_client RunFetchCycle（票 57 将其细化为逐端点独立提交——v7 时代
//   current 失败丢弃同轮 daily/hourly 结果的耦合一并解除）。
//
// 配额核算（票 57 验收项，对照 58 三查① 免费档 5 万次/月）：
// - 健康态：3 端点 × 48 大周期/天 = 144 次/天（geo NVS 缓存命中 ≈0）。
// - 最坏持久失败（全端点每轮皆败，服务端可达而报错——冻结风险最高的形态）：
//   每 30min 窗 = 大周期 3 + 重试 3 轮 × 3 端点 = 12 次 → 576 次/天 →
//   ~17.3k 次/月 = 免费档 35%，有界 ✓。无上限的旧 2min 短重试形态同场景
//   = 3×720+ 次/天（>21k/天）——本策略同时是配额/冻结保护。
// - 瞬态失败（47 事故形态）：单次失败 + 1 次重试成功 = +1..3 次，可忽略。
//   网络不可达类失败（DNS/TLS，未触服务端）不计入和风配额，同受上限约束。

#include <cstdint>

namespace rlcd_ui {
namespace host {

// 连续失败重试轮数上限（第 n 次失败后的退避见 WeatherRetryBackoffMs；
// n > kWeatherRetryMax → 0 = exhausted，交回 30 分钟大周期）
constexpr int kWeatherRetryMax = 3;

// jitter 上限（ms）：调用方注入 [0, kWeatherRetryJitterMaxMs]，越界夹取
constexpr uint32_t kWeatherRetryJitterMaxMs = 30000;

// 第 n 次连续失败（n≥1）后的基础退避：2min / 3.5min / 5min（票面 2-5 分钟
// 窗三点序列）；n≤0（无失败）或 n>kWeatherRetryMax（exhausted）→ 0 = 不安排
// 短周期重试。
inline uint32_t WeatherRetryBackoffMs(int fails) {
    switch (fails) {
        case 1: return 120000;   // 2 min
        case 2: return 210000;   // 3.5 min
        case 3: return 300000;   // 5 min（上限轮，此后 exhausted）
        default: return 0;
    }
}

// 实际重试等待 = 基础退避 + jitter（夹取 [0, kWeatherRetryJitterMaxMs]）；
// exhausted / 无失败 → 0。窗口断言用：delay(n, 0) ≤ delay(n, j) ≤ delay(n, 0)+30s。
inline uint32_t WeatherRetryDelayMs(int fails, uint32_t jitter_ms) {
    const uint32_t base = WeatherRetryBackoffMs(fails);
    if (base == 0) {
        return 0;
    }
    if (jitter_ms > kWeatherRetryJitterMaxMs) {
        jitter_ms = kWeatherRetryJitterMaxMs;
    }
    return base + jitter_ms;
}

// 配额核算回归签名（票 57 验收项数值固化——改任何退避参数须同步重算并在
// 宿主断言中更新，防无声超预算）：
// 每 30min 窗最坏 = 大周期 3 端点 + kWeatherRetryMax 轮 × 3 端点
inline int WeatherRetryWorstPerWindow() {
    return 3 + kWeatherRetryMax * 3;   // = 12
}
inline int WeatherRetryWorstPerDay() {
    return WeatherRetryWorstPerWindow() * 48;   // 30min 窗 × 48 = 576
}
inline int WeatherRetryWorstPerMonth() {
    return WeatherRetryWorstPerDay() * 30;      // = 17280 < 50000（58 三查①免费档）
}

}  // namespace host
}  // namespace rlcd_ui

#endif  // RLCD_UI_HOST_WEATHER_RETRY_POLICY_H
