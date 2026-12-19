// 工单 46 PageChrome 验收截图工具：逐页全图（10 个接入页）+ 反色状态栏全态矩阵
//（无 WiFi / 弱信号 / 低电 / 充电中 / 温湿度极值）。与渲染测试同源（SimApp + Mock 注入），
// 不断言，只导出 400×300 PNG 供 evidence/t46 验收页裁切特写。
//
// 用法：
//   cmake --build sim/build/native --target rlcd_t46_shots
//   sim\build\native\rlcd_t46_shots.exe <输出目录>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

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

void ShortPress(SimApp& app, rlcd_ui::Key key) {
    g_t += 10; app.PressDown(key, g_t);
    g_t += 60; app.PressUp(key, g_t);
    Pump(app, 15);
}

void LongPress(SimApp& app, rlcd_ui::Key key) {
    app.PressDown(key, g_t);
    Pump(app, 25);
    app.PressUp(key, g_t);
    Pump(app, 3);
}

void DoublePress(SimApp& app, rlcd_ui::Key key) {
    g_t += 10; app.PressDown(key, g_t);
    g_t += 60; app.PressUp(key, g_t);
    Pump(app, 4);
    g_t += 100;
    app.PressDown(key, g_t);
    Pump(app, 2);
    app.PressUp(key, g_t);
    Pump(app, 6);
}

bool Shot(SimApp& app, const char* name, int settle_frames = 8) {
    Pump(app, settle_frames);
    char path[1024];
    std::snprintf(path, sizeof(path), "%s/%s", g_out.c_str(), name);
    bool ok = rlcd_sim::WritePngFile(path, app.framebuffer(), SimApp::kWidth, SimApp::kHeight);
    std::printf("%s %s\n", ok ? "OK  " : "FAIL", path);
    if (ok) ++g_ok; else ++g_fail;
    return ok;
}

// 重进页面（驱逐重建 → OnEnter 全量刷新，确保注入态即时呈现）
void Reenter(SimApp& app, const char* page) {
    app.router().NavigateTo("menu");
    Pump(app, 4);
    app.router().NavigateTo(page);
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

    // 标准状态：时间同步、WiFi 满格、电量 88%、温湿度 24.5/60
    app.mocks().clock.SetUnixSeconds(1782907200);  // 2026-07-01T12:00:00Z → 北京 20:00
    app.mocks().clock.SetTimeSynced(true);
    app.mocks().battery.Set(88, false);
    app.mocks().env.Set(24.5f, 60.0f);
    app.mocks().system.SetWifiLevel(rlcd_ui::WifiLevel::kGood);
    Pump(app, 40);  // >1s：电量 10s 缓存采样 + 状态栏首刷

    // ---- A. 10 个接入页全图（反色状态栏 + 5×7 提示行）----
    app.router().NavigateTo("weather");     Shot(app, "t46_page_weather.png");
    app.router().NavigateTo("worldclock");  Shot(app, "t46_page_worldclock.png");
    app.router().NavigateTo("music");       Shot(app, "t46_page_music.png");
    app.router().NavigateTo("pomodoro");    Shot(app, "t46_page_pomodoro.png");
    app.router().NavigateTo("recorder");    Shot(app, "t46_page_recorder.png");
    app.router().NavigateTo("pics");        Shot(app, "t46_page_pics.png");
    app.router().NavigateTo("calendar");    Shot(app, "t46_page_calendar.png");
    app.router().NavigateTo("settings");    Shot(app, "t46_page_settings.png");
    {
        std::string msg;
        app.mocks().webcfg.Open(&msg);
        app.router().NavigateTo("webcfg");
        Shot(app, "t46_page_webcfg.png");
        app.mocks().webcfg.Close();
    }
    // 日视图：经月历 KEY 长按跳转（真实入口），注入今天日程让时间轴可见
    {
        auto mk = [](int y, int mo, int d, int h, int mi, const char* c) {
            rlcd_ui::CalendarEvent e;
            e.year = y; e.month = mo; e.day = d; e.hour = h; e.minute = mi; e.content = c;
            return e;
        };
        app.mocks().clock.SetUnixSeconds(1796430600);  // 2026-12-05 08:30 CST
        app.mocks().calendar.SetEvents({
            mk(2026, 12, 5, 9, 0, "晨会"),
            mk(2026, 12, 5, 14, 0, "评审会"),
            mk(2026, 12, 5, -1, -1, "大雪节气"),
        });
        app.router().NavigateTo("calendar");
        Pump(app, 6);
        LongPress(app, rlcd_ui::Key::kUser);  // 月历 → 日视图（今天）
        Shot(app, "t46_page_dayview.png", 10);
        app.mocks().clock.SetUnixSeconds(1782907200);
        Pump(app, 4);
    }

    // ---- B. 反色状态栏全态矩阵（以天气页为载页；中区=温湿度默认）----
    Reenter(app, "weather");
    Shot(app, "t46_state_default.png");

    app.mocks().system.SetWifiLevel(rlcd_ui::WifiLevel::kOff);
    Reenter(app, "weather");
    Shot(app, "t46_state_nowifi.png");

    app.mocks().system.SetWifiLevel(rlcd_ui::WifiLevel::kLow);
    Reenter(app, "weather");
    Shot(app, "t46_state_weak.png");
    app.mocks().system.SetWifiLevel(rlcd_ui::WifiLevel::kGood);

    app.mocks().battery.Set(10, false);
    Reenter(app, "weather");
    Pump(app, 320);  // >10s：电量缓存重采
    Shot(app, "t46_state_lowbatt.png", 4);

    app.mocks().battery.Set(50, true);
    Reenter(app, "weather");
    Pump(app, 320);
    Shot(app, "t46_state_charging.png", 4);

    app.mocks().battery.Set(88, false);
    app.mocks().env.Set(45.0f, 95.0f);
    Reenter(app, "weather");
    Pump(app, 320);
    Shot(app, "t46_state_envmax.png", 4);

    // 温湿度极小值（负温）
    app.mocks().env.Set(-20.0f, 5.0f);
    Reenter(app, "weather");
    Shot(app, "t46_state_envmin.png");

    // 还原默认
    app.mocks().env.Set(24.5f, 60.0f);
    app.mocks().battery.Set(88, false);
    app.mocks().system.SetWifiLevel(rlcd_ui::WifiLevel::kGood);

    std::printf("\nt46 截图导出完成：OK=%d FAIL=%d → %s\n", g_ok, g_fail, g_out.c_str());
    return g_fail == 0 ? 0 : 1;
}
