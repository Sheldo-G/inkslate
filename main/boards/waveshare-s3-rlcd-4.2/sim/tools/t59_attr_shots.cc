// 工单 59 R4 归属行验收截图工具：chrome hint 带右端 "By QWeather" 实装渲染
// 对照（用户二次批注裁决位）。与渲染测试同源（SimApp + Mock 注入），不断言，
// 只导出 400×300 PNG 供 evidence/t59/round4 验收页。
//
// 场景清单：
//   1 weather_data  天气页数据态：hint("Hold B menu  Hold K refresh" 27 字符居中
//                   右端 x281) + 归属右端 ink x328..393 共存，隔离带 ≥46px
//   2 home_data     主页数据态（idle hint 22 字符右端 x266，隔离带 ≥61px）
//   3 home_chat     主页对话态（kSemChat 34 字符右端 x302 = 全场景最紧共存，
//                   隔离带 26px 仍零重叠）
//   4 weather_guide 天气页引导态：归属隐藏（级联门控）
//   5 recorder_mockup 范围裁决反证：recorder 列表页 47 字符 hint 右端 x341 +
//                   mockup 归属叠加（lv_layer_top）→ 13px 重叠可见 = "若改全局
//                   渲染"的碰撞实证（范围裁决=仅 home/weather 数据态的几何依据）
//
// 用法：
//   cmake --build sim/build/native --target rlcd_t59_shots
//   sim\build\native\rlcd_t59_shots.exe <输出目录>
#include <cstdio>
#include <cstdlib>
#include <string>

#include "sim/core/png_writer.h"
#include "sim/core/sim_app.h"

LV_FONT_DECLARE(font_hint_5x7);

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

bool Shot(SimApp& app, const char* name, int settle_frames = 45) {
    Pump(app, settle_frames);
    char path[1024];
    std::snprintf(path, sizeof(path), "%s/%s", g_out.c_str(), name);
    bool ok = rlcd_sim::WritePngFile(path, app.framebuffer(), SimApp::kWidth, SimApp::kHeight);
    std::printf("%s  %s\n", ok ? "OK  " : "FAIL", path);
    if (ok) ++g_ok; else ++g_fail;
    return ok;
}

void Reenter(SimApp& app, const char* page) {
    app.router().NavigateTo("menu");
    Pump(app, 4);
    app.router().NavigateTo(page);
    Pump(app, 45);
}

// mockup 叠加（仅场景 5 反证用；实装归属行由 PageChrome 渲染，非叠加）
lv_obj_t* g_overlay = nullptr;
void OverlayMock(SimApp& app, const char* text) {
    (void)app;
    if (g_overlay != nullptr) {
        lv_obj_delete(g_overlay);
        g_overlay = nullptr;
    }
    if (text == nullptr) {
        return;
    }
    g_overlay = lv_label_create(lv_layer_top());
    lv_obj_set_style_text_font(g_overlay, &font_hint_5x7, 0);
    lv_obj_set_style_text_color(g_overlay, lv_color_white(), 0);
    lv_obj_set_pos(g_overlay, 328, 290);
    lv_label_set_text(g_overlay, text);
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
    app.mocks().clock.SetUnixSeconds(1796428800);  // 2026-12-05 北京 08:00（确定性）
    app.mocks().clock.SetTimeSynced(true);
    app.mocks().battery.Set(88, false);
    app.mocks().system.SetWifiLevel(rlcd_ui::WifiLevel::kGood);
    {
        rlcd_ui::WeatherNow now = app.mocks().weather.GetNow();  // 默认 mock：
        now.fetched_unix = 1796427000;                           // attribution="QWeather"
        now.update_time = "07:30";
        app.mocks().weather.SetNow(now);
    }

    // ---- 1. 天气页数据态：hint + 归属共存 ----
    Reenter(app, "weather");
    Shot(app, "t59r4_weather_data.png");

    // ---- 2. 主页数据态（idle hint 22 字符）----
    Reenter(app, "home");
    Shot(app, "t59r4_home_data.png");

    // ---- 3. 主页对话态（kSemChat 34 字符右端 x302 = 最紧共存）----
    app.mocks().chat.SetState(rlcd_ui::ChatState::kListening);
    Pump(app, 30);
    Shot(app, "t59r4_home_chat.png");
    app.mocks().chat.SetState(rlcd_ui::ChatState::kIdle);
    Pump(app, 30);

    // ---- 4. 天气页引导态：归属隐藏（还原由场景 5 的 MockWeather 复位承接）----
    {
        rlcd_ui::WeatherNow none;
        app.mocks().weather.SetNow(none);
        app.mocks().weather.SetConfigured(false);
        Reenter(app, "weather");
        Shot(app, "t59r4_weather_guide.png");
        app.mocks().weather.SetConfigured(true);
    }

    // ---- 5. recorder 列表页 mockup 反证（范围裁决几何依据：47 字符 hint 右端
    //         x341 与归属 ink x328 起 13px 重叠——"若改全局"碰撞实证）----
    {
        // 恢复默认天气（recorder 页不显示归属，此处只为还原 mock 常态）
        app.mocks().weather = rlcd_sim::MockWeather();
        Reenter(app, "recorder");
        OverlayMock(app, "By QWeather");
        Pump(app, 20);
        Shot(app, "t59r4_recorder_overlap.png");
        OverlayMock(app, nullptr);
    }

    std::printf("\nt59 R4 验收图导出完成：OK=%d FAIL=%d → %s\n", g_ok, g_fail, g_out.c_str());
    return g_fail == 0 ? 0 : 1;
}
