#pragma once

// 时间同步单一职责点（工单 20）。
//
// 背景：改造前 SensorManager::syncNtpTime 与 DataUpdateTask 的年份检查各自输出
// "NTP 同步成功/失败"日志——NTP 实际失败但 RTC/server_time 回退把年份顶到
// 2024+ 时，DataUpdate 在 SensorManager 报"失败"的同刻报"成功"（工单 19
// 观察 2、工单 22 观察 1）；且当时的两条触发路径（DataUpdateTask 周期同步 +
// 旧 USER 双击手动刷新，后者已随 legacy 天气站在工单 14 拆除）共用全局唯一的
// esp_netif_sntp 实例、无串行化。
// 本头把"SNTP 初始化/等待/销毁 + 同步结果日志 + 同步状态查询"收敛为唯一实现。
// 时区统一入口仍为 timezone_config.h（工单 07）：本头不新增任何时区逻辑，
// 仅在同步前后调用其 ApplyTimezoneEnv()。
//
// 结构（沿用工单 22 ota_server_time.h 的"设备与宿主同源纯函数头"模式）：
// - 纯判定段：零 ESP 依赖，宿主（MinGW g++）可编译，ui/tests §17 断言；
// - 设备段（ESP_PLATFORM 内）：inline + 函数级 static（跨 TU 单实例），
//   依赖 esp_netif_sntp / SensorManager(RTC) / timezone_config。
//
// 消费方：
// - data_update_task.cc：SyncNow() 周期同步；IsWallClockValid 决定重试与
//   time_valid 门控（日程提醒/时间跳变保护，判据与改造前一致，零行为回归）；
// - ui/host/device_services.cc DeviceClockProvider::IsTimeSynced → IsTimeValid()
//   （月历页/世界时钟页消费，工单 20 交付 4：数据源指向本职责点单一判据）。

#include <cstdint>
#include <ctime>

#ifdef ESP_PLATFORM  // 设备段依赖（仅设备目标编译；宿主只见上方标准库 + 下方纯判定段）
#include <esp_log.h>
#include <esp_netif_sntp.h>
#include <esp_sntp.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <sys/time.h>

#include <atomic>
#include <mutex>

#include "managers/sensor_manager.h"   // RTC 写入（仅 NTP 真成功时，行为与改造前一致）
#include "managers/timezone_config.h"  // ApplyTimezoneEnv（工单 07，时区唯一入口）
#include "secret_config.h"             // NTP_SERVER
#endif

namespace rlcd_board {
namespace time_sync {

// ---------- 纯判定段（零 ESP 依赖，宿主可编译；设备与测试同一事实来源） ----------

// "墙钟时间合理"的唯一判据：NTP 真同步 / RTC 恢复 / server_time 回退（工单 22）
// 任一来源，年份 >= 2024 即视为有效。取值为改造前 DataUpdateTask 年份检查与
// DeviceClockProvider::IsTimeSynced 手写启发式的同一判据（零行为回归）。
// 注意语义是"时间有效"，不是"NTP 同步成功"——两者不得混同（工单 22 观察 1）；
// NTP 真实结果见设备段 SyncNow() 返回值 / IsNtpSynced()。
inline constexpr int kMinValidYear = 2024;

inline bool IsWallClockValid(const struct tm& local_tm) {
    return (local_tm.tm_year + 1900) >= kMinValidYear;
}

// 同步失败（时间仍无效）后的重试退避：初始 1s、每次翻倍、16s 封顶。
// 序列与改造前 data_update_task.cc ntp_retry_delay_ms 一致。
inline constexpr uint32_t kInitialRetryBackoffMs = 1000;
inline constexpr uint32_t kMaxRetryBackoffMs = 16000;

inline uint32_t NextRetryBackoffMs(uint32_t current_ms) {
    const uint64_t next = static_cast<uint64_t>(current_ms) * 2;  // 防溢出
    return next > kMaxRetryBackoffMs ? kMaxRetryBackoffMs
                                     : static_cast<uint32_t>(next);
}

// UTC tm → epoch 秒（等价 timegm；设备端 newlib 不提供 timegm，故自写纯函数，
// 设备与宿主同源）。工单 51：硬件 RTC 固定存 UTC——写入侧 gmtime_r（见设备段
// SyncNow），读取侧本函数，转换对称、与用户时区无关（修复旧"RTC 存编译期默认
// 时区本地时间 + 读取侧 mktime 按当时 TZ 解释"的不对称：非默认时区重启后偏移）。
// 算法 = Hinnant days_from_civil（与 weather_model EpochDaysFromDate 同款）。
// 只用 tm_year/tm_mon/tm_mday/tm_hour/tm_min/tm_sec；tm_wday/tm_yday/tm_isdst
// 不参与（UTC 语义下无 DST）。字段不做范围校验——调用方来源为 RTC BCD 解码
// 或 gmtime_r 输出，均为合法历法值。
inline time_t TimegmUtc(const struct tm& t) {
    const long long y = t.tm_year + 1900 - (t.tm_mon <= 1 ? 1 : 0);  // 3 月起算年
    const long long era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);            // [0,399]
    const unsigned m = static_cast<unsigned>(t.tm_mon) + 1;               // 1-12
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 +
                         static_cast<unsigned>(t.tm_mday) - 1;            // [0,365]
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;           // [0,146096]
    const long long days = era * 146097LL + static_cast<long long>(doe) - 719468LL;
    return static_cast<time_t>(days * 86400LL + t.tm_hour * 3600LL +
                               t.tm_min * 60LL + t.tm_sec);
}

#ifdef ESP_PLATFORM  // ---------- 设备段（仅设备目标编译） ----------

namespace detail {
// inline 函数的函数级 static：跨 TU 单实例（C++ 语义保证），勿移入匿名 namespace。
inline std::atomic<bool>& NtpSyncedFlag() {
    static std::atomic<bool> s_ntp_synced{false};
    return s_ntp_synced;
}
inline std::mutex& SyncMutex() {
    static std::mutex s_mutex;
    return s_mutex;
}
}  // namespace detail

// 执行一次 NTP 同步（全固件唯一 SNTP 初始化/等待/销毁点）。
// 序列：确认时区 → SNTP init → 最多 5 次 2s 等待 → 真成功则再确认时区 + 写 RTC
// → deinit。结果日志（成功/失败 + 墙钟状态）仅由本函数单点输出。
// 并发语义：周期路径与手动路径同时触发时 try_lock 串行化——已有同步在进行则
// 本次触发直接跳过（返回 false），不阻塞调用方（USER 双击跑在按键回调上下文）。
// 返回：true 当且仅当本次调用真实收到 NTP 服务器响应。"时间有效"（RTC/回退源）
// 是另一回事，见 IsTimeValid() / IsWallClockValid()。
inline bool SyncNow() {
    std::unique_lock<std::mutex> lock(detail::SyncMutex(), std::try_to_lock);
    if (!lock.owns_lock()) {
        ESP_LOGI("TimeSync", "NTP 同步已在进行中，跳过本次触发");
        return false;
    }

    // 同步前确保时区为用户设置值（NVS 优先，工单 07；防止被 ota.cc 的
    // settimeofday 等操作干扰——重应用同一 NVS 值即可纠正）
    ApplyTimezoneEnv();

    ESP_LOGI("TimeSync", "开始 NTP 同步（服务器 %s）", NTP_SERVER);
    esp_sntp_config_t config = ESP_NETIF_SNTP_DEFAULT_CONFIG(NTP_SERVER);
    esp_netif_sntp_init(&config);

    constexpr int kMaxWaitRetries = 5;  // 5 次 × 2s，与改造前一致
    esp_err_t err = ESP_ERR_TIMEOUT;
    for (int attempt = 1; attempt <= kMaxWaitRetries; ++attempt) {
        err = esp_netif_sntp_sync_wait(pdMS_TO_TICKS(2000));
        if (err == ESP_OK) break;
        ESP_LOGI("TimeSync", "等待 NTP 响应... (%d/%d)", attempt, kMaxWaitRetries);
    }
    const bool ntp_ok = (err == ESP_OK);

    time_t now;
    struct tm t;
    time(&now);
    localtime_r(&now, &t);
    if (ntp_ok) {
        detail::NtpSyncedFlag().store(true);
        // NTP 同步成功后再次确认时区（以防其他模块覆盖；NVS 优先，工单 07）
        ApplyTimezoneEnv();
        // 仅真成功才写硬件 RTC（断电保时间；首启 NTP→RTC 行为与改造前一致）。
        // 工单 51：RTC 固定存 UTC（gmtime_r）——读取侧 SensorManager::init /
        // data_update_task 用 time_sync::TimegmUtc 对称还原，与用户时区解耦。
        struct tm t_utc;
        gmtime_r(&now, &t_utc);
        SensorManager::getInstance().setRtcTime(&t_utc);
        ESP_LOGI("TimeSync", "NTP 同步成功: %04d-%02d-%02d %02d:%02d:%02d",
                 t.tm_year + 1900, t.tm_mon + 1, t.tm_mday,
                 t.tm_hour, t.tm_min, t.tm_sec);
    } else if (IsWallClockValid(t)) {
        // 工单 22 观察 1：失败但回退源（RTC/server_time）已把时间顶到有效年份，
        // 不得谎报"NTP 同步成功"——如实报告失败 + 时间仍有效
        ESP_LOGW("TimeSync",
                 "NTP 同步失败；系统时间仍有效（RTC/server_time 回退源）: "
                 "%04d-%02d-%02d %02d:%02d",
                 t.tm_year + 1900, t.tm_mon + 1, t.tm_mday, t.tm_hour, t.tm_min);
    } else {
        ESP_LOGW("TimeSync", "NTP 同步失败；系统时间无效（年份 %d）", t.tm_year + 1900);
    }

    esp_netif_sntp_deinit();
    return ntp_ok;
}

// 开机以来是否至少一次 NTP 真同步成功（严格判据，不含 RTC/server_time 回退）。
inline bool IsNtpSynced() { return detail::NtpSyncedFlag().load(); }

// 当前墙钟时间是否合理有效（实时判定）。ClockProvider::IsTimeSynced 的数据源；
// 判据与改造前 DeviceClockProvider 年份启发式一致（月历提醒/世界时钟零回归）。
inline bool IsTimeValid() {
    time_t now;
    struct tm t;
    time(&now);
    localtime_r(&now, &t);
    return IsWallClockValid(t);
}

#endif  // ESP_PLATFORM

}  // namespace time_sync
}  // namespace rlcd_board
