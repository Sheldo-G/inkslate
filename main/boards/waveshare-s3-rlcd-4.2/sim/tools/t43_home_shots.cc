// 工单 43 主页仪表盘验收截图工具：全情绪画廊（大小两尺寸）+ 两态全景 +
// b2 图标状态行全态 + 备忘 App + 组合规则演示态。与渲染测试同源（SimApp +
// Mock 注入），不断言，只导出 400×300 PNG 供 evidence/t43/round1 验收页裁切。
//
// 用法：
//   cmake --build sim/build/native --target rlcd_t43_shots
//   sim\build\native\rlcd_t43_shots.exe <输出目录>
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

bool Shot(SimApp& app, const char* name, int settle_frames = 8) {
    Pump(app, settle_frames);
    char path[1024];
    std::snprintf(path, sizeof(path), "%s/%s", g_out.c_str(), name);
    bool ok = rlcd_sim::WritePngFile(path, app.framebuffer(), SimApp::kWidth, SimApp::kHeight);
    std::printf("%s %s\n", ok ? "OK  " : "FAIL", path);
    if (ok) ++g_ok; else ++g_fail;
    return ok;
}

// 主页演示数据（与 WASM 面板 homePreset 同源）：2026-12-13 14:30 周日 +
// 日程 3 条（15:00 开会 = imminent）+ 备忘 4 未完成 1 已完成 + 晴 25° 日出日落
void InjectHomeDemo(SimApp& app, bool imminent) {
    app.mocks().clock.SetUnixSeconds(1797143400);  // 2026-12-13 14:30 CST
    app.mocks().clock.SetTimeSynced(true);
    auto mk = [](int y, int mo, int d, int h, int mi, const char* c) {
        rlcd_ui::CalendarEvent e;
        e.year = y; e.month = mo; e.day = d; e.hour = h; e.minute = mi; e.content = c;
        return e;
    };
    if (imminent) {
        app.mocks().calendar.SetEvents({
            mk(2026, 12, 13, 15, 0, "开会"),
            mk(2026, 12, 14, 9, 0, "牙医"),
            mk(2026, 12, 20, -1, -1, "年终评审"),
        });
    } else {
        app.mocks().calendar.SetEvents({
            mk(2026, 12, 13, 16, 30, "晚会"),
            mk(2026, 12, 14, 9, 0, "牙医"),
            mk(2026, 12, 20, -1, -1, "年终评审"),
        });
    }
    app.mocks().memo.SetItems({
        {"给妈打电话", false},
        {"买牛奶", false},
        {"取快递", false},
        {"缴费", false},
        {"交周报", true},
    });
    rlcd_ui::WeatherNow w;
    w.city = "苏州"; w.text = "晴"; w.temp_c = 25.0f; w.feels_like_c = 24.0f;
    w.humidity_percent = 55; w.uv_index = 3; w.wind_dir = "东南";
    w.wind_speed_kmh = 12; w.sunrise = "06:32"; w.sunset = "17:45"; w.valid = true;
    app.mocks().weather.SetNow(w);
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

    // ---- A. 全情绪画廊（用户验收第一焦点）：对话态 96px / 空闲态 64px ----
    InjectHomeDemo(app, true);
    app.router().NavigateTo("home");
    Pump(app, 10);
    auto& feed = app.mocks().chat;
    feed.SetState(rlcd_ui::ChatState::kSpeaking);
    feed.PushMessage("user", "今天有什么安排？");
    feed.PushMessage("assistant", "15:00 开会，一小时内开始，记得带材料。");
    for (size_t i = 0; i < rlcd_ui::kFaceEmotionCount; ++i) {
        feed.SetEmotion(rlcd_ui::kFaceEmotions[i]);
        char name[128];
        std::snprintf(name, sizeof(name), "t43_face_big_%s.png", rlcd_ui::kFaceEmotions[i]);
        Shot(app, name, 10);
    }
    feed.SetState(rlcd_ui::ChatState::kIdle);
    Pump(app, 10);
    for (size_t i = 0; i < rlcd_ui::kFaceEmotionCount; ++i) {
        feed.SetEmotion(rlcd_ui::kFaceEmotions[i]);
        char name[128];
        std::snprintf(name, sizeof(name), "t43_face_small_%s.png", rlcd_ui::kFaceEmotions[i]);
        Shot(app, name, 10);
    }
    feed.SetEmotion("neutral");

    // ---- B. 两态全景 + 组合规则演示态 ----
    feed.Clear();
    InjectHomeDemo(app, true);
    app.home().InvalidateData();
    Pump(app, 10);
    Shot(app, "t43_home_idle_imminent.png");       // 空闲大钟态 + imminent 反白
    feed.SetState(rlcd_ui::ChatState::kListening);
    feed.SetEmotion("happy");
    feed.PushMessage("user", "今天有什么安排？");
    feed.PushMessage("assistant", "15:00 开会，一小时内开始，记得带材料。");
    Shot(app, "t43_home_chat.png", 12);            // 对话单行小态 + 大头像 + 文字
    feed.SetState(rlcd_ui::ChatState::kIdle);
    feed.Clear();
    InjectHomeDemo(app, false);                    // 默认组合态（无 imminent）
    app.home().InvalidateData();
    Pump(app, 10);
    Shot(app, "t43_home_idle_default.png");

    // ---- C. b2 图标状态行全态（裁切特写由验收页脚本完成） ----
    Shot(app, "t43_b2_base.png");                  // 常驻：WiFi 满格 + 电池 85%
    std::string msg;
    app.mocks().recorder.StartRecording(&msg);
    app.mocks().webcfg.Open(&msg);
    app.mocks().pomodoro.Start(25, false);
    Shot(app, "t43_b2_all.png", 10);               // + REC + Web 配置 + 番茄钟
    app.mocks().recorder.StopRecording();
    app.mocks().webcfg.Close();
    app.mocks().pomodoro.Stop();
    app.mocks().battery.Set(50, true);
    Pump(app, 330);                                // >10s 电量缓存重采
    Shot(app, "t43_b2_charging.png", 4);           // 充电闪电
    app.mocks().battery.Set(85, false);
    app.mocks().system.SetWifiLevel(rlcd_ui::WifiLevel::kOff);
    Pump(app, 330);
    Shot(app, "t43_b2_nowifi.png", 4);             // WiFi 断开
    app.mocks().system.SetWifiLevel(rlcd_ui::WifiLevel::kLow);
    Pump(app, 10);
    Shot(app, "t43_b2_wifiweak.png", 4);           // WiFi 弱信号
    app.mocks().system.SetWifiLevel(rlcd_ui::WifiLevel::kGood);
    app.mocks().battery.Set(85, false);
    Pump(app, 330);

    // ---- D. 备忘 App：列表/勾选/待删闪烁/空态 ----
    app.mocks().memo.SetItems({
        {"给妈打电话", false},
        {"买牛奶", false},
        {"交周报", true},
    });
    app.router().NavigateTo("memo");
    Shot(app, "t43_memo_list.png");
    ShortPress(app, rlcd_ui::Key::kBoot);          // 选中第 2 条
    LongPress(app, rlcd_ui::Key::kUser);           // 进待删（闪烁相位置真）
    Shot(app, "t43_memo_pending.png", 2);
    ShortPress(app, rlcd_ui::Key::kBoot);          // 取消待删
    ShortPress(app, rlcd_ui::Key::kUser);          // 回第 1 条
    // KEY 双击 = 完成勾选
    g_t += 10; app.PressDown(rlcd_ui::Key::kUser, g_t);
    g_t += 60; app.PressUp(rlcd_ui::Key::kUser, g_t);
    g_t += 50; app.PressDown(rlcd_ui::Key::kUser, g_t);
    g_t += 60; app.PressUp(rlcd_ui::Key::kUser, g_t);
    Shot(app, "t43_memo_done.png", 8);
    app.mocks().memo.SetItems({});
    Pump(app, 10);
    Shot(app, "t43_memo_empty.png");

    // ---- E. 主页右列备忘溢出态（8 条满 + 对话态 5 行窗口） ----
    app.mocks().memo.SetItems({
        {"一", false}, {"二", false}, {"三", false}, {"四", false},
        {"五", false}, {"六", false}, {"七", false}, {"八", false},
    });
    app.router().NavigateTo("home");
    Shot(app, "t43_home_memo_overflow_idle.png");
    feed.SetState(rlcd_ui::ChatState::kListening);
    Shot(app, "t43_home_memo_overflow_chat.png", 12);
    feed.SetState(rlcd_ui::ChatState::kIdle);
    app.mocks().memo.SetItems({});

    // ---- F. R4 终选形态确认（C-round @12px 固化默认）：与 round3b 用户批注
    // 选中图（t43_r3b_r12_cround_idle）同机位同状态，验收页逐像素比对确认一致 ----
    feed.Clear();
    InjectHomeDemo(app, true);
    app.home().InvalidateData();
    feed.SetEmotion("happy");  // 与 round3b 选中图截获时同情绪（像素级同机位可比）
    Pump(app, 10);
    Shot(app, "t43_r4_final_idle.png");
    feed.SetState(rlcd_ui::ChatState::kListening);
    feed.PushMessage("user", "今天有什么安排？");
    feed.PushMessage("assistant", "15:00 开会，一小时内开始，记得带材料。");
    Shot(app, "t43_r4_final_chat.png", 12);
    feed.SetState(rlcd_ui::ChatState::kIdle);
    feed.Clear();

    std::printf("\nt43 截图导出完成：OK=%d FAIL=%d → %s\n", g_ok, g_fail, g_out.c_str());
    return g_fail == 0 ? 0 : 1;
}
