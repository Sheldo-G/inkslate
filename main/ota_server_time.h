#pragma once

// OTA server_time → 系统时钟纯换算（工单 22）。无 ESP 依赖，宿主可断言
// （ui/tests/test_framework.cc 第 16 节共用本头，同一事实来源）。
//
// 缺陷背景：旧实现在 ota.cc CheckVersion 里把 timestamp + timezone_offset
// （本地墙钟毫秒）直接当 UTC epoch settimeofday。NTP 同步失败时该回退值
// 无人纠正，系统时间偏 +offset（真机实证 +8h，见工单 07/11 Comments）。
//
// 语义契约：CLOCK_REALTIME 恒存 UTC epoch。显示时区由 TZ 环境变量统一入口
// （boards/waveshare-s3-rlcd-4.2/managers/timezone_config.h::ApplyTimezoneEnv，
// NVS 优先）经 localtime_r 应用；服务端 timezone_offset 若再计入系统时间，
// 显示链路会把时区加两遍。

#include <cstdint>
#include <sys/time.h>

namespace ota_server_time {

// timestamp_ms：server_time.timestamp（UTC epoch 毫秒）。
// timezone_offset_minutes：server_time.timezone_offset（分钟，东为正）——按上述
// 契约**不计入**系统时间（参数保留以固定调用方语义并供日志诊断），显示时区
// 只经 TZ 环境变量/localtime_r 应用。
// 返回 false 表示入参非法（未写 *out）。
inline bool ToUtcTimeval(int64_t timestamp_ms, int /*timezone_offset_minutes*/,
                         struct timeval* out) {
    if (timestamp_ms < 0 || out == nullptr) {
        return false;
    }
    // [工单 22 修复] 旧逻辑此处 ts += timezone_offset*60*1000（把本地墙钟当 UTC），
    // NTP 失败回退时系统时间 +offset 跳变；现直接写 UTC。
    out->tv_sec = static_cast<time_t>(timestamp_ms / 1000);
    out->tv_usec = static_cast<decltype(out->tv_usec)>(timestamp_ms % 1000) * 1000;
    return true;
}

}  // namespace ota_server_time
