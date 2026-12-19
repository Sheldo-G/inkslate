// 工单 52 Round 2 验收截图工具：终选形态（候选①时钟左置+右指标格阵固化）空闲/
// 对话两态 + 长现象边界 + 数据缺失/无天气降级。与渲染测试同源（SimApp + Mock
// 注入），不断言，只导出 400×300 PNG 供 evidence/t52/round2 验收页裁切特写与
// 用户选中图（round1 fig② = t52_s1_idle）同机位逐像素比对。
//
// 用法：
//   cmake --build sim/build/native --target rlcd_t52_shots
//   sim\build\native\rlcd_t52_shots.exe <输出目录>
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

// 主页演示数据——与 round1（e29dd78）t52 截图工具 InjectHomeDemo **逐字段同源**
// （2 日程 / 3 备忘 / 体感 24.4 / 东南风 12.6 / forecast 8..15 / hourly pop40），
// 且 idle 截获前 emotion=happy（R1 为 i=0 chat 残留）——保证 t52r2_home_idle 与
// 用户选中图 round1/t52_s1_idle 同机位逐像素可比（43 R4 PIXEL_IDENTICAL 先例）
void InjectHomeDemo(SimApp& app) {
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

    InjectHomeDemo(app);
    app.router().NavigateTo("home");
    Pump(app, 12);
    auto& feed = app.mocks().chat;
    feed.SetEmotion("happy");  // 用户选中图②截获时刻情绪 = happy（R1 验收机位同源）

    // 与 round1 s1_idle（e29dd78 工具 98-116 行）**同截获协议**：home 首建 → menu
    // 驱逐 → home 重建 → settle 10 帧截获。重建的全屏重绘是变换 chip 光栅与状态行
    // 10s 缓存读到注入值的前提（52 R2 实测：缺重建轮次时 chip 边缘留 Bayer 梳齿、
    // 电量停 Init 时刻读到的 Mock 默认 88，与用户选中图差 95px）
    app.router().NavigateTo("menu");
    Pump(app, 4);
    app.router().NavigateTo("home");
    Pump(app, 12);
    Shot(app, "t52r2_home_idle.png", 10);

    // 对话小态
    feed.SetState(rlcd_ui::ChatState::kListening);
    feed.SetEmotion("happy");
    feed.PushMessage("user", "今天有什么安排？");
    feed.PushMessage("assistant", "15:00 开会，一小时内开始，记得带材料。");
    Shot(app, "t52r2_home_chat.png", 14);
    feed.SetState(rlcd_ui::ChatState::kIdle);
    feed.Clear();
    Pump(app, 12);

    // 长现象文案边界（雷阵雨 -9°）
    {
        rlcd_ui::WeatherNow w = app.mocks().weather.GetNow();
        w.text = "雷阵雨"; w.temp_c = -9.0f;
        app.mocks().weather.SetNow(w);
        Shot(app, "t52r2_home_longtext.png", 12);
        InjectHomeDemo(app);
        Pump(app, 12);
    }

    // 数据缺失降级（UV/湿度/风/降水/范围缺 + 日出缺）
    {
        rlcd_ui::WeatherNow w;
        w.city = "苏州"; w.text = "阴"; w.temp_c = 9.0f; w.feels_like_c = 7.0f;
        w.humidity_percent = -1; w.uv_index = -1; w.wind_dir = "";
        w.wind_speed_kmh = -1.0f; w.sunrise = ""; w.sunset = "17:45";
        w.valid = true; w.icon_code = 104;
        app.mocks().weather.SetNow(w);
        app.mocks().weather.SetForecast({});
        app.mocks().weather.SetHourly({});
        Shot(app, "t52r2_home_missing.png", 12);
        // 无天气全隐藏
        rlcd_ui::WeatherNow none;
        app.mocks().weather.SetNow(none);
        Shot(app, "t52r2_home_noweather.png", 12);
        InjectHomeDemo(app);
        Pump(app, 12);
    }

    std::printf("\nt52r2 截图导出完成：OK=%d FAIL=%d → %s\n", g_ok, g_fail, g_out.c_str());
    return g_fail == 0 ? 0 : 1;
}
