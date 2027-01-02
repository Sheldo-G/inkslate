#include "ui/framework/ui_router.h"

#include <algorithm>
#include <utility>

namespace rlcd_ui {
namespace {
constexpr const char* kTag = "UiRouter";
}  // namespace

UiRouter::UiRouter(PageRegistry& registry, Executor executor, LogSink* log)
    : registry_(registry), executor_(std::move(executor)), log_(log) {}

// ===== 投递侧（线程安全） =====

void UiRouter::NavigateTo(const char* page_id) {
    if (page_id == nullptr || page_id[0] == '\0') {
        UiLogf(log_, LogLevel::kError, kTag, "NavigateTo: empty page_id");
        return;
    }
    UiCommand command;
    command.type = UiCommand::Type::kNavigate;
    command.page_id = page_id;
    PostCommand(command);
}

void UiRouter::GoBack() {
    UiCommand command;
    command.type = UiCommand::Type::kBack;
    PostCommand(command);
}

void UiRouter::GoHome() {
    // 与 GoBack 同构的投递命令（工单 30）：MCP self.ui.home / 串口 home /
    // BOOT 长按全局兜底三入口共用同一 ExecuteHome 分发。
    UiCommand command;
    command.type = UiCommand::Type::kHome;
    PostCommand(command);
}

void UiRouter::PostKey(const KeyEvent& key) {
    // 框架未激活时短路：避免无谓的跨线程往返（默认固件里按键路径零额外开销）
    if (!HasActivePage()) {
        return;
    }
    UiCommand command;
    command.type = UiCommand::Type::kKey;
    command.key = key;
    PostCommand(command);
}

void UiRouter::PostRedraw() {
    if (!HasActivePage()) {
        return;
    }
    UiCommand command;
    command.type = UiCommand::Type::kRedraw;
    PostCommand(command);
}

void UiRouter::PostCommand(const UiCommand& command) {
    if (!executor_) {
        UiLogf(log_, LogLevel::kError, kTag, "PostCommand: executor not set");
        return;
    }
    executor_([this, command]() { ExecuteCommand(command); });
}

void UiRouter::PostTask(std::function<void()> task) {
    if (!executor_) {
        UiLogf(log_, LogLevel::kError, kTag, "PostTask: executor not set");
        return;
    }
    if (!task) {
        return;
    }
    executor_(std::move(task));
}

// ===== 执行侧（UI 线程 + 已持显示锁） =====

void UiRouter::ExecuteCommand(const UiCommand& command) {
    switch (command.type) {
        case UiCommand::Type::kNavigate:
            ExecuteNavigate(command.page_id);
            break;
        case UiCommand::Type::kBack:
            ExecuteBack();
            break;
        case UiCommand::Type::kHome:
            ExecuteHome();
            break;
        case UiCommand::Type::kKey:
            ExecuteKey(command.key);
            break;
        case UiCommand::Type::kRedraw:
            ExecuteRedraw();
            break;
    }
}

void UiRouter::ExecuteNavigate(const std::string& page_id) {
    Page* target = registry_.Find(page_id.c_str());
    if (target == nullptr) {
        UiLogf(log_, LogLevel::kError, kTag, "navigate to unknown page: %s", page_id.c_str());
        return;
    }
    Activate(target, /*push_current_to_back_stack=*/true);
}

void UiRouter::ExecuteBack() {
    if (back_stack_.empty()) {
        // 无历史：退出框架，交还宿主默认 UI（当前页 → nullptr，宿主回调恢复 legacy 页面）
        Page* current = current_page_.load();
        if (current != nullptr) {
            current->OnLeave();
            current_page_.store(nullptr);
            UiLogf(log_, LogLevel::kInfo, kTag, "back: exit framework, page %s left",
                   current->Id());
            // 常驻预算（工单 23）：退出框架即回收全部可销毁页面（含当前页），
            // 内存回 legacy 水位——先于 on_current_changed_（模拟器会在回调里
            // 重新导航回菜单，属新一轮 activate 周期，正常重建）。
            EvictAllResident();
            if (on_current_changed_) {
                on_current_changed_(nullptr);
            }
        }
        return;
    }
    std::string target_id = back_stack_.back();
    back_stack_.pop_back();
    Page* target = registry_.Find(target_id.c_str());
    if (target == nullptr) {
        UiLogf(log_, LogLevel::kError, kTag, "back target vanished: %s", target_id.c_str());
        return;
    }
    Activate(target, /*push_current_to_back_stack=*/false);
}

void UiRouter::ExecuteHome() {
    // 工单 30（spec 修订终稿）："回主菜单"= 重置到根，不是普通导航：
    // 1) 清空返回栈——主菜单为根页面（工单 14 契约），home 后任何跨根历史都是
    //    残留；清栈后 GoBack = 空栈退出框架（宿主回调兜底回主菜单），行为确定，
    //    不会出现"在菜单上 back 翻出旧页面"的怪异路径。
    // 2) 激活主菜单不压栈（当前页不进历史）。
    // 3) 已在主菜单 → Activate 幂等早退 = 无操作（不重建、无生命周期事件）。
    Page* target = registry_.Find(kHomePageId);
    if (target == nullptr) {
        UiLogf(log_, LogLevel::kError, kTag, "home page not registered: %s", kHomePageId);
        return;
    }
    back_stack_.clear();
    Activate(target, /*push_current_to_back_stack=*/false);
}

void UiRouter::ExecuteKey(const KeyEvent& key) {
    // 按键视觉反馈单点注入（工单 54）：页面分发前通知观察者（凸起/文字牌）。
    // 无活动页也通知——反馈是框架级全页面覆盖，不依赖页面存在。
    if (key_observer_ != nullptr) {
        key_observer_->OnKeyEvent(key);
    }
    // 框架级模态确认浮框拦截（工单 72）：打开期间优先消费全部按键，
    // 阻止透传到页面 OnKey 与 ApplyGlobalFallback（关闭后自然恢复路由）。
    if (modal_interceptor_ != nullptr && modal_interceptor_->OnModalKey(key)) {
        return;
    }
    Page* current = current_page_.load();
    if (current == nullptr) {
        return;
    }
    if (current->OnKey(key)) {
        return;  // 页面已消费
    }
    // 未消费 → 全局兜底语义（工单 04）
    ApplyGlobalFallback(key);
}

void UiRouter::ApplyGlobalFallback(const KeyEvent& key) {
    // spec 修订终稿全局兜底（工单 30，任意页面可用，与唤醒词并存）：
    // - BOOT 长按 = 回主菜单（直达 kHomePageId 并清返回栈；已在主菜单则无操作。
    //   旧语义"返回上一级"由页面内消费型长按与 self.ui.back/串口 back 保留）；
    // - BOOT 双击 = 开始/停止 AI 对话（对话中 ToggleChat 即打断播报/关闭通道）。
    // 其余按键（BOOT 短按=下一项、KEY 长按=确定 等）属页面语义，未消费即静默丢弃。
    if (key.key != Key::kBoot) {
        return;
    }
    if (key.action == KeyAction::kLongPress) {
        UiLogf(log_, LogLevel::kInfo, kTag, "fallback: BOOT long press -> home (%s)", kHomePageId);
        ExecuteHome();
    } else if (key.action == KeyAction::kDoubleClick) {
        if (fallback_audio_ != nullptr) {
            UiLogf(log_, LogLevel::kInfo, kTag, "fallback: BOOT double click -> toggle chat");
            fallback_audio_->ToggleChat();
        } else {
            UiLogf(log_, LogLevel::kWarn, kTag,
                   "fallback: BOOT double click ignored (no AudioControl bound)");
        }
    }
}

void UiRouter::SetChatFlow(ChatFeed* chat_feed, const char* chat_page_id,
                           bool sticky_chat_page) {
    chat_feed_ = chat_feed;
    if (chat_page_id != nullptr && chat_page_id[0] != '\0') {
        chat_page_id_ = chat_page_id;
    }
    chat_flow_.SetStickyChatPage(sticky_chat_page);  // 工单 43：主页即对话页
    chat_flow_.Reset();
}

void UiRouter::ExecuteRedraw() {
    // 模态确认浮框 1Hz 超时倒计时（工单 72）：即便无页面切换也持续推进。
    if (modal_interceptor_ != nullptr) {
        modal_interceptor_->OnModalTick();
    }
    Page* current = current_page_.load();
    if (current == nullptr) {
        return;
    }
    // 对话流自动导航（工单 06）：redraw tick（真机/模拟器 1Hz）驱动策略。
    // 未注入 ChatFeed 时零开销，行为与工单 05 前一致。
    if (chat_feed_ != nullptr) {
        const bool chat_active = (chat_feed_->GetState() != ChatState::kIdle);
        const bool on_chat_page = (chat_page_id_ == current->Id());
        const ChatFlowPolicy::Action action = chat_flow_.OnTick(chat_active, on_chat_page);
        if (action == ChatFlowPolicy::Action::kEnterChat) {
            UiLogf(log_, LogLevel::kInfo, kTag,
                   "chat flow: chat active -> auto enter %s", chat_page_id_.c_str());
            ExecuteNavigate(chat_page_id_);
        } else if (action == ChatFlowPolicy::Action::kExitChat) {
            UiLogf(log_, LogLevel::kInfo, kTag,
                   "chat flow: chat ended -> auto back to previous page");
            ExecuteBack();
        }
        current = current_page_.load();  // 自动导航可能已切换当前页
        if (current == nullptr) {
            return;
        }
    }
    current->OnRedraw();
}

// ===== 内部 =====

void UiRouter::Activate(Page* target, bool push_current_to_back_stack) {
    Page* current = current_page_.load();
    if (current == target) {
        return;  // 幂等：重复导航到当前页无副作用
    }
    if (parent_ == nullptr) {
        UiLogf(log_, LogLevel::kError, kTag,
               "activate(%s): parent not set (host must SetParent first)", target->Id());
        return;
    }
    if (current != nullptr) {
        current->OnLeave();
        if (push_current_to_back_stack) {
            PushBack(current->Id());
        }
    }
    // 常驻预算（工单 23）：构建新页前先按 LRU 驱逐旧页（destroy-before-build，
    // 切换峰值内存不叠加两棵对象树）。被驱逐页面重进时由 EnsureBuilt 重建。
    EvictForIncoming(target);
    EnsureBuilt(target);
    current_page_.store(target);
    target->OnEnter();
    UiLogf(log_, LogLevel::kInfo, kTag, "page activated: %s", target->Id());
    if (on_current_changed_) {
        on_current_changed_(target);
    }
}

void UiRouter::EnsureBuilt(Page* page) {
    auto it = std::find(resident_pages_.begin(), resident_pages_.end(), page);
    if (it != resident_pages_.end()) {
        // 已驻留：touch 为 MRU（移到 LRU 尾部），不重复 Build
        resident_pages_.erase(it);
        resident_pages_.push_back(page);
        return;
    }
    // build begin/end 双日志：真机串口时间戳差 = 页面重建耗时（工单 23 验收，
    // 目标 <300ms）；框架无时钟依赖，耗时由日志时间戳离线计算。
    UiLogf(log_, LogLevel::kInfo, kTag, "page build begin: %s", page->Id());
    page->Build(parent_);
    UiLogf(log_, LogLevel::kInfo, kTag, "page build end: %s", page->Id());
    resident_pages_.push_back(page);
}

void UiRouter::EvictForIncoming(Page* incoming) {
    size_t idx = 0;
    while (idx < resident_pages_.size() && resident_pages_.size() >= kMaxResidentPages) {
        Page* candidate = resident_pages_[idx];
        if (candidate == incoming) {
            ++idx;  // 目标页自身不驱逐
            continue;
        }
        if (EvictPage(candidate)) {
            continue;  // 已移出常驻集（vector 左移），idx 不动接着看下一个
        }
        ++idx;  // 不支持销毁：保持驻留，跳过
    }
}

bool UiRouter::EvictPage(Page* page) {
    if (!page->Destroy()) {
        return false;  // 页面未覆写 Destroy（默认 opt-out）：永久驻留
    }
    auto it = std::find(resident_pages_.begin(), resident_pages_.end(), page);
    if (it != resident_pages_.end()) {
        resident_pages_.erase(it);
    }
    UiLogf(log_, LogLevel::kInfo, kTag, "page evicted: %s", page->Id());
    return true;
}

void UiRouter::EvictAllResident() {
    // 退出框架（工单 23）：全部可销毁驻留页回收，内存回 legacy 水位——
    // "退出框架 + WiFi TLS 重连"叠加窗口不再被页面对象树垫高。
    for (size_t i = resident_pages_.size(); i-- > 0;) {
        Page* page = resident_pages_[i];
        if (page->Destroy()) {
            resident_pages_.erase(resident_pages_.begin() + static_cast<ptrdiff_t>(i));
            UiLogf(log_, LogLevel::kInfo, kTag, "page evicted: %s (exit framework)", page->Id());
        }
    }
}

void UiRouter::PushBack(const std::string& page_id) {
    if (back_stack_.size() >= kMaxBackDepth) {
        UiLogf(log_, LogLevel::kWarn, kTag, "back stack overflow, drop oldest: %s",
               back_stack_.front().c_str());
        back_stack_.erase(back_stack_.begin());
    }
    back_stack_.push_back(page_id);
}

const char* UiRouter::GetCurrentPageId() {
    Page* current = current_page_.load();
    return current != nullptr ? current->Id() : "";
}

}  // namespace rlcd_ui
