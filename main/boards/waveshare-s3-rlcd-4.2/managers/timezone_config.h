#pragma once

// 时区应用统一入口（工单 07）。
//
// 背景：fork 原有三处 setenv("TZ", TIMEZONE_STRING)（data_update_task 开机、
// sensor_manager init/syncNtpTime 前后）都写编译期常量，会把用户经设置页/MCP/
// 串口写入的 NVS 时区（ns="ui" key="timezone"）覆盖掉。本头文件把"读 NVS 优先、
// 缺省回退编译期默认"收敛为唯一实现，全部 setenv 入口改走 ApplyTimezoneEnv()。
//
// 仅板级目标编译（依赖 settings.h / secret_config.h / esp_log）。
#include <esp_log.h>

#include <cstdlib>
#include <string>

#include "secret_config.h"  // TIMEZONE_STRING（编译期缺省）
#include "settings.h"       // NVS 包装

namespace rlcd_board {

// 读用户时区设置；未设置/读失败回退编译期缺省（行为与改造前一致）。
inline std::string ReadTimezoneSetting() {
    Settings s("ui", false);
    return s.GetString("timezone", TIMEZONE_STRING);
}

// setenv("TZ", <NVS 优先>) + tzset()，进程级即时生效（localtime_r 立即跟随）。
inline void ApplyTimezoneEnv() {
    const std::string tz = ReadTimezoneSetting();
    setenv("TZ", tz.c_str(), 1);
    tzset();
    ESP_LOGI("Timezone", "时区已应用: %s", tz.c_str());
}

}  // namespace rlcd_board
