// 工单 58 QWeather v1 迁移验收截图工具：新旧数据源同场景注入对照。
// 与渲染测试同源（SimApp + Mock 注入），不断言，只导出 400×300 PNG 供
// evidence/t58/round1 验收页对照。
//
// 对照设计（票 58"天气页 sim 前后对照（数据源换 v1 注入样）"）：
//   A 组 = v7 旧样例 × ParseWeather*V7（参照解析器）注入 → v7 时代画面基线
//   B 组 = v1 新样例 × ParseWeatherCurrent/Daily/Hourly 注入 → 迁移后画面
//   同一气象场景（苏州 2026-12-05 09:30 多云 12°）→ A/B 应像素级一致
//   （展示契约不变的最强证明：数据源切换零观感回退）。
//   C 组 = v1 错误形态（problem+json）解析拒绝 → 空 vector 注入 →
//   折线图区/预报带优雅降级隐藏（票 44/53 降级契约 v1 形态复证）。
//
// 用法：
//   cmake --build sim/build/native --target rlcd_t58_shots
//   sim\build\native\rlcd_t58_shots.exe <输出目录>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "sim/core/png_writer.h"
#include "sim/core/sim_app.h"
#include "ui/apps/weather_model.h"
#include "ui/tests/qweather_fixtures.h"

namespace {

using rlcd_sim::SimApp;

uint32_t g_t = 0;
std::string g_out = ".";
int g_ok = 0;
int g_fail = 0;

void Pump(SimApp& app, int frames) {
    for (int i = 0; i < frames; ++i) {
        g_t += 33;
        app.Step(g_t);
    }
}

bool Shot(SimApp& app, const char* name, int settle_frames = 40) {
    Pump(app, settle_frames);
    char path[1024];
    std::snprintf(path, sizeof(path), "%s/%s", g_out.c_str(), name);
    bool ok = rlcd_sim::WritePngFile(path, app.framebuffer(), SimApp::kWidth, SimApp::kHeight);
    std::printf("%s  %s\n", ok ? "OK  " : "FAIL", path);
    if (ok) ++g_ok; else ++g_fail;
    return ok;
}

// 重进页面（驱逐重建 → OnEnter 全量刷新；PageChrome 中区 1Hz 兜底需 >1s）
void Reenter(SimApp& app, const char* page) {
    app.router().NavigateTo("menu");
    Pump(app, 4);
    app.router().NavigateTo(page);
    Pump(app, 45);
}

// 注入后的公共整备：city/fetched_unix（解析层不填，qweather_client 职责）
void Finalize(rlcd_ui::WeatherNow* now, int64_t fetched) {
    now->city = "苏州";
    now->fetched_unix = fetched;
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

    // 标准态：2026-12-05 09:40（数据 09:30 后 10 分钟 → 新鲜戳）、WiFi 满格
    app.mocks().clock.SetUnixSeconds(1796434800);  // 2026-12-05T01:40Z = 北京 09:40
    app.mocks().clock.SetTimeSynced(true);
    app.mocks().battery.Set(88, false);
    app.mocks().env.Set(24.5f, 60.0f);
    app.mocks().system.SetWifiLevel(rlcd_ui::WifiLevel::kGood);
    const int64_t kFetched = 1796434200;           // 北京 09:30 = 数据时刻

    // ---- A 组：v7 旧样例 × 参照解析器注入（v7 时代画面基线） ----
    {
        rlcd_ui::WeatherNow now;
        std::vector<rlcd_ui::WeatherForecastDay> days;
        std::vector<rlcd_ui::WeatherHour> hours;
        const bool p1 = rlcd_ui::ParseWeatherNowV7(kWxNowSample, &now);
        const bool p2 = rlcd_ui::ParseWeather7dV7(kWx7dSample, 5, &days, &now);
        const bool p3 = rlcd_ui::ParseWeather24hV7(kWx24hSample, 24, &hours);
        std::printf("A 组 v7 解析: now=%d 7d=%d(%d天) 24h=%d(%d条)\n", p1, p2,
                    static_cast<int>(days.size()), p3, static_cast<int>(hours.size()));
        if (!p1 || !p2 || !p3) { std::printf("FAIL: v7 参照解析失败\n"); return 1; }
        Finalize(&now, kFetched);
        app.mocks().weather.SetNow(now);
        app.mocks().weather.SetForecast(days);
        app.mocks().weather.SetHourly(hours);
        Reenter(app, "weather");
        Shot(app, "t58_weather_v7.png");
        Reenter(app, "home");
        Shot(app, "t58_home_v7.png");
    }

    // ---- B 组：v1 新样例 × v1 解析器注入（迁移后画面——应与 A 组一致） ----
    {
        rlcd_ui::WeatherNow now;
        std::vector<rlcd_ui::WeatherForecastDay> days;
        std::vector<rlcd_ui::WeatherHour> hours;
        const bool p1 = rlcd_ui::ParseWeatherCurrent(kWxV1CurrentSample, &now);
        const bool p2 = rlcd_ui::ParseWeatherDaily(kWxV1DailySample, 5, &days, &now);
        const bool p3 = rlcd_ui::ParseWeatherHourly(kWxV1HourlySample, 24, &hours);
        std::printf("B 组 v1 解析: current=%d daily=%d(%d天) hourly=%d(%d条)\n", p1, p2,
                    static_cast<int>(days.size()), p3, static_cast<int>(hours.size()));
        if (!p1 || !p2 || !p3) { std::printf("FAIL: v1 解析失败\n"); return 1; }
        Finalize(&now, kFetched);
        app.mocks().weather.SetNow(now);
        app.mocks().weather.SetForecast(days);
        app.mocks().weather.SetHourly(hours);
        Reenter(app, "weather");
        Shot(app, "t58_weather_v1.png");
        Reenter(app, "home");
        Shot(app, "t58_home_v1.png");
    }

    // ---- C 组：v1 错误形态 → 解析拒绝 → 降级隐藏（票 44/53 契约复证） ----
    {
        // C1：hourly 被 403 problem+json 拒绝 → 空 vector → 折线图区隐藏
        std::vector<rlcd_ui::WeatherHour> hours;
        const bool rejected = !rlcd_ui::ParseWeatherHourly(kWxV1ErrNoCreditSample, 24, &hours);
        std::printf("C1 v1 hourly 403 拒绝=%d hours=%d条\n", rejected,
                    static_cast<int>(hours.size()));
        app.mocks().weather.SetHourly(hours);  // 空
        Reenter(app, "weather");
        Shot(app, "t58_weather_v1_nochart.png");

        // C2：daily 也被拒（400 No Such Location）→ 预报带隐藏，头部实况照常
        std::vector<rlcd_ui::WeatherForecastDay> days;
        const bool rejected2 =
            !rlcd_ui::ParseWeatherDaily(kWxV1ErrNoLocationSample, 5, &days, nullptr);
        std::printf("C2 v1 daily 400 拒绝=%d days=%d天\n", rejected2,
                    static_cast<int>(days.size()));
        app.mocks().weather.SetForecast(days);  // 空
        Reenter(app, "weather");
        Shot(app, "t58_weather_v1_degraded.png");
        if (!rejected || !rejected2) {
            std::printf("FAIL: v1 错误形态未被拒绝\n");
            return 1;
        }
    }

    std::printf("\nt58 截图导出完成：OK=%d FAIL=%d → %s\n", g_ok, g_fail, g_out.c_str());
    return g_fail == 0 ? 0 : 1;
}
