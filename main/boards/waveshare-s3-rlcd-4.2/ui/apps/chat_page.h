#ifndef RLCD_UI_APPS_CHAT_PAGE_H
#define RLCD_UI_APPS_CHAT_PAGE_H

#include <lvgl.h>

#include <string>

#include "ui/apps/page_tick_timer.h"  // 工单 34：页内 tick 定时器共享组件
#include "ui/framework/app_context.h"
#include "ui/framework/page.h"

namespace rlcd_ui {

// AI 对话页（工单 06，注册 id = §2.7 槽位契约的 "chat"）。设备的灵魂页面。
//
// 布局（400×300 单色反射屏，黑底白字）：
// ┌────────────────────────────────────┐
// │ [大表情 96×96]   聆听中…            │  表情 = xiaozhi twemoji 32px ×3 放大
// │                  开心               │  状态字 48px + 情绪中文 16px
// ├────────────────────────────────────┤
// │ 我: 今天天气怎么样？                 │  转录区（保尾滚动窗口，
// │ AI: 上海今天多云，12℃…              │   ChatViewModel 组合/截断，
// │ …（贴底跟随，新消息自动滚动）          │   BOOT 短按上翻 / KEY 短按下翻）
// ├────────────────────────────────────┤
// │ 双击=对话/打断 · 短按=翻页 · 长按=回主菜单 │
// └────────────────────────────────────┘
//
// 数据源 = AppContext::chat（ChatFeed 服务）：真机由板级 Display 子类收到的
// SetChatMessage/SetEmotion 桥接 + Application 状态机；模拟器由 MockChatFeed
// 脚本化注入。页面以 250ms lv_timer 轮询快照（OnEnter 恢复/OnLeave 暂停，
// 同 listdemo 闪烁定时器模式），绝不自锁、绝不跨线程碰 LVGL。
//
// 按键语义：BOOT 短按=上翻一页、KEY 短按=下翻一页（翻到底恢复贴底跟随）；
// BOOT 长按（返回）/ BOOT 双击（开始对话；播报中=打断，走 AbortSpeaking 链路）
// 均不消费 → 路由全局兜底（工单 04 语义不变）。
//
// 自动进入/退出（双击与唤醒词两条路径）不在本页——由 UiRouter × ChatFlowPolicy
// 驱动（framework/chat_flow_policy.h），本页只负责呈现。
class ChatPage : public Page {
public:
    static constexpr const char* kPageId = "chat";
    // 转录文本字节预算（≈13 行 16px 中文；超窗按保尾窗口丢弃最旧，见 ChatViewModel）
    static constexpr size_t kTranscriptBudgetBytes = 768;
    // 手动翻页步长（px）
    static constexpr int kScrollPagePx = 56;
    // 数据轮询周期（ms）：转录/状态/情绪变化上屏延迟上界
    static constexpr uint32_t kPollPeriodMs = 250;

    explicit ChatPage(const AppContext& ctx) : ctx_(ctx) {}

    const char* Id() const override { return kPageId; }
    const char* Title() const override { return "AI对话"; }

    void Build(lv_obj_t* parent) override;
    void OnEnter() override;
    void OnLeave() override;
    bool OnKey(const KeyEvent& key) override;
    void OnRedraw() override;
    // 工单 23：销毁对象树 + 轮询定时器 + 渲染缓存（防重建后"变化才写"跳写空白）。
    bool Destroy() override;

    // ===== 测试/验收观测面（外部行为，宿主断言用） =====
    bool following() const { return follow_bottom_; }       // 是否贴底跟随最新
    int scroll_top() const;                                  // 转录滚动偏移（0=顶部）
    const std::string& transcript_text() const { return last_transcript_; }
    const std::string& status_text() const { return last_status_; }
    const std::string& emotion() const { return last_emotion_; }

private:
    void Refresh();
    void ScrollPage(int delta_px);
    void ApplyEmoji(const std::string& emotion);
    static void PollTimerCb(lv_timer_t* timer);

    AppContext ctx_;
    lv_obj_t* root_ = nullptr;
    lv_obj_t* emoji_img_ = nullptr;
    lv_obj_t* status_label_ = nullptr;
    lv_obj_t* emotion_label_ = nullptr;
    lv_obj_t* transcript_cont_ = nullptr;
    lv_obj_t* transcript_label_ = nullptr;
    PageTickTimer poll_timer_;  // 工单 34：PageTickTimer 组件（原 lv_timer_t* 样板）

    std::string last_status_;
    std::string last_emotion_;
    std::string last_transcript_;
    bool follow_bottom_ = true;
};

}  // namespace rlcd_ui

#endif  // RLCD_UI_APPS_CHAT_PAGE_H
