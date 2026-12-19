#ifndef RLCD_UI_APPS_HELLO_PAGE_H
#define RLCD_UI_APPS_HELLO_PAGE_H

#include <lvgl.h>

#include "ui/framework/app_context.h"
#include "ui/framework/page.h"

namespace rlcd_ui {

// 框架示范页（工单 02 验收载体），演示：
// - 五段生命周期：Build（惰性一次）/ OnEnter / OnLeave / OnKey / OnRedraw；
// - 可见性约定：OnEnter 显示根容器、OnLeave 隐藏；
// - 服务注入用法：NavRouter（返回）、AudioControl（AI 对话）、ClockProvider（开机秒数）。
//
// 键位（演示 spec 终稿语义的分发通道，状态机本体在工单 04）：
// - BOOT 短按：计数 +1；KEY 短按：计数 -1
// - BOOT 长按：NavRouter::GoBack()（无历史时退出框架，宿主回调自动回主菜单）
// - BOOT 双击：AudioControl::ToggleChat()（AI 对话开始/打断）
// - KEY 双击：预留，不消费（演示未消费语义）
// OnRedraw（宿主 1Hz 投递）：刷新开机秒数。
class HelloPage : public Page {
public:
    static constexpr const char* kPageId = "hello";

    explicit HelloPage(const AppContext& ctx) : ctx_(ctx) {}

    const char* Id() const override { return kPageId; }
    const char* Title() const override { return "Hello"; }

    void Build(lv_obj_t* parent) override;
    void OnEnter() override;
    void OnLeave() override;
    bool OnKey(const KeyEvent& key) override;
    void OnRedraw() override;
    // 工单 23：销毁对象树释放常驻内存；计数/最近按键为逻辑状态，跨重建保持。
    bool Destroy() override;

private:
    void RefreshCounter();
    void RefreshLastKey();
    void RefreshUptime();

    AppContext ctx_;
    lv_obj_t* root_ = nullptr;
    lv_obj_t* counter_label_ = nullptr;
    lv_obj_t* last_key_label_ = nullptr;
    lv_obj_t* uptime_label_ = nullptr;

    int counter_ = 0;
    bool have_last_key_ = false;
    KeyEvent last_key_{};
};

}  // namespace rlcd_ui

#endif  // RLCD_UI_APPS_HELLO_PAGE_H
