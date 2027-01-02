#ifndef RLCD_UI_FRAMEWORK_UI_ROUTER_H
#define RLCD_UI_FRAMEWORK_UI_ROUTER_H

#include <atomic>
#include <cstddef>
#include <functional>
#include <string>
#include <vector>

#include "ui/framework/chat_flow_policy.h"
#include "ui/framework/confirm_modal_model.h"
#include "ui/framework/key_event.h"
#include "ui/framework/log_sink.h"
#include "ui/framework/page.h"
#include "ui/framework/page_registry.h"
#include "ui/framework/services.h"

namespace rlcd_ui {

// 框架命令：投递（任意线程）与执行（UI 线程）分离的统一载体。
// 工单 05 的 MCP 工具 / 串口控制台 / Web 配置页动作投递同一命令结构，
// 保证"语音、串口、按键三种入口走同一个分发函数"（spec 用户故事 43）。
struct UiCommand {
    enum class Type { kNavigate, kBack, kHome, kKey, kRedraw };
    Type type = Type::kRedraw;
    std::string page_id;  // kNavigate 用
    KeyEvent key;         // kKey 用
};

// 按键事件观察者（工单 54）：ExecuteKey 的**单点注入**接缝——所有按键事件
// （原始 kPressDown/kRelease + 语义 kShortPress/kLongPress/kDoubleClick）在
// 分发给页面前先通知观察者。KeyFeedbackOverlay（顶部凸起/文字牌）经此驱动：
// 设备 Button / 模拟器键盘 / 串口 `key` 注入三端同源（全部经 KeyStateMachine →
// PostKey → ExecuteKey）。观察者回调运行在 UI 线程 + 持显示锁上下文（§2.2），
// 绝不允许阻塞/重入导航。未注入时 ExecuteKey 行为与工单 53 前完全一致。
class KeyObserver {
public:
    virtual ~KeyObserver() = default;
    virtual void OnKeyEvent(const KeyEvent& key) = 0;
};

// NavRouter 的框架实现：页面激活 / 返回栈 / 按键与重绘分发。
//
// 线程模型（硬性契约）：
// - 投递侧（NavigateTo/GoBack/GoHome/PostKey/PostRedraw/PostCommand）：任意线程可调。
//   命令交给 executor 转投 UI 线程：
//   * 真机：executor = Application::Schedule + DisplayLockGuard（宿主壳注入）；
//   * 模拟器：executor = 压入主循环命令队列。
//   executor 绝不允许内联同步执行任务（避免 OnKey 内导航造成重入），
//   必须"排队、稍后在 UI 线程执行"。
// - 执行侧（Execute*）：只允许 UI 线程且已持显示锁时调用（"调用方持锁"模型，
//   框架内部绝不加锁）。宿主壳的 executor 与宿主测试负责满足该前提。
class UiRouter : public NavRouter {
public:
    using Executor = std::function<void(std::function<void()>)>;

    explicit UiRouter(PageRegistry& registry, Executor executor, LogSink* log = nullptr);

    // ===== 投递侧（线程安全） =====
    void NavigateTo(const char* page_id) override;
    void GoBack() override;
    // 回主菜单（工单 30，spec 修订终稿）：直达 kHomePageId 并清空返回栈。
    // MCP self.ui.home / 串口 home / BOOT 长按全局兜底三入口共用。
    // 与 GoBack 不同：不因框架未激活而短路（退出态下 home 可重新拉起主菜单）。
    void GoHome();
    void PostKey(const KeyEvent& key);
    void PostRedraw();
    void PostCommand(const UiCommand& command);
    // 投递任意 UI 线程任务（工单 05 扩展）：executor 保证稍后在 UI 线程 +
    // 持显示锁时执行（真机 Application::Schedule；模拟器主循环 drain）。
    // 与 PostKey/PostRedraw 不同：**不**因框架未激活而短路（控制面命令如
    // `menuview` 需要在菜单未显示时也能预刷新）。绝不内联执行。
    void PostTask(std::function<void()> task);

    // ===== 执行侧（UI 线程 + 已持显示锁） =====
    void ExecuteCommand(const UiCommand& command);
    void ExecuteNavigate(const std::string& page_id);
    void ExecuteBack();
    // 执行回主菜单（工单 30）：清空返回栈 → 激活 kHomePageId（不压栈）。
    // 栈清理策略（决策记录见工单 30 Comments）：主菜单是根页面，home 即"重置到
    // 根"——历史全部丢弃，之后 GoBack = 空栈退出框架（宿主回调兜底回主菜单），
    // 行为确定、不翻出跨根残留。已在主菜单时 Activate 幂等 = 无操作。
    void ExecuteHome();
    void ExecuteKey(const KeyEvent& key);
    void ExecuteRedraw();

    // ===== 宿主壳集成 =====
    // 页面 Build() 的父容器（真机 = 宿主建的全屏透明容器；模拟器 = 自建 screen）。
    // 必须在任何激活发生前设置，否则 ExecuteNavigate 拒绝激活并记日志。
    void SetParent(lv_obj_t* parent) { parent_ = parent; }
    // 当前页变化时在 UI 线程回调（退出框架时回调 nullptr）。
    // 宿主壳靠它切换 legacy 页面可见性 / 状态栏归属。
    void SetOnCurrentPageChanged(std::function<void(Page* current)> callback) {
        on_current_changed_ = std::move(callback);
    }
    // 全局兜底"BOOT 双击=开始/停止 AI 对话"用的音频服务（工单 04）。
    // 宿主壳注入：真机 = DeviceAudio()，模拟器 = MockAudio。
    // nullptr 时双击兜底安全无操作（长按兜底=回主菜单 不依赖音频，仍生效）。
    void SetFallbackAudio(AudioControl* audio) { fallback_audio_ = audio; }

    // 按键视觉反馈观察者（工单 54）：宿主壳注入 KeyFeedbackOverlay。
    // ExecuteKey 在页面分发**前**通知（观察者拿到的是动作执行前的当前页语境；
    // 文字牌语义词在通知瞬间从 KeySemanticsBoard 按当前页 id 取定）。
    void SetKeyObserver(KeyObserver* observer) { key_observer_ = observer; }

    // 框架级模态确认拦截器（工单 72）：弹窗打开期间在页面 OnKey 与全局兜底
    // 之前拦截全部按键；1Hz ExecuteRedraw 驱动超时倒计时。未注入时行为不变。
    void SetModalInterceptor(ModalInterceptor* interceptor) {
        modal_interceptor_ = interceptor;
    }

    // 对话流自动导航（工单 06）：注入 ChatFeed 后，ExecuteRedraw 的每次 tick
    // 会驱动 ChatFlowPolicy——对话激活且不在对话页 → 自动 NavigateTo(chat_page_id)
    //（压返回栈）；对话结束宽限期满 → 自动 GoBack 回拉起前页面。
    // 覆盖两条触发路径：BOOT 双击兜底 ToggleChat 与唤醒词（同一状态源）。
    // 不注入（nullptr）= 行为与工单 05 前完全一致（零回归）。
    // chat_page_id 默认 "chat"（框架测试 FakePage 口径；真机/sim 注入 home）。
    // sticky_chat_page（工单 43）：对话页 = 主页（常驻根页）时置 true——
    // 对话结束不跳页（kExitChat 被抑制），页面自身做两态过渡（清文字/
    // 头像缩小/时钟带展开）；从其它页自动进入对话页的语义保持不变。
    void SetChatFlow(ChatFeed* chat_feed, const char* chat_page_id = "chat",
                     bool sticky_chat_page = false);

    // ===== 状态查询 =====
    const char* GetCurrentPageId() override;  // 任意线程（原子读）；无页面返回 ""
    Page* current_page() const { return current_page_.load(); }
    bool HasActivePage() const { return current_page_.load() != nullptr; }
    size_t back_depth() const { return back_stack_.size(); }  // 仅 UI 线程读
    // 常驻页面数（已 Build 未 Destroy，LRU 缓存当前占用）。仅 UI 线程读。
    size_t resident_count() const { return resident_pages_.size(); }

    // 返回栈深度上限（防内存缓慢增长；溢出时丢弃最老记录）
    static constexpr size_t kMaxBackDepth = 8;

    // 主菜单页 id（工单 30）：GoHome/BOOT 长按全局兜底的直达目标。
    // = MenuPage::kPageId（§2.7 槽位注册契约）；框架不依赖 apps 头文件，
    // 此处以常量约定，注册表无该 id 时 ExecuteHome 安全无操作（记 error 日志）。
    static constexpr const char* kHomePageId = "menu";

    // 常驻内存预算（工单 23）：同时驻留（已 Build 未 Destroy）的页面数上限。
    // =1：离页即销毁、重进重建（destroy-before-build，峰值内存 = 单页对象树），
    // 退出框架时全部销毁——保证"任意页面切换 + WiFi TLS 重连"叠加窗口
    // minimal internal SRAM ≥ 20KB（工单 19 安全线；实测数据见工单 23 Comments）。
    // P2 页面增多若预算宽裕可上调（LRU 驱逐顺序已就位），上调前必须真机复测。
    static constexpr size_t kMaxResidentPages = 1;

private:
    void Activate(Page* target, bool push_current_to_back_stack);
    void EnsureBuilt(Page* page);
    // 常驻预算执行（工单 23，UI 线程）：为即将激活的 incoming 腾出预算——
    // 从 LRU 端（最久未用）起销毁页面直到 resident < kMaxResidentPages；
    // incoming 自身与 Destroy() 返回 false（不支持销毁）的页面跳过。
    void EvictForIncoming(Page* incoming);
    // 销毁单页并移出常驻集；返回 false = 页面不支持销毁（保持驻留）。
    bool EvictPage(Page* page);
    // 退出框架：销毁全部可销毁驻留页（内存回 legacy 水位）。
    void EvictAllResident();
    void PushBack(const std::string& page_id);
    // 页面未消费按键的全局兜底语义（spec 修订终稿，工单 30，任意页面可用）：
    // BOOT 长按=回主菜单（直达 kHomePageId 并清栈；已在主菜单则无操作）；
    // BOOT 双击=开始/停止 AI 对话。UI 线程执行。
    void ApplyGlobalFallback(const KeyEvent& key);

    PageRegistry& registry_;
    Executor executor_;
    LogSink* log_ = nullptr;
    lv_obj_t* parent_ = nullptr;  // 仅 UI 线程访问
    std::function<void(Page* current)> on_current_changed_;
    AudioControl* fallback_audio_ = nullptr;  // 仅 UI 线程访问（工单 04 全局兜底）
    KeyObserver* key_observer_ = nullptr;     // 仅 UI 线程访问（工单 54 按键视觉反馈）
    ModalInterceptor* modal_interceptor_ = nullptr;  // 仅 UI 线程访问（工单 72 确认浮框）
    ChatFeed* chat_feed_ = nullptr;           // 仅 UI 线程访问（工单 06 对话流）
    ChatFlowPolicy chat_flow_;                // 仅 UI 线程访问
    std::string chat_page_id_ = "chat";       // 47 R3：旧 chat 页拆除后仅测试口径

    std::atomic<Page*> current_page_{nullptr};  // 唯一跨线程状态（指针原子读写）
    std::vector<std::string> back_stack_;       // 仅 UI 线程访问
    // 常驻页集合（工单 23）：LRU 序，front=最久未用、back=最近激活；
    // 仅 UI 线程访问。驱逐策略见 kMaxResidentPages / EvictForIncoming。
    std::vector<Page*> resident_pages_;
};

}  // namespace rlcd_ui

#endif  // RLCD_UI_FRAMEWORK_UI_ROUTER_H
