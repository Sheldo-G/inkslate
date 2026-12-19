#ifndef RLCD_UI_APPS_LIST_DEMO_PAGE_H
#define RLCD_UI_APPS_LIST_DEMO_PAGE_H

#include <lvgl.h>

#include <string>
#include <vector>

#include "ui/apps/page_tick_timer.h"  // 工单 34：页内 tick 定时器共享组件
#include "ui/framework/app_context.h"
#include "ui/framework/delete_rhythm.h"
#include "ui/framework/page.h"

namespace rlcd_ui {

// 列表删除节奏演示页（工单 04 验收载体）。
// 同时是 DeleteRhythm 框架组件的首个使用范例，供后续列表类 App
// （音乐/录音/图片，第二期的工单）直接照抄集成模式：
// - BOOT 短按 = 下一项，KEY 短按 = 上一项（spec 终稿导航语义）；
// - KEY 长按 = 进待删（选中行闪烁）→ 再长按 KEY = 真删；
// - BOOT 短按 = 取消待删；4 秒无操作自动取消（DeleteRhythm 驱动）；
// - BOOT 长按（回主菜单，全局兜底 home，工单 30）/ BOOT 双击（AI 对话）
//   本页不消费 → 路由全局兜底。
// 数据为内存假列表（演示载体，不持久化）。
class ListDemoPage : public Page {
public:
    static constexpr const char* kPageId = "listdemo";
    static constexpr int kMaxRows = 5;

    explicit ListDemoPage(const AppContext& ctx) : ctx_(ctx) {
        BindRhythm();
        // 演示数据初始化放构造而非 Build：Build 可重入（工单 23 销毁/重建），
        // 逻辑状态（条目/选中位）须跨重建保持，重进页面不"复活"已删条目。
        items_ = {"晨跑 30 分钟", "买牛奶", "写周报", "给植物浇水", "读一章书"};
    }

    const char* Id() const override { return kPageId; }
    const char* Title() const override { return "列表演示"; }

    void Build(lv_obj_t* parent) override;
    void OnEnter() override;
    void OnLeave() override;
    bool OnKey(const KeyEvent& key) override;
    void OnRedraw() override;
    // 工单 23：销毁对象树 + 闪烁定时器；条目/选中位为逻辑状态，跨重建保持。
    bool Destroy() override;

    // 测试/验收观测面（外部行为，宿主断言用）
    size_t item_count() const { return items_.size(); }
    int selected() const { return selected_; }
    bool delete_pending() const { return rhythm_.pending(); }

private:
    void BindRhythm();
    void DeleteSelected();
    void RefreshList();
    uint32_t NowMs() const;
    static void BlinkTimerCb(lv_timer_t* timer);

    AppContext ctx_;
    DeleteRhythm rhythm_;
    std::vector<std::string> items_;
    int selected_ = 0;

    lv_obj_t* root_ = nullptr;
    lv_obj_t* title_label_ = nullptr;
    lv_obj_t* row_labels_[kMaxRows] = {nullptr};
    lv_obj_t* status_label_ = nullptr;
    PageTickTimer blink_timer_;  // 工单 34：PageTickTimer 组件（原 lv_timer_t* 样板）
};

}  // namespace rlcd_ui

#endif  // RLCD_UI_APPS_LIST_DEMO_PAGE_H
