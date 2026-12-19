#ifndef RLCD_UI_FRAMEWORK_KEY_FEEDBACK_MODEL_H
#define RLCD_UI_FRAMEWORK_KEY_FEEDBACK_MODEL_H

#include <cstdint>

#include "ui/framework/key_event.h"

namespace rlcd_ui {

// 按键视觉反馈模型（工单 54，纯逻辑、宿主可测）：把按键事件流转换为
// "顶部凸起 + 文字牌"的逐帧视觉状态。渲染由 apps/key_feedback_overlay 消费，
// 事件由 UiRouter::ExecuteKey 单点注入（设备 Button / 模拟器键盘 / 串口 key 注入
// 三端同源——全部经 KeyStateMachine → PostKey → ExecuteKey observer）。
//
// 时序契约（票面 Part 1/2/3；行为参数参照 hookby key_feedback.cpp 自写实现）：
// - kPressDown：凸起**立即**出现（深度 kDepthMinPx），按住期间按 easeOutCubic
//   在长按阈值时长内渐进压到 kDepthMaxPx（按下即有视觉确认，缓解"短按等双击
//   窗口"的感知延迟——票面 Part 3 顺带收益）；
// - kLongPress（KeyStateMachine 在阈值瞬间发出，动作同瞬执行）：文字牌同瞬浮出，
//   悬停 kPlateMs(500ms) 自动消失（松手与否不影响牌寿命）；按住顶点可选"呼吸"
//   （深度在 96%~100% 以 kBreathMs 周期缓慢起伏）；
// - kRelease：弹簧回弹 p(u)=exp(-3u)·cos(2πu)，kSpringMs(150ms) 内"回缩→过零→
//   微回弹→归零"；起点深度 = 松手瞬间实际深度（短按轻点不从最大深度弹跳）；
// - kDoubleClick（第二击按下瞬间发出）：凸起双脉冲（kPulseMs 内衰减振荡叠加在
//   第二击按压深度上）+ 文字牌（语义词或通用 "2x"，渲染层决定）kPlateMs 消失；
//   第二击长按被状态机抑制（long_fired 置位），本模型同瞬清长按牌源——
//   双击第二击**绝不**出长按牌（票面 Part 2 抑制边界）；
// - kPressDown 再次按下：清掉上一轮残留（回弹/文字牌），从新按压开始；
// - kShortPress：无视觉事件（凸起/牌已由原始事件驱动完毕）。
//
// 长按后短按抑制由 KeyStateMachine 保证（long_fired 松手不补短按），本模型
// 不重复判定；宿主断言覆盖两者边界（test_framework §26）。
class KeyFeedbackModel {
public:
    // 几何/时序常量（渲染层与模型共享；hookby 同款参数带，票面阈值不动）
    static constexpr int kDepthMinPx = 2;    // 刚按下轮廓冒头深度
    static constexpr int kDepthMaxPx = 8;    // 长按顶点最大深度
    static constexpr uint32_t kPlateMs = 500;    // 文字牌悬停时长（票面 0.5s）
    static constexpr uint32_t kSpringMs = 150;   // 松手回弹总时长（含过冲）
    static constexpr uint32_t kBreathMs = 900;   // 顶点呼吸周期
    static constexpr uint32_t kPulseMs = 300;    // 双击双脉冲时长
    // 与 KeyStateMachine 同源阈值（2026-12-19 用户调优两轮终值：双键统一 550ms；
    // easeOutCubic 下压动画周期 = 阈值时长，必须与 ui_host/sim_app Config 同步）
    static constexpr uint32_t kBootLongMs = 550;
    static constexpr uint32_t kUserLongMs = 550;

    enum class PlateSource : uint8_t {
        kNone = 0,
        kLong,    // 长按语义词牌
        kDouble,  // 双击反馈牌（语义词或 "2x"，渲染层决定）
    };

    // 单键视觉状态快照（渲染层每帧查询；纯函数 of 内部状态 + now）
    struct SideState {
        bool held = false;           // 物理按住中
        int depth = 0;               // 当前凸起深度 px（0 = 无凸起）
        bool breathing = false;      // 长按顶点呼吸中（渲染层可选档消费）
        bool plate_visible = false;  // 文字牌悬停中
        PlateSource plate_source = PlateSource::kNone;
        uint32_t plate_until = 0;    // 牌消失时刻（观测面/断言用）
    };

    // 喂入按键事件（原始 + 语义全部喂；时间戳取事件自带 timestamp_ms）
    void OnKey(const KeyEvent& ev);

    // 查询单键当前视觉状态（now_ms = 宿主单调钟；uint32 差值运算回绕安全）
    SideState State(Key key, uint32_t now_ms) const;

    // 是否有进行中的视觉（凸起/回弹/牌/按住）——渲染层按需驱动帧定时器
    bool Active(uint32_t now_ms) const;

    // 全部复位（宿主 teardown / 测试隔离）
    void Reset();

    // 长按阈值（与 ui_host/sim_app 的 KeyStateMachine::Config 同源常量）
    static uint32_t LongPressMs(Key key) {
        return key == Key::kBoot ? kBootLongMs : kUserLongMs;
    }

private:
    struct Side {
        bool held = false;
        bool long_fired = false;         // 本次按住已出长按（阈值执行瞬间置位）
        bool dbl_fired = false;          // 本次按住是双击第二击（脉冲叠加）
        uint32_t press_at = 0;           // 当前按压按下时刻
        uint32_t long_at = 0;            // 长按阈值到达时刻（牌起点/呼吸相位锚）
        uint32_t dbl_at = 0;             // 双击成立时刻（脉冲相位锚）
        uint32_t release_at = 0;         // 最近一次松手时刻（回弹相位锚）
        int depth_at_release = 0;        // 松手瞬间深度（回弹起点，轻点不弹跳）
        PlateSource plate_source = PlateSource::kNone;
        uint32_t plate_until = 0;        // 牌寿命截止（0 = 无牌）
    };

    // 单键深度纯函数（held/回弹/脉冲/呼吸合成；0 = 无凸起）
    int DepthAt(const Side& s, Key key, uint32_t now_ms, bool* breathing) const;
    static Side& SideOf(Key key, Side* pair);
    static const Side& SideOf(Key key, const Side* pair);

    Side sides_[2] = {};  // [0]=BOOT [1]=KEY
};

}  // namespace rlcd_ui

#endif  // RLCD_UI_FRAMEWORK_KEY_FEEDBACK_MODEL_H
