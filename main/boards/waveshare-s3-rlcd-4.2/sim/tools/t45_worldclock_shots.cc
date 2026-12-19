// 工单 45 世界时钟 v2 验收截图工具：昼夜晨昏线地图全景（夏至/冬至/春分/午夜/
// 当前）+ 标点昼夜可读性 + 高纬长昼/短昼 + 跨日期变更线 + 未同步降级。
// 与渲染测试同源（SimApp + Mock 注入），不断言，只导出 400×300 PNG 供
// evidence/t45 验收页裁切特写。
//
// 用法：
//   cmake --build sim/build/native --target rlcd_t45_shots
//   sim\build\native\rlcd_t45_shots.exe <输出目录>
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

bool Shot(SimApp& app, const char* name, int settle_frames = 8) {
    Pump(app, settle_frames);
    char path[1024];
    std::snprintf(path, sizeof(path), "%s/%s", g_out.c_str(), name);
    bool ok = rlcd_sim::WritePngFile(path, app.framebuffer(), SimApp::kWidth, SimApp::kHeight);
    std::printf("%s %s\n", ok ? "OK  " : "FAIL", path);
    if (ok) ++g_ok; else ++g_fail;
    return ok;
}

// 三城市注入（控制面同路径：写 SettingsStore + PostTask ReloadCities）
void SetCities(SimApp& app, const char* c1, const char* c2, const char* c3) {
    app.mocks().settings.SetString("ui", "clock.city1", c1);
    app.mocks().settings.SetString("ui", "clock.city2", c2);
    app.mocks().settings.SetString("ui", "clock.city3", c3);
    app.router().PostTask([&app] { app.worldclock().ReloadCities(); });
    Pump(app, 8);
}

// 时刻注入（<0 = 跟随宿主墙钟）
void SetMoment(SimApp& app, int64_t unix_seconds, bool synced = true) {
    app.mocks().clock.SetTimeSynced(synced);
    app.mocks().clock.SetUnixSeconds(unix_seconds);
    Pump(app, 40);  // 跨过 1Hz OnRedraw：文本 + 昼夜合成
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

    // 标准状态：WiFi 满格、电量 88%、温湿度 24.5/60
    app.mocks().battery.Set(88, false);
    app.mocks().env.Set(24.5f, 60.0f);
    app.mocks().system.SetWifiLevel(rlcd_ui::WifiLevel::kGood);

    app.router().NavigateTo("worldclock");
    Pump(app, 40);

    // ---- A. 昼夜地图全景（默认三城 北京/新德里/柏林）----
    // 夏至 2026-06-21T12:00Z：δ=+23.44，北极圈内极昼（地图顶端全亮）
    SetMoment(app, 1782043200);
    Shot(app, "t45_wc_summer_solstice.png");
    // 冬至 2026-12-21T12:00Z：δ=−23.44，南极侧（画布底缘）极昼、北极长夜
    SetMoment(app, 1797854400);
    Shot(app, "t45_wc_winter_solstice.png");
    // 春分 2026-03-20T12:00Z：δ≈0，晨昏线≈南北直线（两极为昼夜分界）
    SetMoment(app, 1774008000);
    Shot(app, "t45_wc_equinox.png");
    // UTC 午夜 2026-07-01T00:00Z：直射点≈180°，晨昏线穿欧洲/非洲
    SetMoment(app, 1782864000);
    Shot(app, "t45_wc_midnight.png");
    // 当前（跟随宿主墙钟）
    SetMoment(app, -1);
    Shot(app, "t45_wc_now.png");

    // ---- B. 标点昼夜两区可读性（伦敦=昼/悉尼=夜陆/檀香山=夜洋，冬至 12:00Z）----
    SetCities(app, "伦敦", "悉尼", "檀香山");
    SetMoment(app, 1797854400);
    Shot(app, "t45_wc_markers_mixed.png");

    // ---- C. 高纬长昼/短昼（城市表无极地城市；极昼/极夜降级由宿主断言覆盖）----
    SetCities(app, "圣彼得堡", "安克雷奇", "赫尔辛基");
    SetMoment(app, 1782043200);   // 夏至：昼长 ~19h
    Shot(app, "t45_wc_highlat_summer.png");
    SetMoment(app, 1797854400);   // 冬至：昼长 ~5-6h
    Shot(app, "t45_wc_highlat_winter.png");

    // ---- D. 跨日期变更线（悉尼 07-02 vs 洛杉矶/檀香山 07-01，2026-07-01T23:00Z）----
    SetCities(app, "悉尼", "洛杉矶", "檀香山");
    SetMoment(app, 1782946800);
    Shot(app, "t45_wc_dateline.png");

    // ---- E. 未同步降级（纯底图 + "--"，交付物 7 + 工单 45 语义）----
    SetCities(app, "北京", "新德里", "柏林");
    SetMoment(app, 1782907200, /*synced=*/false);
    Shot(app, "t45_wc_unsynced.png");

    std::printf("\nt45 截图导出完成：OK=%d FAIL=%d → %s\n", g_ok, g_fail, g_out.c_str());
    return g_fail == 0 ? 0 : 1;
}
