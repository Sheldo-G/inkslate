#ifndef RLCD_UI_APPS_KEY_FEEDBACK_OVERLAY_H
#define RLCD_UI_APPS_KEY_FEEDBACK_OVERLAY_H

#include <lvgl.h>

#include <cstdint>
#include <string>
#include <vector>

#include "ui/framework/app_context.h"
#include "ui/framework/key_feedback_model.h"
#include "ui/framework/key_semantics.h"
#include "ui/framework/ui_router.h"

namespace rlcd_ui {

// KeyFeedbackOverlay（工单 54，Round 2 固化终态）：按键视觉反馈框架组件
// （PageChrome 同层，apps 层）。
//
// 形态：屏幕顶部对应物理键位压出"凸起"（按下即现、松手弹簧回弹、长按顶点呼吸），
// 长按阈值瞬间凸起下方浮出**文字牌**（该页该键长按语义 word，与提示行同源 =
// KeySemanticsBoard），悬停 0.5s 自动消失；双击 = 凸起双脉冲 + 语义词牌。
// 行为时序全部在 framework/key_feedback_model（纯逻辑，宿主断言）；本组件只做
// 像素渲染 + 事件接线，**页面零代码**（页面只声明 KeySemantics，见 key_semantics.h）。
//
// 注入单点：UiRouter::SetKeyObserver——设备 Button / 模拟器键盘 / 串口 `key` 注入
// 三端同源（全部经 KeyStateMachine → PostKey → ExecuteKey → 本组件）。
//
// 层叠：Build(lv_screen_active()) 在宿主壳 ui_root **之后**建覆盖层容器——页面树
// 是 ui_root 的子级，本组件恒渲染在最上层（页面切换/重建/长按导航瞬间
// 文字牌浮在新页面之上 = hookby "松手留恋"同款收益）。
//
// 局部刷新纪律（票面约束）：凸起 = 400×kCanvasH 画布条（ARGB8888 二值 alpha，
// 1-bit 阈值管线安全）；文字牌 = 独立 label 对象。两者各自小脏区 invalidate，
// 绝不整屏刷；"变化才写"渲染缓存（深度/牌文本不变不制造脏区）。
//
// **Round 2 固化（用户 2026-12-19 模拟器实测验收通过）**：凸起 = 实心黑凸+白描边、
// 文字牌 = 白框黑字、双击 = 语义词牌+双脉冲、呼吸 = 开、**凸位 = K 左 B 右**
// （用户原话："模拟器测试后发现 key 和 boot 按钮的反馈位置反了，请对调一下这两个
// 按键反馈区的位置"）。R1 探索开关（形态三档/牌两档/双击两档/呼吸档/凸位交换 +
// 面板按钮 + sim 导出）已按 43 R4 纪律全部拆除——终态即唯一形态，不留测试钩子；
// 形态断言走渲染快照像素特征（sim render §22：白底栏黑凸体增益 / 黑底栏白描边增益）。
// 真机轮留意：凸位与物理键位对照复核注记保留（hookby 同板项目注释为其坐标系
// "K 左 B 右"，与用户实测裁决一致；PWR 电源锁存不可读，反馈只覆盖 BOOT/KEY）。
class KeyFeedbackOverlay : public KeyObserver {
public:
    // 几何常量（400×300 屏；Round 2 终态凸位 K 左 / B 右 = 用户模拟器实测裁决；
    // 2026-12-19 追加调优六轮终值：150/240 → +10 → 160/250 → −20 → 140/230 →
    // +45 → 185/275 → −10 → 175/265 → −5 → 170/260 → −5 → **165/255**
    // （用户第六轮模拟器实测指令：整体再左移 5））
    static constexpr int kCanvasW = 400;
    static constexpr int kCanvasH = 14;    // 凸起条带高（深度≤8 + 脉冲≤3 + 描边 2）
    static constexpr int kBumpW = 60;      // 形变底宽（hookby kKeyWDef 同款）
    static constexpr int kCenterUser = 165;  // KEY 凸中心（调优六轮终值，K 左）
    static constexpr int kCenterBoot = 255;  // BOOT 凸中心（调优六轮终值，B 右）
    static constexpr int kPlateY = 12;     // 文字牌顶（凸起顶点 8px 下方 4px 间隙）
    static constexpr int kPlatePadH = 6;   // 牌内边距（横）
    static constexpr int kPlateBorder = 2; // 牌边框
    static constexpr uint32_t kFrameMs = 33;  // 动画帧周期（hookby kFrameMs 同款）

    explicit KeyFeedbackOverlay(const AppContext& ctx) : ctx_(ctx) {}
    ~KeyFeedbackOverlay() override;

    // 建覆盖层（screen = lv_screen_active()，须在宿主 ui_root 之后调用一次）
    void Build(lv_obj_t* screen);

    // KeyObserver：UiRouter::ExecuteKey 单点注入（UI 线程 + 持锁）
    void OnKeyEvent(const KeyEvent& key) override;

    // 测试专用静息缝（**非探索开关**，无面板/sim 导出）：true 恢复反馈、false 时
    // 事件忽略 + 画布/文字牌清零——既有逐字节渲染基线（工单 54 前）在静息态跑，
    // §22 专段开启验证本组件（静息帧与开启空闲帧逐字节相等 = 全页无回归前提）。
    void SetEnabled(bool on);
    bool enabled() const { return enabled_; }

    // ===== 观测面（测试/验收：外部行为，不断言内部实现）=====
    bool plate_visible(Key key) const;             // 牌正在屏上（模型寿命 ∧ 有词 ∧ 已建）
    const std::string& plate_text(Key key) const;  // 当前牌词（大写；"" = 无）
    int last_depth(Key key) const;                 // 最近渲染的凸起深度 px（0 = 无）
    lv_obj_t* root() const { return root_; }
    const KeyFeedbackModel& model() const { return model_; }

private:
    static void TimerCb(lv_timer_t* timer);
    void Update(uint32_t now_ms);        // 模型推进 + 增量渲染（变化才写）
    void RenderCanvas(int depth_b, int depth_k);  // 双侧凸起 → ARGB8888 缓冲（纯像素）
    void DrawBump(int cx, int depth);    // 单侧凸起（固化形态：实心黑+白描边）
    void PutPx(int x, int y, uint32_t argb);
    void UpdatePlates(const KeyFeedbackModel::SideState& sb,
                      const KeyFeedbackModel::SideState& sk);
    int CenterFor(Key key) const;
    static int PlateIdx(Key key) { return key == Key::kBoot ? 0 : 1; }
    uint32_t NowMs() const;

    AppContext ctx_;
    KeyFeedbackModel model_;

    lv_obj_t* root_ = nullptr;
    lv_obj_t* canvas_ = nullptr;
    lv_obj_t* plates_[2] = {nullptr, nullptr};  // [0]=B [1]=K
    lv_timer_t* timer_ = nullptr;
    std::vector<uint8_t> canvas_buf_;           // ARGB8888（真机 ≥2048B 自动落 PSRAM）
    int canvas_stride_ = 0;

    bool enabled_ = true;

    // "变化才写"渲染缓存（1-bit 屏脏区纪律）
    std::string plate_text_[2];
    bool plate_shown_[2] = {false, false};
    int last_depth_[2] = {-1, -1};
};

}  // namespace rlcd_ui

#endif  // RLCD_UI_APPS_KEY_FEEDBACK_OVERLAY_H
