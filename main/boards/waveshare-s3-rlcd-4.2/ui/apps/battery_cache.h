#ifndef RLCD_UI_APPS_BATTERY_CACHE_H
#define RLCD_UI_APPS_BATTERY_CACHE_H

// 电量页面侧 10s 采样缓存（工单 51 延后项 1：page_chrome / home_page / menu_page
// 三份同款拷贝收敛为单一实现）。BatteryProvider 契约：GetLevelPercent 含采样
// 开销（设备端 ADC 10 次平均 + EMA），1Hz OnRedraw 的页面必须缓存降频。
// 纯逻辑件（零 LVGL/ESP 依赖，include 审计白名单内），宿主断言见
// ui/tests/test_framework.cc TestBatteryCache。
//
// 语义（与合并前三份拷贝逐处一致）：
// - level() == kUnknown(-2) = 从未采样（-1 是 BatteryProvider 的"电量未知"
//   合法返回值，两值不得混同——page_chrome 原注释纪律）；
// - 首次 Tick 必采样；此后 uint32 毫秒**有符号差** >= 10000 才再采样
//   （回绕安全，原三份拷贝同款算式）；
// - battery == nullptr 不采样（level 维持现值，原三份拷贝同款守卫）；
// - Reset() = 强制重建后首刷重新采样（page_chrome/home_page 原复位段）。
#include <cstdint>

#include "ui/framework/services.h"  // BatteryProvider

namespace rlcd_ui {

class BatteryCache {
public:
    static constexpr int kUnknown = -2;             // 尚未采样
    static constexpr int32_t kIntervalMs = 10000;   // BatteryProvider 10s 契约

    void Tick(BatteryProvider* battery, uint32_t now_ms) {
        if (battery == nullptr) {
            return;
        }
        if (level_ == kUnknown ||
            static_cast<int32_t>(now_ms - last_ms_) >= kIntervalMs) {
            level_ = battery->GetLevelPercent();
            charging_ = battery->IsCharging();
            last_ms_ = now_ms;
        }
    }

    void Reset() {
        level_ = kUnknown;
        charging_ = false;
        last_ms_ = 0;
    }

    int level() const { return level_; }          // 0..100；-1 未知；-2 未采样
    bool charging() const { return charging_; }
    // home_page 状态行输入映射（原址逐字）：未采样按"未知"上报
    int display_percent() const { return level_ == kUnknown ? -1 : level_; }

private:
    int level_ = kUnknown;
    bool charging_ = false;
    uint32_t last_ms_ = 0;
};

}  // namespace rlcd_ui

#endif  // RLCD_UI_APPS_BATTERY_CACHE_H
