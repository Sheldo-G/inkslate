// 工单 53 Round 2 验收截图工具：固化终态（候选 A 主页 3×3 九格阵唯一形态）空闲/
// 对话/缺失降级 + 天气页（48 R2 终排零波及对照）。与渲染测试同源（SimApp + Mock
// 注入），不断言，只导出 400×300 PNG 供 evidence/t53/round2 验收页裁切特写。
//
// 用法：
//   cmake --build sim/build/native --target rlcd_t53_shots
//   sim\build\native\rlcd_t53_shots.exe <输出目录>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "sim/core/png_writer.h"
#include "sim/core/sim_app.h"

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

bool Shot(SimApp& app, const char* name, int settle_frames = 8) {
    Pump(app, settle_frames);
    char path[1024];
    std::snprintf(path, sizeof(path), "%s/%s", g_out.c_str(), name);
    bool ok = rlcd_sim::WritePngFile(path, app.framebuffer(), SimApp::kWidth, SimApp::kHeight);
    std::printf("%s  %s\n", ok ? "OK  " : "FAIL", path);
    if (ok) ++g_ok; else ++g_fail;
    return ok;
}

// 主页演示数据（52 同源 + 53 三字段量级 sane 值；with_extra=false = 三字段缺失降级）
void InjectHomeDemo(SimApp& app, bool with_extra) {
    app.mocks().clock.SetUnixSeconds(1797143400);  // 2026-12-13 14:30 CST
    app.mocks().clock.SetTimeSynced(true);
    auto mk = [](int y, int mo, int d, int h, int mi, const char* c) {
        rlcd_ui::CalendarEvent e;
        e.year = y; e.month = mo; e.day = d; e.hour = h; e.minute = mi; e.content = c;
        return e;
    };
    app.mocks().calendar.SetEvents({
        mk(2026, 12, 13, 15, 0, "开会"),
        mk(2026, 12, 14, 9, 0, "牙医"),
    });
    app.mocks().memo.SetItems({
        {"给妈打电话", false},
        {"买牛奶", false},
        {"交周报", true},
    });
    rlcd_ui::WeatherNow w;
    w.city = "苏州"; w.text = "晴"; w.temp_c = 25.0f; w.feels_like_c = 24.4f;
    w.humidity_percent = 55; w.uv_index = 3; w.wind_dir = "东南风";
    w.wind_speed_kmh = 12.6f; w.sunrise = "06:32"; w.sunset = "17:45"; w.valid = true;
    w.icon_code = 100;
    if (with_extra) {
        w.pressure_hpa = 1013;
        w.visibility_km = 16;
        w.cloud_percent = 40;
    }
    app.mocks().weather.SetNow(w);
    rlcd_ui::WeatherForecastDay d;
    d.year = 2026; d.month = 12; d.day = 13;
    d.temp_min_c = 8.0f; d.temp_max_c = 15.0f; d.icon_code = 100; d.text_day = "晴";
    app.mocks().weather.SetForecast({d});
    std::vector<rlcd_ui::WeatherHour> hours(24);
    for (int i = 0; i < 24; ++i) {
        hours[static_cast<size_t>(i)].hour = i;
        hours[static_cast<size_t>(i)].temp_c = 10.0f;
        hours[static_cast<size_t>(i)].icon_code = 100;
    }
    hours[12].pop = 40;
    app.mocks().weather.SetHourly(hours);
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
    app.mocks().battery.Set(85, false);
    app.mocks().system.SetWifiLevel(rlcd_ui::WifiLevel::kGood);

    // 固化终态（启动即终选，无档位分支）：主页九格空闲大钟态
    InjectHomeDemo(app, true);
    app.router().NavigateTo("home");
    Pump(app, 12);
    Shot(app, "t53r2_home_idle.png", 12);

    // 对话小态（九格/现象/日出落全让位）
    auto& feed = app.mocks().chat;
    feed.SetState(rlcd_ui::ChatState::kListening);
    feed.SetEmotion("happy");
    feed.PushMessage("user", "气压多少？");
    feed.PushMessage("assistant", "当前 1013 百帕，能见度 16 公里，云量 40%。");
    Shot(app, "t53r2_home_chat.png", 14);
    feed.SetState(rlcd_ui::ChatState::kIdle);
    feed.Clear();
    Pump(app, 12);

    // 三字段缺失降级（行4 左两格隐、范围格不跳）
    InjectHomeDemo(app, false);
    Pump(app, 12);
    Shot(app, "t53r2_home_missing.png", 12);
    InjectHomeDemo(app, true);
    Pump(app, 12);

    // 天气页（48 R2 终排零波及对照：头部 h72 / 折线图 h86）
    app.router().NavigateTo("weather");
    Shot(app, "t53r2_weather.png", 45);

    std::printf("\nt53r2 截图导出完成：OK=%d FAIL=%d → %s\n", g_ok, g_fail, g_out.c_str());
    return g_fail == 0 ? 0 : 1;
}
