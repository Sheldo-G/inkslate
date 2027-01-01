// 手势→键语义映射模型实现（工单 63）。映射表/误触硬性质/吞咽规则见头注释。
#include "ui/framework/touch_gesture_model.h"

namespace rlcd_ui {

TouchGestureModel::Event TouchGestureModel::Feed(const TouchSample& s) {
    switch (phase_) {
        case Phase::kIdle:
            if (s.down) {
                phase_ = Phase::kTracking;
                down_t_ = s.t_ms;
                down_x_ = s.x;
                down_y_ = s.y;
                return Event::kUserPressDown;
            }
            return Event::kNone;  // 空闲期抬起帧：忽略（防驱动上电毛刺）

        case Phase::kTracking: {
            if (!s.down) {
                phase_ = Phase::kIdle;
                return Event::kUserRelease;  // tap/hold 结束 → 状态机判短/长/双
            }
            // 滑动识别窗内判定（uint32 差值回绕安全，t54 同款口径）
            if (s.t_ms - down_t_ <= config_.swipe_max_ms) {
                const int32_t dx = s.x - down_x_;
                const int32_t dy = s.y - down_y_;
                const int32_t adx = (dx < 0) ? -dx : dx;
                const int32_t ady = (dy < 0) ? -dy : dy;
                if (adx >= config_.swipe_move_px && adx >= 2 * ady) {
                    phase_ = Phase::kSwallow;
                    return (dx < 0) ? Event::kSwipeLeftBoot : Event::kSwipeRightUser;
                }
            }
            return Event::kNone;  // 窗内未达阈值 / 超窗移动（归 hold）：继续跟踪
        }

        case Phase::kSwallow:
            if (!s.down) {
                phase_ = Phase::kIdle;  // 滑动序列以抬起终结；无任何补发事件
            }
            return Event::kNone;
    }
    return Event::kNone;
}

void DispatchTouchEvent(TouchGestureModel::Event event, KeyStateMachine& user_sm,
                        uint32_t now_ms, const std::function<void(Key)>& direct_post) {
    using Event = TouchGestureModel::Event;
    switch (event) {
        case Event::kUserPressDown:
            user_sm.OnRawPressDown(now_ms);
            break;
        case Event::kUserRelease:
            user_sm.OnRawRelease(now_ms);
            break;
        case Event::kSwipeLeftBoot:
        case Event::kSwipeRightUser:
            if (user_sm.CancelPendingHold(now_ms)) {
                // 收回成功（正常滑动）：语义直发，不经状态机——导航滑动永不
                // 并入双击、不产生长按（误触硬性质 1/2）
                direct_post((event == Event::kSwipeLeftBoot) ? Key::kBoot : Key::kUser);
            } else {
                // 序列已被双击/长按消费（tap 后窗内再触 = 第二击成立双击）：
                // 补原始抬起归位空闲，滑动语义放弃（裁决：不叠加第二语义）
                user_sm.OnRawRelease(now_ms);
            }
            break;
        case Event::kNone:
            break;
    }
}

}  // namespace rlcd_ui
