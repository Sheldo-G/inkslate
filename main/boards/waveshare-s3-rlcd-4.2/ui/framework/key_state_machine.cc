#include "ui/framework/key_state_machine.h"

namespace rlcd_ui {

void KeyStateMachine::OnRawPressDown(uint32_t now_ms) {
    Emit(KeyAction::kPressDown, now_ms);

    if (phase_ == Phase::kPendingShort &&
        now_ms - release_at_ < config_.double_click_window_ms) {
        // 双击窗口内第二击按下：立即成立双击，终结该序列
        Emit(KeyAction::kDoubleClick, now_ms);
        phase_ = Phase::kDoubleClickDone;
        long_fired_ = true;  // 第二击不再参与长按/短按判定
        down_at_ = now_ms;
        return;
    }

    // PendingShort 但已超窗（Tick 尚未跑到）：补发第一击短按，再开新序列
    if (phase_ == Phase::kPendingShort) {
        Emit(KeyAction::kShortPress, release_at_ + config_.double_click_window_ms);
    }
    phase_ = Phase::kDown;
    down_at_ = now_ms;
    long_fired_ = false;
}

void KeyStateMachine::OnRawRelease(uint32_t now_ms) {
    Emit(KeyAction::kRelease, now_ms);

    switch (phase_) {
        case Phase::kDown:
            if (long_fired_) {
                // 长按过：松手不补短按
                phase_ = Phase::kIdle;
            } else {
                // 未长按：进入短按待判定（等双击窗口）
                phase_ = Phase::kPendingShort;
                release_at_ = now_ms;
            }
            break;
        case Phase::kDoubleClickDone:
            phase_ = Phase::kIdle;  // 双击序列的第二击松手：回归空闲
            break;
        default:
            phase_ = Phase::kIdle;
            break;
    }
}

void KeyStateMachine::Tick(uint32_t now_ms) {
    switch (phase_) {
        case Phase::kDown:
            if (!long_fired_ && now_ms - down_at_ >= config_.long_press_ms) {
                long_fired_ = true;
                Emit(KeyAction::kLongPress, now_ms);
            }
            break;
        case Phase::kPendingShort:
            if (now_ms - release_at_ >= config_.double_click_window_ms) {
                phase_ = Phase::kIdle;
                Emit(KeyAction::kShortPress, now_ms);
            }
            break;
        default:
            break;
    }
}

bool KeyStateMachine::CancelPendingHold(uint32_t now_ms) {
    // 工单 63：触摸滑动识别收回。仅"按住中且长按未触发"可取消——补发原始
    // kRelease 透传（与物理抬指同款原始事件对，覆盖层回弹/节奏组件不缺帧），
    // 语义事件零产出（不进 PendingShort = 无 400ms 后的假短按）。
    if (phase_ != Phase::kDown || long_fired_) {
        return false;
    }
    Emit(KeyAction::kRelease, now_ms);
    phase_ = Phase::kIdle;
    down_at_ = 0;
    return true;
}

void KeyStateMachine::Emit(KeyAction action, uint32_t timestamp_ms) {
    KeyEvent event;
    event.key = key_;
    event.action = action;
    event.timestamp_ms = timestamp_ms;
    callback_(event);
}

}  // namespace rlcd_ui
