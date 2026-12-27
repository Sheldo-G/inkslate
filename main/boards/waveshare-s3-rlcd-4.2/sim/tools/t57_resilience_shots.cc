// 工单 57 韧性补强验收截图工具：两场景（数据晚到活刷新 / 单端点失败回填）
// 前后帧对照。与 sim §24 断言同源注入（SimApp + Mock），不断言，只导出
// 400×300 PNG 供 evidence/t57/round1 验收页像素对照。
//
// 场景①（数据晚到）：空缓存构建 weather/home → 注入 → ≤1 tick 活刷新上屏
//   （冻结时钟：分钟 tick 门控不可能触发，上屏只能来自活刷新路径）
// 场景②（单端点失败）：hourly 缺失（折线图区隐藏，成功区在显）→ 回填
//   （折线图区亮起，头部/预报带零扰动）
//
// 用法：
//   cmake --build sim/build/native --target rlcd_t57_shots
//   sim\build\native\rlcd_t57_shots.exe <输出目录>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "sim/core/png_writer.h"
#include "sim/core/sim_app.h"
#include "sim/core/shot_harness.h"  // 工单 51 延后项 4：共享截图 harness

namespace {

using rlcd_sim::SimApp;

// 共享 harness（工单 51 延后项 4）：Pump/Shot/按键序列 = sim/core/shot_harness.h
// 单一实现；g_* 引用绑定让直接推进时间/统计的代码点保持原形态
uint32_t& g_t = rlcd_sim::shot_harness::T();
std::string& g_out = rlcd_sim::shot_harness::Out();
int& g_ok = rlcd_sim::shot_harness::OkCount();
int& g_fail = rlcd_sim::shot_harness::FailCount();
using rlcd_sim::shot_harness::Pump;


bool Shot(SimApp& app, const char* name, int settle_frames = 45) {
    return rlcd_sim::shot_harness::Shot(app, name, settle_frames);
}

rlcd_ui::WeatherNow MakeNow() {
    rlcd_ui::WeatherNow n;
    n.city = "苏州"; n.text = "多云"; n.temp_c = 12.34f; n.feels_like_c = 4.21f;
    n.humidity_percent = 100; n.uv_index = 5; n.wind_dir = "东北风";
    n.wind_speed_kmh = 33.012f; n.sunrise = "06:32"; n.sunset = "16:51";
    n.update_time = "09:30"; n.valid = true; n.icon_code = 101;
    n.fetched_unix = 1796434200;
    n.pressure_hpa = 1018; n.visibility_km = 25; n.cloud_percent = 40;
    n.attribution = "https://developer.qweather.com/attribution.html";
    return n;
}

std::vector<rlcd_ui::WeatherForecastDay> MakeForecast() {
    std::vector<rlcd_ui::WeatherForecastDay> f(2);
    f[0].year = 2026; f[0].month = 12; f[0].day = 5;
    f[0].text_day = "多云"; f[0].temp_max_c = 14.18f; f[0].temp_min_c = 8.02f;
    f[0].icon_code = 101;
    f[1].year = 2026; f[1].month = 12; f[1].day = 6;
    f[1].text_day = "雷阵雨"; f[1].temp_max_c = 13.4f; f[1].temp_min_c = -9.44f;
    f[1].icon_code = 302;
    return f;
}

std::vector<rlcd_ui::WeatherHour> MakeHourly() {
    std::vector<rlcd_ui::WeatherHour> h(6);
    const float ht[6] = {12.16f, 13.0f, 14.4f, -9.31f, 40.0f, 15.2f};
    const int hp[6] = {0, 10, 20, 80, 0, 100};
    const int hi[6] = {101, 101, 100, 402, -1, -1};
    for (int i = 0; i < 6; ++i) {
        h[static_cast<size_t>(i)].hour = 10 + i;
        h[static_cast<size_t>(i)].temp_c = ht[i];
        h[static_cast<size_t>(i)].pop = hp[i];
        h[static_cast<size_t>(i)].icon_code = hi[i];
    }
    return h;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc > 1) g_out = argv[1];
#ifdef _WIN32
    _putenv_s("TZ", "CST-8");
    _tzset();
#else
    setenv("TZ", "CST-8", 1);
    tzset();
#endif

    SimApp app;
    app.Init(0);
    app.mocks().clock.SetUnixSeconds(1796434800);  // 2026-12-05 09:40 CST 冻结
    app.mocks().clock.SetTimeSynced(true);
    app.mocks().battery.Set(88, false);
    app.mocks().system.SetWifiLevel(rlcd_ui::WifiLevel::kGood);
    app.mocks().weather.SetConfigured(true);

    // ---- 场景① weather：空缓存构建（首拉未完成）→ 数据晚到活刷新 ----
    app.mocks().weather.SetNow(rlcd_ui::WeatherNow());
    app.mocks().weather.SetForecast({});
    app.mocks().weather.SetHourly({});
    app.router().NavigateTo("weather");
    Shot(app, "t57_wx_before.png");                 // 空态（kNoData 获取中）
    app.mocks().weather.SetNow(MakeNow());
    app.mocks().weather.SetForecast(MakeForecast());
    app.mocks().weather.SetHourly(MakeHourly());
    Shot(app, "t57_wx_after.png");                  // 注入后 ≤1.5s 活刷新上屏

    // ---- 场景② weather：hourly 单端点缺失 → 回填（成功区零扰动）----
    app.mocks().weather.SetHourly({});
    Shot(app, "t57_wx_nohourly.png");               // 折线图区隐藏
    app.mocks().weather.SetHourly(MakeHourly());
    Shot(app, "t57_wx_hourly_back.png");            // 回填：仅折线图区变化

    // ---- 场景① home：空缓存 → 数据晚到 250ms 轮询回填九格阵 ----
    app.mocks().weather.SetNow(rlcd_ui::WeatherNow());
    app.mocks().weather.SetForecast({});
    app.mocks().weather.SetHourly({});
    app.router().NavigateTo("home");
    Pump(app, 12);
    Shot(app, "t57_home_before.png", 12);           // 空态（天气部件全隐）
    app.mocks().weather.SetNow(MakeNow());
    app.mocks().weather.SetForecast(MakeForecast());
    app.mocks().weather.SetHourly(MakeHourly());
    Shot(app, "t57_home_after.png", 12);            // ≤400ms 回填九格阵/日出落/归属

    std::printf("\nt57 验收图导出完成：OK=%d FAIL=%d → %s\n", g_ok, g_fail, g_out.c_str());
    return g_fail == 0 ? 0 : 1;
}
