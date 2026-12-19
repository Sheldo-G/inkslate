#ifndef RLCD_UI_FRAMEWORK_DELETE_RHYTHM_H
#define RLCD_UI_FRAMEWORK_DELETE_RHYTHM_H

#include <cstdint>
#include <functional>

#include "ui/framework/key_event.h"
#include "ui/framework/key_semantics.h"

namespace rlcd_ui {

// 列表删除节奏（工单 04，spec 终稿"列表删除统一节奏"，全列表类 App 复用）：
//
//   长按 KEY → 进待删（选中行闪烁）→ 再长按 KEY → 确认真删
//   BOOT 短按 → 取消（消费该事件，不再走页面导航）
//   kTimeoutMs(4s) 无操作 → 自动取消
//   其它语义键 → 取消并放行（返回 false，页面/路由继续正常处理该键）
//   原始事件（按下/松开）→ 不影响节奏、永不消费
//
// 纯逻辑、无 LVGL/平台依赖：时间由调用方以 now_ms 传入（uint32 差值运算，回绕安全），
// Tick 驱动超时（页面在 OnRedraw 或更快的页内定时器里调用）。
// 闪烁是页面侧视觉：on_enter_pending/on_cancel 回调通知页面启停，
// BlinkVisible(now) 提供 250ms 半周期相位（页面以 >=2 倍频率刷新即可见闪烁）。
//
// 用法（列表页 OnKey，见 apps/list_demo_page.cc）：
//   if (rhythm_.OnKey(key, now)) return true;   // 节奏已消费
//   ... 页面自身语义（导航/选择）
// 进入待删的前提由页面经 can_enter 设定（如"列表非空且有选中行"）；
// 缺省（空回调）= 恒允许。
class DeleteRhythm {
public:
    // 待删态底部提示行统一文案（工单 43 R2 批注 1：待删引导只由底部 5×7
    // 提示行承载，行内状态行不重复节奏文案；页面待删态切到本常量、取消/
    // 确认后回切视图文案。空格风格 = 批注 2）。
    static constexpr const char* kPendingHint = "Hold K delete  B cancel  4s auto";
    // 待删态语义标签（工单 54 单一事实源）：页面待删态把本常量喂给
    // PageChrome::SetKeySemantics——提示行由 ComposeHintLine(kPendingSem) 拼装
    //（与 kPendingHint 逐字符相等，test_framework §27 golden 断言），长按 KEY
    // 文字牌同瞬显示 "DELETE"（=确认真删的语义，同源派生）。
    static constexpr KeySemantics kPendingSem{
        /*lead=*/nullptr, /*boot_long=*/nullptr, /*user_long=*/"delete",
        /*boot_double=*/nullptr, /*user_double=*/nullptr, /*tail=*/"B cancel  4s auto"};

    enum class State : uint8_t {
        kIdle,     // 未在删除节奏中
        kPending,  // 待删确认中（选中行闪烁）
    };

    static constexpr uint32_t kTimeoutMs = 4000;         // spec：4 秒自动取消
    static constexpr uint32_t kBlinkHalfPeriodMs = 250;  // 闪烁半周期（整周期 500ms）

    // 状态转移回调（页面绑定视觉/数据动作；均可为空）
    std::function<void()> on_enter_pending;  // 进入待删：页面开始闪烁选中行
    std::function<void()> on_cancel;         // 取消待删（BOOT 短按/超时/其它键）：页面停止闪烁
    std::function<void()> on_confirm;        // 再长按 KEY：页面执行真删
    std::function<bool()> can_enter;         // 是否允许进入待删（空 = 恒允许）

    // 喂入按键事件；返回 true = 已被删除节奏消费（页面不应再处理该事件）。
    bool OnKey(const KeyEvent& key, uint32_t now_ms);

    // 周期驱动：待删态检查 4s 超时（自动取消）。
    void Tick(uint32_t now_ms);

    // 闪烁相位：true=选中行可见，false=隐藏/反白。kIdle 恒 true。
    bool BlinkVisible(uint32_t now_ms) const;

    State state() const { return state_; }
    bool pending() const { return state_ == State::kPending; }

    // 强制回空闲，不触发任何回调（页面 OnLeave/销毁前用）。
    void Reset();

private:
    void Cancel();

    State state_ = State::kIdle;
    uint32_t pending_since_ = 0;
};

}  // namespace rlcd_ui

#endif  // RLCD_UI_FRAMEWORK_DELETE_RHYTHM_H
