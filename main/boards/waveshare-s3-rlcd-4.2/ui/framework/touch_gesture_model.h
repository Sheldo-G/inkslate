#ifndef RLCD_UI_FRAMEWORK_TOUCH_GESTURE_MODEL_H
#define RLCD_UI_FRAMEWORK_TOUCH_GESTURE_MODEL_H

#include <cstdint>
#include <functional>

#include "ui/framework/key_event.h"
#include "ui/framework/key_state_machine.h"

namespace rlcd_ui {

// 触摸样本（设备 = CST836U 轮询帧；模拟器 = 鼠标映射；宿主测试 = 合成序列。
// 三端同一份模型源码 = 手势语义单一事实源，零 fork）。
struct TouchSample {
    uint32_t t_ms = 0;  // 单调毫秒（与 KeyStateMachine now_ms 同时钟域，回绕安全）
    int32_t x = 0;      // 屏幕坐标 px（400×300 显示坐标系）
    int32_t y = 0;
    bool down = false;  // true = 接触帧；false = 抬起/无接触帧
};

// 手势→键语义映射模型（工单 63，用户裁决映射表——纯函数，宿主可测）：
//
//   触点按下        → kUserPressDown ：调用方转 PostRawKey(kUser, true)。
//                      凸起即时现（KeyFeedbackOverlay kPressDown 同源）、长按
//                      550ms 计时从真实按下时刻起 = 词牌同源触发。
//   抬起（非滑动）  → kUserRelease   ：调用方转 PostRawKey(kUser, false)。
//                      tap 短按 / 按住长按 / 连点双击**全部**由同源
//                      KeyStateMachine（550/400 既有参数）判定——本模型不
//                      重复实现任何时序参数（单一事实源零漂移）。
//   左滑识别        → kSwipeLeftBoot ：调用方经 DispatchTouchEvent（下方单一
//                      分发实现）执行：① KeyStateMachine(kUser).CancelPendingHold
//                      收回按下时已喂入的按住序列（补发原始 kRelease 透传，
//                      零语义残留）；② 语义直发 {kBoot, kShortPress}（BOOT 短按
//                      = 下一项/前进导航）。收回失败（该序列已被双击/长按消费
//                      ——tap 后 400ms 窗内再触即第二击成立双击的同源语义）→
//                      补原始抬起归位空闲、**滑动语义放弃**（裁决：双击已成立
//                      不叠加第二语义；矩阵断言钉死）。
//   右滑识别        → kSwipeRightUser：同款，语义直发 {kUser, kShortPress}
//                      （KEY 短按 = 上一项/后退导航）。
//
// 滑动语义**直发**（绕过状态机）的三条误触硬性质（矩阵断言覆盖）：
//   1. 导航滑动永不并入双击窗口（连续两次左滑 ≠ BOOT 双击，不误触 AI 对话）；
//   2. 滑动不产生长按（直发仅 kShortPress）；
//   3. 滑动不干扰键侧/tap 侧待判定短按（PendingShort 序列照常到期成熟）。
//
// 滑动判定（接触期内且 t-t0 ≤ swipe_max_ms）：|dx| ≥ swipe_move_px 且
// |dx| ≥ 2×|dy|（横向主导）。swipe_max_ms(500) < 长按阈值(550)：长按一旦
// 触发，该接触序列归长按所有，后续移动不再识别滑动（优先级清晰无重叠窗）。
// v1 不映射（吞咽落档）：竖滑/斜滑（横向不主导）、慢拖（超窗）、第二触点
//（单指模型：接触期内样本只跟踪首触点序列，多点由驱动侧取首点）。
class TouchGestureModel {
public:
    struct Config {
        int32_t swipe_move_px = 40;   // 滑动位移阈值（px）
        uint32_t swipe_max_ms = 500;  // 滑动识别窗（<550 长按阈值）
    };

    enum class Event : uint8_t {
        kNone = 0,
        kUserPressDown,   // → PostRawKey(kUser, true)
        kUserRelease,     // → PostRawKey(kUser, false)
        kSwipeLeftBoot,   // → CancelPendingHold(kUser) + 语义直发 {kBoot, kShortPress}
        kSwipeRightUser,  // → CancelPendingHold(kUser) + 语义直发 {kUser, kShortPress}
    };

    TouchGestureModel() = default;  // config_ 取 Config 默认值（40px / 500ms）
    explicit TouchGestureModel(const Config& config) : config_(config) {}

    // 喂入一个样本，返回至多一个事件（调用方按上方映射表转发）。
    // 空闲期抬起帧、滑动已识别后的接触帧、超窗移动帧均返回 kNone。
    Event Feed(const TouchSample& sample);

    // 观测：接触跟踪中（按下与抬起之间，含滑动吞咽期）
    bool tracking() const { return phase_ != Phase::kIdle; }
    // 观测：当前接触序列已被识别为滑动（抬起前后续帧全吞咽）
    bool swipe_latched() const { return phase_ == Phase::kSwallow; }

private:
    enum class Phase : uint8_t {
        kIdle,     // 无接触
        kTracking, // 接触跟踪中（tap/hold 候选；kUserPressDown 已发出）
        kSwallow,  // 滑动已识别（kSwipe* 已发出），等待抬起回 kIdle
    };

    Config config_{};
    Phase phase_ = Phase::kIdle;
    uint32_t down_t_ = 0;
    int32_t down_x_ = 0;
    int32_t down_y_ = 0;
};

// 分发契约单一实现（三端同款零 fork：设备 ui_host::PostTouchSample /
// 模拟器 SimApp::TouchSample / 宿主断言 harness 全部经本函数）：
// 把模型事件喂 kUser 同源状态机或语义直发。direct_post = 滑动语义直发 sink
//（设备 = OnSemanticKey 投递、sim = router PostKey、测试 = 采集器）；
// 时间戳 now_ms 与状态机同时钟域。滑动分支的双态契约（收回成功直发 /
// 失败补抬起放弃）见 TouchGestureModel 头注释——只此一份实现，杜绝三端漂移。
void DispatchTouchEvent(TouchGestureModel::Event event, KeyStateMachine& user_sm,
                        uint32_t now_ms, const std::function<void(Key)>& direct_post);

// 触摸轮询自适应退避与空闲零投递策略（v1.5 缺陷 #1，设备/宿主同源）：
// - CONFIG_FREERTOS_HZ=100（10ms/tick）下，原 15ms 截断为 1 tick = 100Hz 轮询，
//   叠合 CST836U 每帧 8 次 I2C 与空闲帧无条件 PostTouchSample，占满共享 I2C0 并
//   饿死 Core 0 音频/网络任务，导致小智对话卡顿与回声。
// - 空闲态 50ms（5 ticks = 20Hz）+ 接触态 20ms（2 ticks = 50Hz，覆盖快速滑动）；
// - 连续空闲帧（!down && !was_down）不投递 UI 执行器，仅按下/按住/抬起沿投递。
struct TouchPollPolicy {
    static constexpr int kIdlePollPeriodMs = 50;
    static constexpr int kActivePollPeriodMs = 20;

    static constexpr int NextPollPeriodMs(bool down) {
        return down ? kActivePollPeriodMs : kIdlePollPeriodMs;
    }

    static constexpr bool ShouldDispatchSample(bool down, bool was_down) {
        return down || was_down;
    }
};

}  // namespace rlcd_ui

#endif  // RLCD_UI_FRAMEWORK_TOUCH_GESTURE_MODEL_H
