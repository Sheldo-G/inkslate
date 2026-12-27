// 工单 54 Round 2 固化验收截图工具：终态形态（实心黑凸+白描边 / 白框黑字牌 /
// 语义词牌双击 / 呼吸开 / **K 凸左 B 凸右**——用户 2026-12-19 模拟器实测裁决对调）
// 三态特写 + 代表页全景。与渲染测试同源（SimApp + 覆盖层 SetEnabled(true) +
// 真实按键时序），不断言，只导出 400×300 PNG 供 evidence/t54/round2 验收页裁切
// （顶部反馈带 y0..56）。
//
// 用法：
//   cmake --build sim/build/native --target rlcd_t54_shots
//   sim\build\native\rlcd_t54_shots.exe <输出目录>
#include <cstdio>
#include <cstdlib>
#include <string>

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


bool Shot(SimApp& app, const char* name, int settle_frames = 3) {
    return rlcd_sim::shot_harness::Shot(app, name, settle_frames);
}

// 按住 key 到 held_frames 帧（×33ms）时截图，随后松手并静息
void HoldShot(SimApp& app, rlcd_ui::Key key, int held_frames, const char* name) {
    app.PressDown(key, g_t);
    Pump(app, held_frames);
    Shot(app, name, 1);
    app.PressUp(key, g_t);
    Pump(app, 22);  // 回弹 150ms + 文字牌 500ms 寿命走完，回静息基线
}

// 双击序列：第二击按下即成立，dbl_frames 帧后截图（脉冲/反馈牌可见窗内）
void DoubleShot(SimApp& app, rlcd_ui::Key key, int dbl_frames, const char* name) {
    app.PressDown(key, g_t);
    Pump(app, 2);
    app.PressUp(key, g_t);
    Pump(app, 2);
    app.PressDown(key, g_t);   // 窗口内第二击 → DoubleClick 成立
    Pump(app, dbl_frames);
    Shot(app, name, 1);
    app.PressUp(key, g_t);
    Pump(app, 22);
}

// 主页/月历演示数据（t48_layout_shots InjectHomeDemo 同源）：
// 2026-12-13 14:30 周日 + 日程 3 条（15:00 开会 imminent）+ 备忘 + 晴 25°
void InjectDemo(SimApp& app) {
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
    });
    rlcd_ui::WeatherNow w;
    w.city = "苏州"; w.text = "晴"; w.temp_c = 25.0f; w.feels_like_c = 24.0f;
    w.humidity_percent = 55; w.uv_index = 3; w.wind_dir = "东南风";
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
    app.mocks().env.Set(24.5f, 60.0f);
    InjectDemo(app);
    app.keyfb().SetEnabled(true);

    // ==================== A. 主菜单（黑底状态栏：对比度关键页；K 凸左） ====================
    app.router().NavigateTo("menu");
    Pump(app, 10);
    Shot(app, "t54r2_menu_base.png", 4);
    HoldShot(app, rlcd_ui::Key::kUser, 12, "t54r2_menu_k_press.png");   // K 按压（左带）
    HoldShot(app, rlcd_ui::Key::kBoot, 12, "t54r2_menu_b_press.png");   // B 按压（右带）
    // BOOT 长按 = 回主菜单（menu 上幂等无操作，页面稳定）：牌 "BACK"
    HoldShot(app, rlcd_ui::Key::kBoot, 26, "t54r2_menu_b_plate.png");
    // KEY 长按 = 进入选中 App（导航型长按：牌 "ENTER" 跨页悬停在新页上）
    HoldShot(app, rlcd_ui::Key::kUser, 24, "t54r2_menu_k_plate_on_app.png");
    app.router().NavigateTo("menu");
    Pump(app, 10);
    // 长按顶点呼吸两相位（按住阈值后 +0ms / +462ms：深度 8 vs 7）
    app.PressDown(rlcd_ui::Key::kBoot, g_t);
    Pump(app, 25);
    Shot(app, "t54r2_menu_breath_p0.png", 1);
    Pump(app, 14);
    Shot(app, "t54r2_menu_breath_p1.png", 1);
    app.PressUp(rlcd_ui::Key::kBoot, g_t);
    Pump(app, 22);

    // ==================== B. 设置页（白底 PageChrome 反色栏） ====================
    app.router().NavigateTo("settings");
    Pump(app, 10);
    Shot(app, "t54r2_set_base.png", 4);
    HoldShot(app, rlcd_ui::Key::kBoot, 12, "t54r2_set_b_press.png");     // 黑凸白底自辨
    HoldShot(app, rlcd_ui::Key::kUser, 12, "t54r2_set_k_press.png");
    // KEY 长按 = 进入条目：阈值瞬间牌 "ENTER" + 动作同瞬（页面已进编辑态）
    HoldShot(app, rlcd_ui::Key::kUser, 24, "t54r2_set_plate_enter.png");
    // BOOT 长按 = 取消回列表（牌 "CANCEL"）
    HoldShot(app, rlcd_ui::Key::kBoot, 26, "t54r2_set_plate_cancel.png");

    // ==================== C. 主页（横幅顶缘黑底，隐藏状态栏） ====================
    app.router().NavigateTo("home");
    Pump(app, 10);
    Shot(app, "t54r2_home_base.png", 4);
    HoldShot(app, rlcd_ui::Key::kBoot, 12, "t54r2_home_b_press.png");
    // BOOT 双击 = 全局兜底进对话：语义词牌 "CHAT"，页面同瞬进对话态
    DoubleShot(app, rlcd_ui::Key::kBoot, 4, "t54r2_home_dbl_chat.png");
    Pump(app, 6);
    Shot(app, "t54r2_home_chat_state.png", 4);
    app.mocks().chat.SetState(rlcd_ui::ChatState::kIdle);
    app.mocks().chat.Clear();
    Pump(app, 45);
    // KEY 双击（主页无声明）：只双脉冲不出牌（语义档纪律）
    DoubleShot(app, rlcd_ui::Key::kUser, 4, "t54r2_home_dbl_noplate.png");

    // ==================== D. 月历页（KEY 长按导航瞬间：牌浮在新页面上） ====================
    app.router().NavigateTo("calendar");
    Pump(app, 10);
    Shot(app, "t54r2_cal_base.png", 4);
    DoubleShot(app, rlcd_ui::Key::kUser, 4, "t54r2_cal_dbl_bar.png");    // 牌 BAR
    DoubleShot(app, rlcd_ui::Key::kUser, 4, "t54r2_cal_dbl_bar_off.png");
    HoldShot(app, rlcd_ui::Key::kUser, 24, "t54r2_cal_plate_day_on_dayview.png");
    app.router().NavigateTo("calendar");
    Pump(app, 10);

    // ==================== E. 备忘页（删除节奏两段牌：DEL → DELETE） ====================
    app.router().NavigateTo("memo");
    Pump(app, 10);
    Shot(app, "t54r2_memo_base.png", 4);
    HoldShot(app, rlcd_ui::Key::kUser, 24, "t54r2_memo_plate_del.png");
    Pump(app, 4);
    Shot(app, "t54r2_memo_pending.png", 2);
    HoldShot(app, rlcd_ui::Key::kUser, 24, "t54r2_memo_plate_delete.png");
    DoubleShot(app, rlcd_ui::Key::kUser, 4, "t54r2_memo_dbl_done.png");  // 牌 DONE
    app.mocks().memo.SetItems({});

    std::printf("\nt54r2 截图导出完成：OK=%d FAIL=%d → %s\n", g_ok, g_fail, g_out.c_str());
    return g_fail == 0 ? 0 : 1;
}
