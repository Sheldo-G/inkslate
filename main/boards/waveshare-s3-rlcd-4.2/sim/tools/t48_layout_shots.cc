// 工单 48 Round 2 验收截图工具：终选形态（主页 a 区两行分置 + Unifont 日出落
// 文字行 / 天气页信息头部 + 重设计日出落反色图标）两态全景 + 边界/降级 + 天气
// 页六态预设回归。与渲染测试同源（SimApp + Mock 注入），不断言，只导出 400×300
// PNG 供 evidence/t48/round2 验收页裁切特写。
//
// 用法：
//   cmake --build sim/build/native --target rlcd_t48_shots
//   sim\build\native\rlcd_t48_shots.exe <输出目录>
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

// 主页演示数据（与 round1 同源自 t43_home_shots / WASM 面板 homePreset）：
// 2026-12-13 14:30 周日 + 日程 3 条（15:00 开会 = imminent）+ 备忘 4 未完成
// 1 已完成 + 晴 25° 日出 06:32 日落 17:45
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
        mk(2026, 12, 20, -1, -1, "年终评审"),
    });
    app.mocks().memo.SetItems({
        {"给妈打电话", false},
        {"买牛奶", false},
        {"取快递", false},
        {"缴费", false},
        {"交周报", true},
    });
    rlcd_ui::WeatherNow w;
    w.city = "苏州"; w.text = "晴"; w.temp_c = 25.0f; w.feels_like_c = 24.0f;
    w.humidity_percent = 55; w.uv_index = 3; w.wind_dir = "东南风";
    w.wind_speed_kmh = 12; w.sunrise = "06:32"; w.sunset = "17:45"; w.valid = true;
    app.mocks().weather.SetNow(w);
}

// 24h 数据注入（t44_weather_shots 同款：base 起逐小时温度/降水）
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
    app.mocks().battery.Set(85, false);
    app.mocks().system.SetWifiLevel(rlcd_ui::WifiLevel::kGood);

    // ==================== A. 主页终选形态（两行分置 + Unifont 日出落文字行） ====================
    InjectHomeDemo(app);
    app.router().NavigateTo("home");
    Pump(app, 12);
    auto& feed = app.mocks().chat;

    Shot(app, "t48r3_home_idle.png", 12);          // 空闲大钟态全景（与 round1 l1 同机位）
    // 用户点名批注图同款机位：长天气文案边界（雷阵雨 -9°）
    {
        rlcd_ui::WeatherNow w = app.mocks().weather.GetNow();
        w.text = "雷阵雨"; w.temp_c = -9.0f;
        app.mocks().weather.SetNow(w);
        Shot(app, "t48r3_home_longtext.png", 12);
        InjectHomeDemo(app);                       // 还原
        Pump(app, 12);
    }
    // 对话小态（两态联动）
    feed.SetState(rlcd_ui::ChatState::kListening);
    feed.SetEmotion("happy");
    feed.PushMessage("user", "今天有什么安排？");
    feed.PushMessage("assistant", "15:00 开会，一小时内开始，记得带材料。");
    Shot(app, "t48r3_home_chat.png", 14);
    feed.SetState(rlcd_ui::ChatState::kIdle);
    feed.Clear();
    Pump(app, 12);
    // 无天气降级
    {
        rlcd_ui::WeatherNow none;
        app.mocks().weather.SetNow(none);
        Shot(app, "t48r3_home_noweather.png", 12);
        InjectHomeDemo(app);
        Pump(app, 12);
    }

    // ==================== B. 天气页终选形态（信息头部 + 重设计日出落图标） ====================
    // 标准注入（t44 基线同源）：北京 2026-12-05 08:00、上海市 12° 多云 湿度100
    // UV缺 东北风33 日出06:32 日落16:51、fetched 07:30 + 默认 24h 曲线
    app.mocks().clock.SetUnixSeconds(1796428800);  // 2026-12-05T00:00Z = 北京 08:00
    app.mocks().clock.SetTimeSynced(true);
    app.mocks().battery.Set(88, false);
    app.mocks().env.Set(24.5f, 60.0f);
    {
        rlcd_ui::WeatherNow now;
        now.city = "上海市"; now.text = "多云"; now.temp_c = 12.0f;
        now.feels_like_c = 4.0f; now.humidity_percent = 100; now.uv_index = -1;
        now.wind_dir = "东北风"; now.wind_speed_kmh = 33.0f;
        now.sunrise = "06:32"; now.sunset = "16:51"; now.valid = true;
        now.icon_code = 101;
        now.fetched_unix = 1796427000;  // 北京 07:30 → 当天新鲜戳
        now.update_time = "07:30";
        app.mocks().weather.SetNow(now);
    }
    const float t24[24] = {4,3,3,2,2,3,5,8,10,12,13,14,15,15,14,12,11,10,9,8,7,6,5,5};
    const int pops[24] = {0,0,0,0,0,0,0,10,20,30,50,70,90,80,60,40,20,10,0,0,0,0,0,0};
    SetHourly(app, t24, pops, 24, 0);
    app.router().NavigateTo("weather");
    Pump(app, 45);
    auto& wx = app.weather();

    Shot(app, "t48r3_wx_full.png", 45);             // 全页（与 round1 s1 同机位）
    // 最长更新戳（缓存+跨日）
    {
        rlcd_ui::WeatherNow stale = app.mocks().weather.GetNow();
        stale.fetched_unix = 1796428800 - 10 * 3600;  // 北京 12-04 22:00 → 缓存跨日
        app.mocks().weather.SetNow(stale);
        Shot(app, "t48r3_wx_stale.png", 45);
        rlcd_ui::WeatherNow back = stale;
        back.fetched_unix = 1796427000;
        app.mocks().weather.SetNow(back);
        Pump(app, 45);
    }
    // 当前时刻标记移动回归（08:00 → 08:30 局部刷新右移半槽）
    Shot(app, "t48r3_wx_marker_0800.png", 8);
    app.mocks().clock.SetUnixSeconds(1796428800 + 1800);
    Shot(app, "t48r3_wx_marker_0830.png", 40);
    app.mocks().clock.SetUnixSeconds(1796428800);
    Pump(app, 40);

    // 24h 折线图六态预设回归（面板同款）
    {
        const int zero[24] = {0};
        SetHourly(app, t24, zero, 24, 0);           // 全零降水
        wx.OnRedraw();
        Shot(app, "t48r3_wx_chart_zeropop.png", 40);
        float flat[24];
        for (int i = 0; i < 24; ++i) flat[i] = 12.0f;
        SetHourly(app, flat, nullptr, 24, 0);       // 恒温
        Shot(app, "t48r3_wx_chart_flat.png", 40);
        const float cold[24] = {-9,-9,-8,-8,-7,-6,-5,-4,-3,-2,-2,-3,
                                -4,-5,-6,-7,-8,-8,-9,-9,-8,-7,-6,-5};
        const int cpops[24] = {0,0,0,0,0,0,20,40,60,80,60,40,
                               20,0,0,0,0,0,30,50,30,0,0,0};
        SetHourly(app, cold, cpops, 24, 0);         // 全零下
        Shot(app, "t48r3_wx_chart_cold.png", 40);
        const float ext[24] = {-9,-5,0,8,18,28,35,40,38,30,20,10,
                               0,-5,-9,-5,0,8,18,28,35,30,20,10};
        SetHourly(app, ext, nullptr, 24, 0);        // 极值跨度
        Shot(app, "t48r3_wx_chart_extreme.png", 40);
        app.mocks().weather.SetHourly({});          // 缺 24h 数据/接口失败
        Shot(app, "t48r3_wx_chart_none.png", 40);
        SetHourly(app, t24, pops, 24, 0);           // 还原默认
        Pump(app, 40);
    }

    // 缺字段降级 + 引导态
    {
        rlcd_ui::WeatherNow bare;
        bare.city = "苏州";
        bare.text = "晴";
        bare.temp_c = 40.0f;
        bare.feels_like_c = 43.0f;
        bare.valid = true;
        bare.icon_code = 100;
        bare.update_time = "07:55";
        bare.fetched_unix = 1796427000;
        app.mocks().weather.SetNow(bare);
        Shot(app, "t48r3_wx_missing.png", 45);
        rlcd_ui::WeatherNow none;
        app.mocks().weather.SetNow(none);
        app.mocks().weather.SetConfigured(false);
        Shot(app, "t48r3_wx_guide.png", 45);
        app.mocks().weather.SetConfigured(true);
    }

    std::printf("\nt48r3 截图导出完成：OK=%d FAIL=%d → %s\n", g_ok, g_fail, g_out.c_str());
    return g_fail == 0 ? 0 : 1;
}
