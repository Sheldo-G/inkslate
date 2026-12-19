#ifndef RLCD_UI_APPS_MEMO_PAGE_H
#define RLCD_UI_APPS_MEMO_PAGE_H

#include <lvgl.h>

#include <cstddef>
#include <string>
#include <vector>

#include "ui/apps/page_chrome.h"
#include "ui/apps/page_tick_timer.h"
#include "ui/framework/app_context.h"
#include "ui/framework/delete_rhythm.h"
#include "ui/framework/page.h"
#include "ui/framework/services.h"

namespace rlcd_ui {

// 备忘 App（工单 43，注册 id "memo"）——轻量待办清单的完整列表页。
// **顶替 listdemo 的主菜单位置**（listdemo 保留注册但进隐藏名单，框架测试仍用；
// 决策记录见工单 43 Comments）。
//
// 职责边界（Q7 定稿）：备忘 = 无日期、无提醒的纯待办（内容+顺序，≤8 条）；
// 两键打不了字——**新增走语音（self.memo.add）/ Web 配置页**，本页只做
// 浏览 + 完成勾选 + 删除（DeleteRhythm 统一节奏，§2.5）。
//
// 布局（400×300 黑底白字 + PageChrome）：反色状态栏中区 = "备忘 · N 条"；
// 8 行全量列表（kMaxItems=8 无需滚动窗口；选中行反白，已完成 [x] 前缀）；
// 状态行 = 待删提示 / 操作结果文案；底部 5×7 提示行。
//
// 键位：BOOT 短按=下一项 / KEY 短按=上一项（环绕）；KEY 双击=完成勾选切换；
// KEY 长按=删除节奏（待删闪烁 → 再长按真删 → BOOT 短按取消 → 4s 超时）；
// BOOT 长按（回主菜单）/ BOOT 双击（AI 对话）不消费 → 全局兜底。
class MemoPage : public Page {
public:
    static constexpr const char* kPageId = "memo";
    static constexpr uint32_t kPollPeriodMs = 250;  // = DeleteRhythm 闪烁半周期
    // 语义标签（工单 46/54 单一事实源）：待删态切 DeleteRhythm::kPendingSem
    static constexpr KeySemantics kSem{
        /*lead=*/"B/K sel", /*boot_long=*/"menu", /*user_long=*/"del",
        /*boot_double=*/nullptr, /*user_double=*/"done", /*tail=*/nullptr};
    // 行几何（8 行全量：kMaxItems 上限即行数上限，零滚动逻辑）
    static constexpr int kRowY0 = 30;
    static constexpr int kRowH = 24;
    static constexpr size_t kVisibleRows = 8;

    explicit MemoPage(const AppContext& ctx);

    const char* Id() const override { return kPageId; }
    const char* Title() const override { return "备忘"; }
    PageChrome& chrome() { return chrome_; }  // 工单 54：单一事实源审计断言入口

    void Build(lv_obj_t* parent) override;
    void OnEnter() override;
    void OnLeave() override;
    bool OnKey(const KeyEvent& key) override;
    void OnRedraw() override;
    bool Destroy() override;
    // ===== 测试/验收观测面（外部行为，渲染断言用） =====
    size_t count() const { return items_.size(); }
    size_t selected() const { return selected_; }
    const std::string& row_text(size_t i) const;      // 最近渲染的行文本
    bool row_inverted(size_t i) const;                // 选中/待删闪烁的反白态
    bool pending_delete() const { return rhythm_.pending(); }
    const std::string& status_text() const { return status_text_; }
    const std::string& hint_text() const { return chrome_.hint_text(); }  // 批注 1 断言用
    const std::string& center_text() const { return chrome_.center_text(); }

private:
    void Reload();                    // 重读 store + 签名比较刷新行（变化才写）
    void RefreshRows();               // 行文本/反白/显隐落屏
    void SetStatus(const std::string& text);
    void ToggleDoneSelected();
    void DeleteSelected();
    static void PollTimerCb(lv_timer_t* timer);
    uint32_t NowMs() const;

    AppContext ctx_;
    PageChrome chrome_;
    lv_obj_t* root_ = nullptr;
    lv_obj_t* rows_[kVisibleRows] = {};
    lv_obj_t* empty_label_ = nullptr;
    lv_obj_t* status_label_ = nullptr;
    PageTickTimer poll_timer_;
    DeleteRhythm rhythm_;

    std::vector<MemoItem> items_;     // store 快照（Reload 刷新）
    size_t selected_ = 0;
    std::string signature_;           // 内容+完成态签名（变化才重读/重写）
    std::string status_text_;
    std::string row_cache_[kVisibleRows];   // "变化才写"渲染缓存
    bool row_inv_cache_[kVisibleRows] = {};
    std::string center_cache_;
};

}  // namespace rlcd_ui

#endif  // RLCD_UI_APPS_MEMO_PAGE_H
