#ifndef RLCD_SIM_CORE_SHOT_HARNESS_H
#define RLCD_SIM_CORE_SHOT_HARNESS_H

// 截图工具共享 harness（工单 51 延后项 4：sim/tools 11 个截图工具的
// Pump/Shot/ShortPress/LongPress/DoublePress 各拷一份收敛为单一实现）。
// test-only：只被 sim/tools/*.cc 引用，不进设备构建、不进 WASM。
//
// 状态为 inline 函数级 static（每工具一个独立进程 → 单实例安全）；工具内
// 直接推进时间/读统计的代码点（t43/t54/screenshot_dump 的 g_t 操作、main 的
// g_out/g_ok/g_fail）经 T()/Out()/OkCount()/FailCount() 引用绑定保持原形态。
//
// 语义与收敛前逐位一致：33ms 帧步（LV_DEF_REFR_PERIOD，与渲染测试同参）、
// WritePngFile 落盘、"OK  /FAIL" 行打印与计数、按键时序（短按 10+60ms+15 帧
// 双击窗期满 / 长按 25 帧≈825ms>550ms 阈值 / 双击第二击按下即发）。
// Shot 的 settle_frames 无缺省——收敛前各工具缺省不一（3/6/8/45），由各工具
// 的本地一行包装绑定各自原缺省，保证截图零回归。
#include <cstdint>
#include <cstdio>
#include <string>

#include "sim/core/png_writer.h"
#include "sim/core/sim_app.h"
#include "ui/framework/key_event.h"  // rlcd_ui::Key

namespace rlcd_sim {
namespace shot_harness {

struct State {
    uint32_t t = 0;      // Mock 时间轴（ms）
    std::string out = ".";  // 输出目录（argv[1]）
    int ok = 0;
    int fail = 0;
};

inline State& S() {
    static State s;
    return s;
}
inline uint32_t& T() { return S().t; }
inline std::string& Out() { return S().out; }
inline int& OkCount() { return S().ok; }
inline int& FailCount() { return S().fail; }

// 推进 frames 帧，每帧 33ms（LV_DEF_REFR_PERIOD，与渲染测试同参数）
inline void Pump(SimApp& app, int frames) {
    for (int i = 0; i < frames; ++i) {
        S().t += 33;
        app.Step(S().t);
    }
}

inline void ShortPress(SimApp& app, rlcd_ui::Key key) {
    S().t += 10; app.PressDown(key, S().t);
    S().t += 60; app.PressUp(key, S().t);
    Pump(app, 15);  // 双击窗口(400ms)期满，松手短按生效
}

inline void LongPress(SimApp& app, rlcd_ui::Key key) {
    app.PressDown(key, S().t);
    Pump(app, 25);  // ~825ms：超过双键统一 550ms 长按阈值
    app.PressUp(key, S().t);
    Pump(app, 3);
}

// 窗口内第二击按下即发 DoubleClick（key_state_machine 语义，渲染测试同款时序）
inline void DoublePress(SimApp& app, rlcd_ui::Key key) {
    S().t += 10; app.PressDown(key, S().t);
    S().t += 60; app.PressUp(key, S().t);
    Pump(app, 4);
    S().t += 100;
    app.PressDown(key, S().t);
    Pump(app, 2);
    app.PressUp(key, S().t);
    Pump(app, 6);
}

// settle_frames 无缺省（各工具原缺省 3/6/8/45 由本地包装绑定）
inline bool Shot(SimApp& app, const char* name, int settle_frames) {
    Pump(app, settle_frames);
    char path[1024];
    std::snprintf(path, sizeof(path), "%s/%s", S().out.c_str(), name);
    const bool ok = WritePngFile(path, app.framebuffer(), SimApp::kWidth, SimApp::kHeight);
    std::printf("%s %s\n", ok ? "OK  " : "FAIL", path);
    if (ok) { ++S().ok; } else { ++S().fail; }
    return ok;
}

}  // namespace shot_harness
}  // namespace rlcd_sim

#endif  // RLCD_SIM_CORE_SHOT_HARNESS_H
