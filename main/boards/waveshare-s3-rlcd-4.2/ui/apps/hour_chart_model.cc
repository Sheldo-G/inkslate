// 24h 折线图纯逻辑实现（工单 44）。几何契约/选型理由见 hour_chart_model.h 头注释；
// 宿主断言测试见 ui/tests/test_framework.cc §23。
#include "ui/apps/hour_chart_model.h"

#include <cmath>
#include <cstdio>

namespace rlcd_ui {

void HourChartModel::NiceScale(float tmin, float tmax, int* out_min, int* out_max,
                               int* out_step) {
    if (out_min == nullptr || out_max == nullptr || out_step == nullptr) {
        return;
    }
    if (tmin > tmax) {
        const float t = tmin;
        tmin = tmax;
        tmax = t;
    }
    const int lo = static_cast<int>(std::floor(tmin));
    const int hi = static_cast<int>(std::ceil(tmax));
    const int span = hi - lo;  // 恒温时 span=0 → step1，零跨度区间（TempToY 走中线）
    int step;
    if (span <= 4) step = 1;
    else if (span <= 8) step = 2;
    else if (span <= 20) step = 5;
    else step = 10;
    // floor/ceil 到 step 整数倍（负温：floor 除法向下取整）
    auto floor_mul = [step](int v) { return (v >= 0 ? v / step : (v - step + 1) / step) * step; };
    auto ceil_mul = [step](int v) { return (v >= 0 ? (v + step - 1) / step : v / step) * step; };
    *out_min = floor_mul(lo);
    *out_max = ceil_mul(hi);
    *out_step = step;
}

int HourChartModel::TempToY(float temp_c, int scale_min, int scale_max, int plot_top,
                            int plot_h) {
    if (plot_h <= 0) {
        return plot_top;
    }
    if (scale_max <= scale_min) {
        return plot_top + plot_h / 2;  // 恒温：绘图区中线
    }
    const float ratio = (temp_c - static_cast<float>(scale_min)) /
                        static_cast<float>(scale_max - scale_min);
    int y = plot_top + plot_h - static_cast<int>(std::lround(ratio * plot_h));
    if (y < plot_top) y = plot_top;
    if (y > plot_top + plot_h) y = plot_top + plot_h;
    return y;
}

int HourChartModel::IndexToX(int index, int count, int x0, int plot_w) {
    if (count <= 0 || plot_w <= 0) {
        return x0;
    }
    const int slot = plot_w / count;
    return x0 + slot * index + slot / 2;
}

int HourChartModel::NowToX(int base_hour, int now_hour, int now_minute, int count, int x0,
                           int plot_w) {
    if (count <= 0 || plot_w <= 0) {
        return -1;
    }
    if (now_minute < 0) now_minute = 0;
    if (now_minute > 59) now_minute = 59;
    const int diff = ((now_hour - base_hour) % 24 + 24) % 24;
    if (diff > 12) {
        return -1;  // 时钟早于数据首条（或数据跨日失效）：隐藏标记
    }
    const float f = static_cast<float>(diff) + now_minute / 60.0f;
    if (f > static_cast<float>(count - 1)) {
        return -1;  // 超出数据窗（部分拉取/缓存过期）：隐藏标记
    }
    const float slot = static_cast<float>(plot_w) / static_cast<float>(count);
    return x0 + static_cast<int>(std::lround(slot * (f + 0.5f)));
}

int HourChartModel::PopToBarH(int pop, int max_h) {
    if (max_h <= 0 || pop <= 0) {
        return 0;
    }
    if (pop > 100) {
        pop = 100;
    }
    const int h = static_cast<int>(std::lround(pop * max_h / 100.0));
    return h > max_h ? max_h : h;
}

bool HourChartModel::IsLabelIndex(int index) {
    return index >= 0 && index % kLabelEvery == 0;
}

void HourChartModel::FormatHourLabel(int hour, char* buf, size_t buf_size) {
    if (buf == nullptr || buf_size == 0) {
        return;
    }
    if (buf_size < 3) {
        buf[0] = '\0';  // 放不下 "HH"：写空串，不截半
        return;
    }
    const int h = ((hour % 24) + 24) % 24;
    std::snprintf(buf, buf_size, "%02d", h);
}

int HourChartModel::ArgMaxTemp(const std::vector<WeatherHour>& hours) {
    int best = -1;
    for (size_t i = 0; i < hours.size(); ++i) {
        if (best < 0 || hours[i].temp_c > hours[static_cast<size_t>(best)].temp_c) {
            best = static_cast<int>(i);
        }
    }
    return best;
}

int HourChartModel::ArgMinTemp(const std::vector<WeatherHour>& hours) {
    int best = -1;
    for (size_t i = 0; i < hours.size(); ++i) {
        if (best < 0 || hours[i].temp_c < hours[static_cast<size_t>(best)].temp_c) {
            best = static_cast<int>(i);
        }
    }
    return best;
}

}  // namespace rlcd_ui
