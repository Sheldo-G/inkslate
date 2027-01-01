// 工单 63 触摸走查截图工具：手势→键语义映射的可视化证据（与渲染测试同源
// SimApp + 覆盖层 SetEnabled(true) + TouchSample 注入时序），不断言，只导出
// 400×300 PNG 供 evidence/t63/round1 验收页（sim 触摸走查图组）。
//
// 走查路径（票面"sim 走查脚本补触摸路径"）：
//   01 tap 按下瞬间     —— KEY 凸起即时现（左凸 x165，与实体 KEY 同款反馈）
//   02 tap 松手后短按   —— 菜单选中项移动（KEY 短按 = 上一项）
//   03 左滑识别瞬间     —— 滑动中凸起可见 + 收回后 BOOT 短按直发（下一项）
//   04 按住 550ms 词牌  —— KEY 长按文字牌（触摸路径词牌同源触发的直接证据）
//
// 用法：
//   cmake --build sim/build/native --target rlcd_t63_shots
//   sim\build\native\rlcd_t63_shots.exe <输出目录>
#include <cstdio>
#include <cstdlib>
#include <string>

#include "sim/core/png_writer.h"
#include "sim/core/sim_app.h"
#include "sim/core/shot_harness.h"  // 工单 51 延后项 4：共享截图 harness

namespace {

using rlcd_sim::SimApp;

uint32_t& g_t = rlcd_sim::shot_harness::T();
std::string& g_out = rlcd_sim::shot_harness::Out();
int& g_ok = rlcd_sim::shot_harness::OkCount();
int& g_fail = rlcd_sim::shot_harness::FailCount();
using rlcd_sim::shot_harness::Pump;

bool Shot(SimApp& app, const char* name, int settle_frames = 3) {
    return rlcd_sim::shot_harness::Shot(app, name, settle_frames);
}

// 触摸样本便捷入口（坐标 = 400×300 仿真系；时间走 harness 全局 g_t）
void Touch(SimApp& app, int x, int y, bool down) {
    app.TouchSample(x, y, down, g_t);
}

}  // namespace

int main(int argc, char** argv) {
    if (argc > 1) g_out = argv[1];
#ifdef _WIN32
    _putenv_s("TZ", "CST-8");
    _tzset();
#endif

    SimApp app;
    app.Init(g_t);
    Pump(app, 6);
    app.keyfb().SetEnabled(true);   // 凸起/词牌可见（t54 工具同款）
    app.router().NavigateTo("menu");
    Pump(app, 6);

    std::printf("== 工单 63 触摸走查截图（手势→键语义映射可视化）==\n");

    // 01 tap 按下瞬间：凸起即时现（触摸按下沿 = kUserPressDown → 状态机
    //    kPressDown 透传 → 覆盖层凸起，与实体 KEY 按下完全同款反馈路径）
    Touch(app, 200, 150, true);
    Pump(app, 3);                    // ~100ms：凸起爬坡可见（ramp 350ms 中段）
    Shot(app, "t63_touch_01_tap_press.png", 1);

    // 02 tap 完成：松手 → 400ms 窗满 → KEY 短按 = 上一项（选中移动定格）
    Touch(app, 200, 150, false);
    Pump(app, 16);                   // >400ms 窗口 + 弹簧缓动落定
    Shot(app, "t63_touch_02_tap_prev.png", 2);

    // 03 左滑：按下 → 横移 ≥40px 识别（收回 kUser 按住 + BOOT 短按直发 =
    //    下一项）；识别瞬间截图（滑动中凸起仍在），随后落定选中移动
    Touch(app, 240, 150, true);
    Pump(app, 2);
    Touch(app, 210, 152, true);      // 途中帧
    Pump(app, 1);
    Touch(app, 190, 152, true);      // dx=-50 → 左滑识别
    Shot(app, "t63_touch_03_swipe_left.png", 1);
    Touch(app, 190, 152, false);     // 抬起（吞咽期）
    Pump(app, 10);                   // BOOT 短按直发落定 + 缓动
    Shot(app, "t63_touch_03b_swipe_result.png", 2);

    // 04 按住 ≥550ms：KEY 长按词牌（触摸路径词牌同源触发——状态机阈值 Tick
    //    即发，词牌 = 当前页 KeySemantics user_long 词，与实体键零差异）。
    //    菜单页 USER 长按 = 进入选中 App：词牌出现在切入后的顶带（覆盖层为
    //    框架级，跨页持续 500ms 寿命）。
    Touch(app, 200, 150, true);
    Pump(app, 18);                   // ~594ms：越过 550 阈值，词牌已发
    Shot(app, "t63_touch_04_hold_plate.png", 1);
    Touch(app, 200, 150, false);
    Pump(app, 22);                   // 词牌寿命走完，回静息

    std::printf("触摸走查截图导出完成：OK=%d FAIL=%d → %s\n", g_ok, g_fail, g_out.c_str());
    return g_fail == 0 ? 0 : 1;
}

