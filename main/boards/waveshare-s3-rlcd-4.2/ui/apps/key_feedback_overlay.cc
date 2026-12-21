// KeyFeedbackOverlay 实现（工单 54，Round 2 固化终态）。组件契约见头注释。
//
// 凸起像素算法自写（行为参数参照 hookby key_feedback.cpp：抛物线剖面
// d(x)=D·(1-t²)、Bayer 4×4 有序抖动做 1-bit 半像素过渡、easeOutCubic 按压渐进、
// exp(-3u)·cos(2πu) 弹簧回弹——GPL-3.0 项目零代码搬运，公式/常量为通用图形学
// 手法，实现与双色描边对比度方案为本仓自研）。
//
// 固化形态（用户 2026-12-19 选定）：实心黑凸 + 白描边线。对比度原理：屏幕顶部
// 底色随页面而变——PageChrome 反色栏 = 白底黑字（settings/weather/…），主菜单
// 状态栏 = 黑底白字，主页顶缘 = 黑底；黑凸体在白底栏上自辨、白描边线在黑底栏上
// 勾出拱形轮廓，一份渲染两种底色通吃（无需查询页面底色）。
#include "ui/apps/key_feedback_overlay.h"

#include <math.h>

#include <algorithm>

LV_FONT_DECLARE(font_uni16_global);  // 工单 47 B1：统一全局 Unifont 资产

namespace rlcd_ui {
namespace {

// ARGB8888 像素常量（二值 alpha：0x00 全透 / 0xFF 全遮——1-bit 阈值管线安全，
// 中间 alpha 混合灰经 RGB565<0x7FFF 阈值化不可控，禁用）
constexpr uint32_t kPxTransparent = 0x00000000;
constexpr uint32_t kPxBlack = 0xFF000000;
constexpr uint32_t kPxWhite = 0xFFFFFFFF;

// Bayer 4×4 有序抖动矩阵（标准数学常量；覆盖率 c∈(0,1) → 16 级门限）
constexpr uint8_t kBayer4[4][4] = {
    {0, 8, 2, 10},
    {12, 4, 14, 6},
    {3, 11, 1, 9},
    {15, 7, 13, 5},
};

}  // namespace

KeyFeedbackOverlay::~KeyFeedbackOverlay() {
    if (timer_ != nullptr) {
        lv_timer_delete(timer_);
        timer_ = nullptr;
    }
    if (root_ != nullptr) {
        lv_obj_delete(root_);  // 级联销毁 canvas/plates
        root_ = nullptr;
        canvas_ = nullptr;
        plates_[0] = plates_[1] = nullptr;
    }
}

void KeyFeedbackOverlay::Build(lv_obj_t* screen) {
    if (screen == nullptr || root_ != nullptr) {
        return;
    }
    // 覆盖层容器：顶部条带（凸起画布 + 文字牌），透明零边距，不响应输入
    root_ = lv_obj_create(screen);
    lv_obj_set_size(root_, kCanvasW, kPlateY + 30);
    lv_obj_set_pos(root_, 0, 0);
    lv_obj_set_style_bg_opa(root_, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(root_, 0, 0);
    lv_obj_set_style_pad_all(root_, 0, 0);
    lv_obj_set_style_radius(root_, 0, 0);
    lv_obj_remove_flag(root_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(root_, LV_OBJ_FLAG_CLICKABLE);

    // 凸起画布：ARGB8888（逐像素 alpha，只用二值），真机大块自动落 PSRAM
    canvas_ = lv_canvas_create(root_);
    canvas_stride_ = static_cast<int>(
        lv_draw_buf_width_to_stride(kCanvasW, LV_COLOR_FORMAT_ARGB8888));
    canvas_buf_.assign(static_cast<size_t>(canvas_stride_) * kCanvasH, 0);
    lv_canvas_set_buffer(canvas_, canvas_buf_.data(), kCanvasW, kCanvasH,
                         LV_COLOR_FORMAT_ARGB8888);
    lv_obj_set_pos(canvas_, 0, 0);

    // 文字牌 ×2（B/K 各一，固化白框黑字款）：Unifont font_wc_uni16
    //（8×16 1bpp 逐像素精确），白底黑字黑框（票面"白色框中单词"终选）
    for (int i = 0; i < 2; ++i) {
        lv_obj_t* plate = lv_label_create(root_);
        lv_obj_set_style_text_font(plate, &font_uni16_global, 0);
        lv_obj_set_style_pad_hor(plate, kPlatePadH, 0);
        lv_obj_set_style_pad_ver(plate, 2, 0);
        lv_obj_set_style_radius(plate, 3, 0);
        lv_obj_set_style_bg_color(plate, lv_color_white(), 0);
        lv_obj_set_style_bg_opa(plate, LV_OPA_COVER, 0);
        lv_obj_set_style_border_color(plate, lv_color_black(), 0);
        lv_obj_set_style_border_width(plate, kPlateBorder, 0);
        lv_obj_set_style_text_color(plate, lv_color_black(), 0);
        lv_label_set_long_mode(plate, LV_LABEL_LONG_CLIP);
        lv_label_set_text(plate, "");
        lv_obj_add_flag(plate, LV_OBJ_FLAG_HIDDEN);
        plates_[i] = plate;
    }

    // 帧定时器（33ms，hookby kFrameMs 同款）：按需运转——静息暂停，
    // 按键事件唤醒（对位真机 KeyStateMachine Tick 定时器零唤醒纪律）
    timer_ = lv_timer_create(&KeyFeedbackOverlay::TimerCb, kFrameMs, this);
    lv_timer_pause(timer_);
}

uint32_t KeyFeedbackOverlay::NowMs() const {
    return ctx_.clock != nullptr ? ctx_.clock->Millis() : 0;
}

int KeyFeedbackOverlay::CenterFor(Key key) const {
    // Round 2 终态凸位（用户模拟器实测裁决 2026-12-19）：K 左 / B 右
    return key == Key::kBoot ? kCenterBoot : kCenterUser;
}

void KeyFeedbackOverlay::OnKeyEvent(const KeyEvent& key) {
    if (!enabled_) {
        return;  // 静息态：事件忽略（渲染基线断言用，见 SetEnabled 头注释）
    }
    // 文字牌取词必须在**页面分发前**（observer 先于 OnKey 执行）：长按动作
    // 可能立即导航（KEY 长按=进入等），当前页 id 与语义在事件瞬间取定。
    // 语义词牌档（终选 D2）：未声明的动作不出牌——牌与行为永不不符。
    if (key.action == KeyAction::kLongPress || key.action == KeyAction::kDoubleClick) {
        KeySemantics sem;
        const char* page_id = ctx_.nav != nullptr ? ctx_.nav->GetCurrentPageId() : "";
        KeySemanticsBoard::Instance().Get(page_id, &sem);
        plate_text_[PlateIdx(key.key)] = PlateWordFor(sem, key.key, key.action);
    }
    model_.OnKey(key);
    if (root_ != nullptr) {
        if (timer_ != nullptr) {
            lv_timer_resume(timer_);
        }
        Update(NowMs());  // 同帧呈现（按下即出现，不等下一个定时器周期）
    }
}

void KeyFeedbackOverlay::TimerCb(lv_timer_t* timer) {
    KeyFeedbackOverlay* self = static_cast<KeyFeedbackOverlay*>(lv_timer_get_user_data(timer));
    const uint32_t now = self->NowMs();
    self->Update(now);
    if (!self->model_.Active(now)) {
        lv_timer_pause(timer);  // 静息：回弹/文字牌全部走完，零唤醒直到下次按键
    }
}

void KeyFeedbackOverlay::Update(uint32_t now_ms) {
    if (root_ == nullptr) {
        return;
    }
    const KeyFeedbackModel::SideState sb = model_.State(Key::kBoot, now_ms);
    const KeyFeedbackModel::SideState sk = model_.State(Key::kUser, now_ms);

    // 凸起画布：深度变化才重绘（小脏区 invalidate，变化才写）
    if (sb.depth != last_depth_[0] || sk.depth != last_depth_[1]) {
        last_depth_[0] = sb.depth;
        last_depth_[1] = sk.depth;
        RenderCanvas(sb.depth, sk.depth);
    }

    UpdatePlates(sb, sk);
}

void KeyFeedbackOverlay::RenderCanvas(int depth_b, int depth_k) {
    std::fill(canvas_buf_.begin(), canvas_buf_.end(), static_cast<uint8_t>(0));
    DrawBump(kCenterBoot, depth_b);
    DrawBump(kCenterUser, depth_k);
    lv_obj_invalidate(canvas_);
}

void KeyFeedbackOverlay::PutPx(int x, int y, uint32_t argb) {
    if (x < 0 || x >= kCanvasW || y < 0 || y >= kCanvasH) {
        return;
    }
    uint8_t* p = canvas_buf_.data() + static_cast<size_t>(y) * canvas_stride_ + x * 4;
    p[0] = static_cast<uint8_t>(argb);          // B
    p[1] = static_cast<uint8_t>(argb >> 8);     // G
    p[2] = static_cast<uint8_t>(argb >> 16);    // R
    p[3] = static_cast<uint8_t>(argb >> 24);    // A
}

// 单侧凸起（固化形态）：逐列抛物线剖面 + Bayer 抖动边 + 白描边线。
// 逐列而非逐行：竖直方向每列只差 ≤1px，弧线顺滑无台阶（hookby 同款结论）。
// 白描边 = 曲线下方 1px 白线：白底栏上融入底色（黑凸体自辨），黑底栏上勾出拱形。
void KeyFeedbackOverlay::DrawBump(int cx, int depth) {
    if (depth <= 0) {
        return;
    }
    const float half_w = static_cast<float>(kBumpW) / 2.0f;
    for (int x = cx - kBumpW / 2; x < cx + kBumpW / 2; ++x) {
        const float t = (static_cast<float>(x) - static_cast<float>(cx) + 0.5f) /
                        (half_w + 0.5f);
        if (t <= -1.0f || t >= 1.0f) {
            continue;
        }
        const float d = static_cast<float>(depth) * (1.0f - t * t);
        const int n = static_cast<int>(d);  // 实心核心行数（截断）
        const float frac = d - static_cast<float>(n);
        for (int y = 0; y < n; ++y) {
            PutPx(x, y, kPxBlack);
        }
        // 抖动边行 n：覆盖率 frac 的 Bayer 门限（1-bit 半像素过渡）
        const int cov = static_cast<int>(frac * 16.0f);
        if (cov >= 16 || cov > static_cast<int>(kBayer4[x & 3][n & 3])) {
            PutPx(x, n, kPxBlack);
        }
        PutPx(x, n + 1, kPxWhite);  // 白描边线（黑底栏对比度方案）
    }
    (void)kPxTransparent;  // 清屏经 std::fill(0) 完成（全透 ARGB）
}

void KeyFeedbackOverlay::UpdatePlates(const KeyFeedbackModel::SideState& sb,
                                      const KeyFeedbackModel::SideState& sk) {
    const KeyFeedbackModel::SideState* states[2] = {&sb, &sk};
    const Key keys[2] = {Key::kBoot, Key::kUser};
    for (int i = 0; i < 2; ++i) {
        if (plates_[i] == nullptr) {
            continue;
        }
        const bool visible = states[i]->plate_visible && !plate_text_[i].empty();
        if (visible) {
            const std::string shown = std::string(lv_label_get_text(plates_[i]));
            if (!plate_shown_[i] || shown != plate_text_[i]) {
                lv_label_set_text(plates_[i], plate_text_[i].c_str());
                lv_obj_update_layout(plates_[i]);
                const int w = lv_obj_get_width(plates_[i]);
                int x = CenterFor(keys[i]) - w / 2;  // 牌挂凸起正下方居中（hookby 同款）
                x = std::max(2, std::min(x, kCanvasW - 2 - w));
                lv_obj_set_pos(plates_[i], x, kPlateY);
                lv_obj_remove_flag(plates_[i], LV_OBJ_FLAG_HIDDEN);
            }
            plate_shown_[i] = true;
        } else if (plate_shown_[i]) {
            lv_obj_add_flag(plates_[i], LV_OBJ_FLAG_HIDDEN);
            plate_shown_[i] = false;
        }
    }
}

bool KeyFeedbackOverlay::plate_visible(Key key) const {
    const int i = PlateIdx(key);
    return plates_[i] != nullptr && plate_shown_[i] &&
           !lv_obj_has_flag(plates_[i], LV_OBJ_FLAG_HIDDEN);
}

const std::string& KeyFeedbackOverlay::plate_text(Key key) const {
    return plate_text_[PlateIdx(key)];
}

int KeyFeedbackOverlay::last_depth(Key key) const {
    return last_depth_[PlateIdx(key)];
}

void KeyFeedbackOverlay::SetEnabled(bool on) {
    if (enabled_ == on) {
        return;
    }
    enabled_ = on;
    if (!on) {
        // 关断即静息：模型复位 + 画布清空 + 文字牌隐藏（像素回到无反馈基线）
        model_.Reset();
        plate_text_[0].clear();
        plate_text_[1].clear();
        last_depth_[0] = last_depth_[1] = -1;
        if (root_ != nullptr) {
            Update(NowMs());
        }
    }
}

}  // namespace rlcd_ui
