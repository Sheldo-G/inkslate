#ifndef RLCD_UI_APPS_PAGE_TICK_TIMER_H
#define RLCD_UI_APPS_PAGE_TICK_TIMER_H

// 页内 tick 定时器（工单 34 第 4 项下沉共享组件）：6 页（chat/listdemo/pics/
// pomodoro/music/recorder）重复的 250ms 级 lv_timer 样板四段生命周期——
// create（建后立即暂停）/ OnEnter 恢复 / OnLeave 暂停 / Destroy 删除+置空——
// 收敛到本组件。语义与各页原内联写法逐调用一致（渲染快照零变化验收）：
// - Create = lv_timer_create + lv_timer_pause（原页面同款，无判空——
//   lv_timer_pause 对 NULL 安全，且创建失败在 LVGL 中即内存耗尽级）；
// - OnEnter/OnLeave/Destroy = 判空 + resume/pause/delete+置空（原页面同款判空）。
//
// 线程/锁契约同页面（ui/README §2.1）：全部方法由页面在 UI 线程（真机持显示锁）
// 调用，组件不自锁；回调在 lv_timer_handler 内执行（真机 = lvgl_port 持锁任务；
// 模拟器 = Step）。
//
// 层级说明：组件依赖 <lvgl.h>，按 include 纪律（ui/tests/audit_includes.py：
// framework/ 连 lvgl.h 都禁止，apps/ 允许）落位 apps/——与 delete_rhythm.h
// （纯逻辑，framework）互补，是"页面共享 UI 件"层的既定归属。
#include <cstdint>

#include <lvgl.h>

namespace rlcd_ui {

class PageTickTimer {
public:
    using Callback = void (*)(lv_timer_t*);

    PageTickTimer() = default;
    PageTickTimer(const PageTickTimer&) = delete;
    PageTickTimer& operator=(const PageTickTimer&) = delete;

    // 页面 Build()：创建定时器并立即暂停（OnEnter 恢复）。Build 可重入（工单 23）：
    // Destroy() 后再次 Create 合法。
    void Create(Callback callback, uint32_t period_ms, void* user_data) {
        timer_ = lv_timer_create(callback, period_ms, user_data);
        lv_timer_pause(timer_);
    }

    // 页面 OnEnter()：恢复走时（未创建时 no-op）。
    void OnEnter() {
        if (timer_ != nullptr) {
            lv_timer_resume(timer_);
        }
    }

    // 页面 OnLeave()：暂停走时（未创建时 no-op）。
    void OnLeave() {
        if (timer_ != nullptr) {
            lv_timer_pause(timer_);
        }
    }

    // 页面 Destroy()：删除定时器并置空（未创建时 no-op）。
    void Destroy() {
        if (timer_ != nullptr) {
            lv_timer_delete(timer_);
            timer_ = nullptr;
        }
    }

private:
    lv_timer_t* timer_ = nullptr;
};

}  // namespace rlcd_ui

#endif  // RLCD_UI_APPS_PAGE_TICK_TIMER_H
