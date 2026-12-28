#ifndef ACTIVATION_RETRY_POLICY_H
#define ACTIVATION_RETRY_POLICY_H

// 激活/OTA 调用退避重试策略（工单 55，纯判定段——设备 application.cc
// CheckNewVersion 与宿主断言测试同一事实来源；形态沿工单 57
// weather_retry_policy.h 先例：阶梯 + jitter + cap + exhausted 交回下一触发点，
// 零依赖仅 <cstdint>）。
//
// 背景（票 55）：RSSI ≤-85 时激活/OTA HTTPS 挂起 >290s 无超时保护（Phase D
// 实证 session1_BEF.log：`Ota: Current version` 后 290s+ 全静默无错误日志）。
// 根因链（IDF 5.5.6 esp_tls.c/esp_tls_mbedtls.c 源码核定）：
// - 78/esp-ml307 3.6.3 EspSsl::Connect 用 esp_tls_conn_new_sync 且 **不设
//   cfg.timeout_ms**；IDF 侧 timeout_ms<=0 时 conn_new_sync 的 while(1) 无总
//   时长检查——SO_RCVTIMEO 10s 到点 → mbedtls WANT_READ → 无限重试循环
//   （非死锁，是无预算循环），弱信号丢包重传下即 >290s 挂起；
// - 组件 HttpClient::timeout_ms_（默认 30s）只守护 header/content 读取等待，
//   守护不到 connect/handshake 段；SetTimeout 收紧对挂起形态无效（但仍有
//   价值，见 kOtaHttpTimeoutMs）；
// - 上游 3.8.0（2026-10-16）已修 transport 层（EspTcp 非阻塞 connect 10s、
//   EspSsl select 化），但 3.7+ 为 breaking API（NetworkResult/std::expected、
//   GetLastError 移除、C++23）——升级波及全仓 Http/Mqtt/WebSocket 调用面，
//   超本票"改动面收敛"边界，另立后续票。3.6.x 线无 backport（changelog 核）。
// 因此超时保护落在**应用层总预算守护**（RunGuardedOtaCall：常驻 worker 任务
// 执行 OTA 调用 + EventGroup 限时等待；worker 僵尸唯一、零堆积泄漏）。
//
// 与旧 CheckNewVersion 循环的合并口径（票面方向 2"不双轨"）：
// - 旧：MAX_RETRY=10、delay 10s 起逐轮翻倍（10/20/40/.../2560，Σ≈85min）、
//   无 jitter、**单次调用无预算**（挂起=整个循环停摆，10 轮语义失效）；
// - 新：cap 仍 10（第 10 次失败退出→InitializeProtocol 继续，exhausted 交回
//   点=协议初始化/下次 boot，激活无 30min 大周期语义——不新增后台哨兵，
//   收敛改动面）；阶梯改 min(10×2^(n-1), 120)s（Σ 等待 750s=12.5min 有界）
//   + jitter [0,5s]（单设备单端点场景，无需 57 的 30s 级防风暴窗）；
//   单次调用预算 kActivationCallBudgetMs——挂起被斩断进重试记账，循环语义
//   恢复有效。旧翻倍序列在 cap 内前 4 档（10/20/40/80）逐值相同，健康网络
//   首档等待 10s 不变（成功路径零变化，宿主断言固化）。
//
// 最坏总时长核算（弱信号持续挂起，每轮耗尽预算）：
//   10 × 45s（预算） + 750s（Σ 阶梯 n=1..9） + 9 × 5s（jitter 上界）
//   = 1245s ≈ 20.8min 后 exhausted 放行 → UI/协议流程可推进（现状 = ∞）。

#include <cstdint>

// 连续失败重试上限（旧 MAX_RETRY=10 量级保持；第 cap 次失败即 exhausted）
constexpr int kActivationRetryMax = 10;

// jitter 上限（ms）：调用方注入 [0, kActivationJitterMaxMs]，越界夹取
constexpr uint32_t kActivationJitterMaxMs = 5000;

// 单次 OTA 调用总预算（ms）：健康路径激活 2-11s（票面 RSSI -49 实测）×4
// 安全系数 ≈ 45s；覆盖组件内部 connect 10s + header/content 守护段；超过
// 即判 ESP_ERR_TIMEOUT 进重试记账（worker 僵尸化等待组件自然返回）。
constexpr uint32_t kActivationCallBudgetMs = 45000;

// ota.cc SetupHttp 的 Http::SetTimeout 收紧值（ms）：组件默认 30000 →
// 15000（健康 P99 11s 余量 36%；在 45s 总预算内给 connect/handshake 段留
// 余量；对挂起形态无效但收紧"已连上响应慢"形态的等待）。
constexpr uint32_t kOtaHttpTimeoutMs = 15000;

// 第 n 次连续失败（n≥1）后的基础退避：min(10×2^(n-1), 120) 秒
// —— 10/20/40/80/120/120/...（前 4 档与旧翻倍序列逐值相同）；
// n≤0（无失败）→ 0；n>kActivationRetryMax → 0 = exhausted（交回
// InitializeProtocol / 下次 boot，不再安排等待）。
inline uint32_t ActivationRetryBaseMs(int n) {
    if (n <= 0 || n > kActivationRetryMax) {
        return 0;
    }
    uint32_t base = 10000;
    for (int i = 1; i < n && base < 120000; ++i) {
        base *= 2;
    }
    return base > 120000 ? 120000 : base;
}

// 实际重试等待 = 基础退避 + jitter（夹取 [0, kActivationJitterMaxMs]）；
// exhausted / 无失败 → 0。
inline uint32_t ActivationRetryDelayMs(int n, uint32_t jitter_ms) {
    const uint32_t base = ActivationRetryBaseMs(n);
    if (base == 0) {
        return 0;
    }
    if (jitter_ms > kActivationJitterMaxMs) {
        jitter_ms = kActivationJitterMaxMs;
    }
    return base + jitter_ms;
}

// 最坏总时长回归签名（改任何参数须同步重算并更新宿主断言，防无声超预算）：
// cap 次调用全耗预算 + n=1..cap-1 档等待全取 jitter 上界。
inline uint32_t ActivationWorstTotalMs() {
    uint32_t total = static_cast<uint32_t>(kActivationRetryMax) * kActivationCallBudgetMs;
    for (int n = 1; n < kActivationRetryMax; ++n) {
        total += ActivationRetryDelayMs(n, kActivationJitterMaxMs);
    }
    return total;  // = 1245000（20.75 min）
}

#endif  // ACTIVATION_RETRY_POLICY_H
