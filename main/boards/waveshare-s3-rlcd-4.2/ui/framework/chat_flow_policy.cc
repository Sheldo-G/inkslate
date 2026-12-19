#include "ui/framework/chat_flow_policy.h"

namespace rlcd_ui {

ChatFlowPolicy::Action ChatFlowPolicy::OnTick(bool chat_active, bool on_chat_page) {
    if (chat_active) {
        inactive_ticks_ = 0;
    } else if (inactive_ticks_ < kExitGraceTicks) {
        ++inactive_ticks_;
    }

    // 用户手动离开对话页（返回键/导航到别处）→ 放弃自动接管，
    // 且本轮对话期间不再强行拉回（suppress 到对话结束为止）。
    // 工单 50：离开判定补 was_on_chat_page_ 边沿——旧版只认 auto_entered_，
    // 漏掉"对话激活时用户本就停在对话页"的路径（工单 43 后主页即对话页，
    // BOOT 双击原地进对话是最常见入口）：该路径两个标志都不置位，用户
    // 第一次切页被下一 tick 判成"对话激活但不在对话页"→ 自动进入把目标页
    // 顶掉（回弹）；回弹置起 auto_entered_ 后第二次切页才正常。修复原则：
    // 用户显式导航优先——上一 tick 在对话页、本 tick 不在、且对话在两个
    // tick 间持续活跃（was_chat_active_，区分"同一轮对话中离开"与"新一轮
    // 对话激活时恰好在别页"），一律视为用户手动离开并 suppress。
    if (!on_chat_page &&
        (auto_entered_ || (was_on_chat_page_ && chat_active && was_chat_active_))) {
        auto_entered_ = false;
        suppressed_ = true;
    }
    was_on_chat_page_ = on_chat_page;
    was_chat_active_ = chat_active;
    if (!chat_active) {
        suppressed_ = false;
    }

    if (chat_active) {
        // 自动进入：仅当框架有页面且不在对话页时发生一次。
        // on_chat_page==true 且非自动进入 = 用户手动进页，保持用户意图。
        if (!on_chat_page && !auto_entered_ && !suppressed_) {
            auto_entered_ = true;
            return Action::kEnterChat;
        }
        return Action::kNone;
    }

    // 对话已结束：仅自动进入的场景在宽限期满后退出。
    // 工单 43 粘性模式（主页即对话页）：不返回 kExitChat——对话结束不跳页，
    // 页面自身回空闲态；这里只清除自动标记（后续对话可再次自动进入）。
    if (auto_entered_ && on_chat_page && inactive_ticks_ >= kExitGraceTicks) {
        auto_entered_ = false;
        return sticky_ ? Action::kNone : Action::kExitChat;
    }
    return Action::kNone;
}

void ChatFlowPolicy::Reset() {
    auto_entered_ = false;
    suppressed_ = false;
    was_on_chat_page_ = false;
    was_chat_active_ = false;
    inactive_ticks_ = 0;
}

}  // namespace rlcd_ui
