// 工单 44 天气页 v2 验收截图工具：五段全景 + 24h 折线图六态 + 更新戳/标记移动 +
// 引导页。与渲染测试同源（SimApp + Mock 注入），不断言，只导出 400×300 PNG 供
// evidence/t44/round1 验收页裁切特写。
//
// 用法：
//   cmake --build sim/build/native --target rlcd_t44_shots
//   sim\build\native\rlcd_t44_shots.exe <输出目录>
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

// 重进天气页（驱逐重建 → OnEnter 全量刷新，确保注入态即时呈现）。
// 注意：PageChrome 中区文本经 1Hz OnRedraw 才写 label——pump ≥40 帧（>1s）
// 等状态栏跟上，否则截图抓到上一实例的中区残留。
void Reenter(SimApp& app) {
    app.router().NavigateTo("menu");
    Pump(app, 4);
    app.router().NavigateTo("weather");
    Pump(app, 45);
}

// 24h 数据注入（base 起的逐小时温度/降水；pops 可空 = 全零）
void SetHourly(SimApp& app, const float* temps, const int* pops, int n, int base_hour) {
    std::vector<rlcd_ui::WeatherHour> v;
    for (int i = 0; i < n; ++i) {
        rlcd_ui::WeatherHour h;
        h.hour = (base_hour + i) % 24;
        h.temp_c = temps[i];
        h.pop = pops ? pops[i] : 0;
        h.icon_code = 101;
        h.text = "多云";
        v.push_back(h);
    }
    app.mocks().weather.SetHourly(v);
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

    // 标准态：北京 2026-12-05 08:00、WiFi 满格、电量 88%；实况默认 Mock（上海市
    // 12° 多云，湿度 100 / UV 缺 / 东北风 33），fetched=07:30 → "更新于 07:30"
    app.mocks().clock.SetUnixSeconds(1796428800);  // 2026-12-05T00:00Z = 北京 08:00
    app.mocks().clock.SetTimeSynced(true);
    app.mocks().battery.Set(88, false);
    app.mocks().env.Set(24.5f, 60.0f);
    app.mocks().system.SetWifiLevel(rlcd_ui::WifiLevel::kGood);
    {
        rlcd_ui::WeatherNow now = app.mocks().weather.GetNow();
        now.fetched_unix = 1796427000;  // 北京 07:30 → 当天新鲜戳
        now.update_time = "07:30";
        app.mocks().weather.SetNow(now);
    }
    Pump(app, 40);

    // ---- A. 五段全景（默认 Mock 24h：0 时起日变化曲线 + 午后降水带）----
    app.router().NavigateTo("weather");
    Pump(app, 40);
    Shot(app, "t44_full_default.png");

    // ---- B. 更新戳六态代表（工单 40 语义保留；缓存态）----
    {
        rlcd_ui::WeatherNow now = app.mocks().weather.GetNow();
        now.fetched_unix = 1796428800 - 2 * 3600;  // 北京 06:00，>35min → 缓存
        app.mocks().weather.SetNow(now);
        Pump(app, 40);
        Shot(app, "t44_stamp_stale.png");
        now.fetched_unix = 1796427000;             // 还原
        app.mocks().weather.SetNow(now);
        Pump(app, 40);
    }

    // ---- C. 折线图六态 ----
    // 全零降水（只有折线 + 基线）
    {
        const float t24[24] = {4,3,3,2,2,3,5,8,10,12,13,14,15,15,14,12,11,10,9,8,7,6,5,5};
        SetHourly(app, t24, nullptr, 24, 0);
        Reenter(app);
        Shot(app, "t44_chart_zeropop.png");
    }
    // 恒温 12°（零跨度 → 中线，只标一个 12°）
    {
        float flat[24];
        for (int i = 0; i < 24; ++i) flat[i] = 12.0f;
        SetHourly(app, flat, nullptr, 24, 0);
        Reenter(app);
        Shot(app, "t44_chart_flat.png");
    }
    // 全零下 -9..-2（负区间刻度 + 降雪概率带）
    {
        const float cold[24] = {-9,-9,-8,-8,-7,-6,-5,-4,-3,-2,-2,-3,
                                -4,-5,-6,-7,-8,-8,-9,-9,-8,-7,-6,-5};
        const int pops[24] = {0,0,0,0,0,0,20,40,60,80,60,40,
                              20,0,0,0,0,0,30,50,30,0,0,0};
        SetHourly(app, cold, pops, 24, 0);
        Reenter(app);
        Shot(app, "t44_chart_cold.png");
    }
    // 极值跨度 -9..40（step10 大刻度）
    {
        const float ext[24] = {-9,-5,0,8,18,28,35,40,38,30,20,10,
                               0,-5,-9,-5,0,8,18,28,35,30,20,10};
        SetHourly(app, ext, nullptr, 24, 0);
        Reenter(app);
        Shot(app, "t44_chart_extreme.png");
    }
    // 缺 24h 数据 / 接口失败（402/403 降级同效果）：折线图区隐藏，四段照常
    {
        app.mocks().weather.SetHourly({});
        Reenter(app);
        Shot(app, "t44_chart_none.png");
    }
    // 还原默认 24h（Mock 同源曲线 + 降水带）
    {
        const float t24[24] = {4,3,3,2,2,3,5,8,10,12,13,14,15,15,14,12,11,10,9,8,7,6,5,5};
        const int pops[24] = {0,0,0,0,0,0,0,10,20,30,50,70,90,80,60,40,20,10,0,0,0,0,0,0};
        SetHourly(app, t24, pops, 24, 0);
        Reenter(app);
    }

    // ---- D. 当前时刻标记移动（08:00 → 08:30，局部刷新右移半槽）----
    Shot(app, "t44_marker_0800.png");
    app.mocks().clock.SetUnixSeconds(1796428800 + 1800);  // 北京 08:30
    Pump(app, 40);
    Shot(app, "t44_marker_0830.png");
    app.mocks().clock.SetUnixSeconds(1796428800);
    Pump(app, 40);

    // ---- E. 引导页（未配置）+ 长城市名截断（中区）----
    {
        rlcd_ui::WeatherNow none;  // valid=false
        app.mocks().weather.SetNow(none);
        app.mocks().weather.SetConfigured(false);
        Reenter(app);
        Shot(app, "t44_guide.png");
        app.mocks().weather.SetConfigured(true);
        rlcd_ui::WeatherNow now = app.mocks().weather.GetNow();
        now.city = "新疆维吾尔自治区乌鲁木齐市水磨沟区";  // 长名截断（中区 CLIP）
        now.text = "雪";
        now.temp_c = -9.0f;
        now.feels_like_c = -16.0f;
        now.icon_code = 402;
        now.valid = true;
        now.fetched_unix = 1796427000;
        now.update_time = "07:30";
        app.mocks().weather.SetNow(now);
        Reenter(app);
        Shot(app, "t44_longcity.png");
    }

    std::printf("\nt44 截图导出完成：OK=%d FAIL=%d → %s\n", g_ok, g_fail, g_out.c_str());
    return g_fail == 0 ? 0 : 1;
}
