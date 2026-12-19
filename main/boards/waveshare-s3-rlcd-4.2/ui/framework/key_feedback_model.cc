#include "ui/framework/key_feedback_model.h"

#include <math.h>

namespace rlcd_ui {
namespace {

// uint32 回绕安全的"now 是否在 [start, start+span) 内"
bool WithinSpan(uint32_t now, uint32_t start, uint32_t span) {
    return (now - start) < span;
}

float EaseOutCubic(float p) {
    const float inv = 1.0f - p;
    return 1.0f - inv * inv * inv;
}

// 双击双脉冲叠加深度（px）：u∈[0,1) 内两枚高斯脉冲（先强后弱），
// 300ms 走完——凸起在第二击按压基础上"连点两下"的视觉语言（票面 Part 3）。
int PulseExtraPx(float u) {
    const float d1 = (u - 0.18f) / 0.14f;
    const float d2 = (u - 0.55f) / 0.14f;
    const float v = 3.0f * expf(-d1 * d1) + 2.0f * expf(-d2 * d2);
    return static_cast<int>(v + 0.5f);
}

constexpr float kPi = 3.14159265358979f;

}  // namespace

KeyFeedbackModel::Side& KeyFeedbackModel::SideOf(Key key, Side* pair) {
    return pair[key == Key::kBoot ? 0 : 1];
}

const KeyFeedbackModel::Side& KeyFeedbackModel::SideOf(Key key, const Side* pair) {
    return pair[key == Key::kBoot ? 0 : 1];
}

void KeyFeedbackModel::OnKey(const KeyEvent& ev) {
    Side& s = SideOf(ev.key, sides_);
    const uint32_t ts = ev.timestamp_ms;
    switch (ev.action) {
        case KeyAction::kPressDown:
            // 新按压：清上一轮残留（回弹/文字牌），凸起立即冒头（hookby idleSide 同款）
            s = Side{};
            s.held = true;
            s.press_at = ts;
            break;
        case KeyAction::kRelease:
            if (s.held) {
                s.depth_at_release = DepthAt(s, ev.key, ts, nullptr);  // 回弹起点=松手实际深度
                s.held = false;
                s.release_at = ts;
            }
            break;
        case KeyAction::kLongPress:
            // 阈值瞬间：长按动作已由状态机同瞬发出执行（票面 Part 2 审计结论），
            // 文字牌同瞬浮出，悬停 kPlateMs 自动消失
            s.long_fired = true;
            s.long_at = ts;
            s.plate_source = PlateSource::kLong;
            s.plate_until = ts + kPlateMs;
            break;
        case KeyAction::kDoubleClick:
            // 双击成立（第二击按下瞬间）：双脉冲 + 反馈牌；状态机已抑制第二击
            // 长按（long_fired 置位），本模型不可能再收到该按压的 kLongPress
            s.dbl_fired = true;
            s.dbl_at = ts;
            s.plate_source = PlateSource::kDouble;
            s.plate_until = ts + kPlateMs;
            break;
        case KeyAction::kShortPress:
        default:
            break;  // 短按无独立视觉（凸起/牌由原始事件与双击/长按驱动完毕）
    }
}

int KeyFeedbackModel::DepthAt(const Side& s, Key key, uint32_t now_ms, bool* breathing) const {
    if (breathing != nullptr) {
        *breathing = false;
    }
    if (s.held) {
        const uint32_t long_ms = LongPressMs(key);
        const uint32_t held_ms = now_ms - s.press_at;
        int depth;
        if (s.long_fired) {
            // 顶点呼吸（可选档由渲染层决定是否消费 breathing 标志）：
            // 深度在 96%~100%·kDepthMaxPx 缓慢起伏（截断取整 → 7↔8px 交替，hookby 同款）
            if (breathing != nullptr) {
                *breathing = true;
            }
            const float b = 0.96f + 0.04f * sinf(2.0f * kPi *
                                                 static_cast<float>(now_ms - s.long_at) /
                                                 static_cast<float>(kBreathMs));
            depth = static_cast<int>(static_cast<float>(kDepthMaxPx) * b);
        } else {
            float p = static_cast<float>(held_ms) / static_cast<float>(long_ms);
            if (p > 1.0f) p = 1.0f;
            depth = kDepthMinPx +
                    static_cast<int>(EaseOutCubic(p) * (kDepthMaxPx - kDepthMinPx) + 0.5f);
        }
        if (s.dbl_fired && WithinSpan(now_ms, s.dbl_at, kPulseMs)) {
            const float u = static_cast<float>(now_ms - s.dbl_at) / static_cast<float>(kPulseMs);
            depth += PulseExtraPx(u);
        }
        return depth;
    }
    // 松手回弹：p(u)=exp(-3u)·cos(2πu)（回缩→过零消失→微回弹→归零）
    if (s.depth_at_release > 0 && WithinSpan(now_ms, s.release_at, kSpringMs)) {
        const float u = static_cast<float>(now_ms - s.release_at) / static_cast<float>(kSpringMs);
        float p = expf(-3.0f * u) * cosf(2.0f * kPi * u);
        if (p < 0.0f) p = 0.0f;
        return static_cast<int>(static_cast<float>(s.depth_at_release) * p + 0.5f);
    }
    return 0;
}

KeyFeedbackModel::SideState KeyFeedbackModel::State(Key key, uint32_t now_ms) const {
    const Side& s = SideOf(key, sides_);
    SideState st;
    st.held = s.held;
    st.depth = DepthAt(s, key, now_ms, &st.breathing);
    st.plate_source = s.plate_source;
    st.plate_until = s.plate_until;
    st.plate_visible = s.plate_source != PlateSource::kNone &&
                       static_cast<int32_t>(now_ms - s.plate_until) < 0;
    if (!st.plate_visible) {
        st.plate_source = PlateSource::kNone;
    }
    return st;
}

bool KeyFeedbackModel::Active(uint32_t now_ms) const {
    const SideState b = State(Key::kBoot, now_ms);
    const SideState k = State(Key::kUser, now_ms);
    return b.held || k.held || b.depth > 0 || k.depth > 0 || b.plate_visible || k.plate_visible;
}

void KeyFeedbackModel::Reset() {
    sides_[0] = Side{};
    sides_[1] = Side{};
}

}  // namespace rlcd_ui
