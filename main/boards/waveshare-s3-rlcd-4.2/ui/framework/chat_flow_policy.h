#ifndef RLCD_UI_FRAMEWORK_CHAT_FLOW_POLICY_H
#define RLCD_UI_FRAMEWORK_CHAT_FLOW_POLICY_H

namespace rlcd_ui {

// 对话页自动进入/退出策略（工单 06，纯逻辑、宿主可测）。
//
// 语义（spec 用户故事 7-10 + 工单验收"对话结束后回到拉起前页面"）：
// - 对话激活（双击 BOOT 兜底 ToggleChat / 唤醒词，两条触发路径同一状态源）且
//   框架有活动页面但不在对话页 → kEnterChat（宿主接 NavigateTo("chat")，压返回栈）；
// - 自动进入后对话结束（连续 kExitGraceTicks 个不活跃 tick，防状态抖动）且仍停在
//   对话页 → kExitChat（宿主接 GoBack()，回到拉起前页面）；
// - 用户手动进对话页（非自动进入）→ 永不自动退出（用户意图优先）；
// - 自动进入后用户手动离开对话页（BOOT 长按返回等）→ 清除自动标记，不再干预。
//
// 驱动方式：由宿主在固定节拍调用 OnTick（真机/模拟器都是 1Hz 的 UiRouter
// ExecuteRedraw），用"不活跃 tick 计数"而非毫秒钟——框架无需注入时钟，
// 测试完全确定。无活动页面时 PostRedraw 短路（工单 14 起真机框架常驻激活，
// 主菜单为根页面，实际不再出现无页面态）。
class ChatFlowPolicy {
public:
    // 对话结束后延迟退出的 tick 数（1Hz 节拍下 ≈3 秒）
    static constexpr int kExitGraceTicks = 3;

    enum class Action { kNone, kEnterChat, kExitChat };

    // chat_active = 对话进行中（connecting/listening/thinking/speaking）；
    // on_chat_page = 框架当前页是对话页。返回宿主应执行的导航动作。
    Action OnTick(bool chat_active, bool on_chat_page);

    // 工单 43：主页即对话页（粘性根页）模式。置 true 后 kExitChat 永不返回——
    // 对话结束时不跳页，由页面自身回空闲态（清文字/头像缩小/时钟带展开，
    // 主页两态过渡规格 Q6-A）。自动进入（从其它页拉起对话页）语义不变，
    // 只是宽限期满后不再 GoBack，停留在对话页并清除自动标记。
    void SetStickyChatPage(bool sticky) { sticky_ = sticky; }
    bool sticky_chat_page() const { return sticky_; }

    // 清空自动进入标记（宿主在框架退出等场景可显式复位）
    void Reset();

    bool auto_entered() const { return auto_entered_; }
    bool suppressed() const { return suppressed_; }

private:
    bool auto_entered_ = false;
    bool suppressed_ = false;  // 用户本轮对话中已手动离开对话页 → 不再自动拉回
    bool was_on_chat_page_ = false;  // 上一 tick 是否在对话页（工单 50 离开边沿判定）
    bool was_chat_active_ = false;   // 上一 tick 对话是否活跃（区分同轮离开/新轮激活）
    bool sticky_ = false;      // 工单 43：对话页=常驻根页时，结束不跳页
    int inactive_ticks_ = 0;
};

}  // namespace rlcd_ui

#endif  // RLCD_UI_FRAMEWORK_CHAT_FLOW_POLICY_H
