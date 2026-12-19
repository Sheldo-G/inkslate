#include "ui/framework/delete_rhythm.h"

namespace rlcd_ui {

bool DeleteRhythm::OnKey(const KeyEvent& key, uint32_t now_ms) {
    // 只有语义事件参与节奏；原始事件（按下/松开）透传给页面
    switch (key.action) {
        case KeyAction::kShortPress:
        case KeyAction::kLongPress:
        case KeyAction::kDoubleClick:
            break;
        default:
            return false;
    }

    const bool user_long = (key.key == Key::kUser && key.action == KeyAction::kLongPress);
    const bool boot_short = (key.key == Key::kBoot && key.action == KeyAction::kShortPress);

    if (state_ == State::kIdle) {
        // 空闲：仅"长按 KEY 且页面允许"进入待删
        if (user_long && (!can_enter || can_enter())) {
            state_ = State::kPending;
            pending_since_ = now_ms;
            if (on_enter_pending) {
                on_enter_pending();
            }
            return true;
        }
        return false;
    }

    // 待删态
    if (user_long) {
        // 再长按 KEY → 确认真删
        state_ = State::kIdle;
        if (on_confirm) {
            on_confirm();
        }
        return true;
    }
    if (boot_short) {
        // BOOT 短按 → 显式取消（消费，避免同一键又触发页面"下一项"）
        Cancel();
        return true;
    }
    // 其它语义键：取消并放行（页面继续处理导航/返回/对话等语义）
    Cancel();
    return false;
}

void DeleteRhythm::Tick(uint32_t now_ms) {
    if (state_ == State::kPending && now_ms - pending_since_ >= kTimeoutMs) {
        Cancel();
    }
}

bool DeleteRhythm::BlinkVisible(uint32_t now_ms) const {
    if (state_ != State::kPending) {
        return true;
    }
    return ((now_ms - pending_since_) / kBlinkHalfPeriodMs) % 2 == 0;
}

void DeleteRhythm::Reset() {
    state_ = State::kIdle;
    pending_since_ = 0;
}

void DeleteRhythm::Cancel() {
    state_ = State::kIdle;
    if (on_cancel) {
        on_cancel();
    }
}

}  // namespace rlcd_ui
