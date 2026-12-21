// Grok 风表情绘制组件实现（工单 43）。契约见 face_view.h 头注释。
//
// 绘制纪律：白脸板 + 黑五官（1-bit 阈值管线硬边）；控件池 Build 一次建齐，
// SetEmotion/SetBox 只重摆位置/尺寸/样式（零创建销毁，工单 25/33 纪律）；
// 情绪不变不重摆（"变化才写"）。弧线眼/嘴用 lv_arc（轨道透明 + 指示弧黑色，
// 半径 = min(w,h)/2 → 方形对象承载半圆弧，几何换算见 Apply）。
#include "ui/apps/face_view.h"

// 工单 47 R3 B6：PuHui 家族清零——zzz 点缀改三黑块物件组合（连续尺寸自适应），
// 本文件不再引用任何字体资产。

namespace rlcd_ui {
namespace {

// 基础样式：无边框、无滚动、不可点击（纯呈现件）
void StylePlain(lv_obj_t* obj) {
    lv_obj_set_style_border_width(obj, 0, 0);
    lv_obj_set_style_pad_all(obj, 0, 0);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_CLICKABLE);
}

void StyleBlackShape(lv_obj_t* obj) {
    StylePlain(obj);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(obj, lv_color_black(), 0);
}

// 弧线件：轨道透明，指示弧黑色；value 拉满使指示弧覆盖整个 bg 角度区间
void StyleArc(lv_obj_t* arc, int width_px) {
    lv_obj_remove_style(arc, nullptr, LV_PART_KNOB);
    lv_obj_remove_flag(arc, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_opa(arc, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(arc, 0, 0);
    lv_obj_set_style_pad_all(arc, 0, 0);
    lv_obj_set_style_arc_opa(arc, LV_OPA_TRANSP, LV_PART_MAIN);       // 轨道隐藏
    lv_obj_set_style_arc_color(arc, lv_color_black(), LV_PART_INDICATOR);
    lv_obj_set_style_arc_opa(arc, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_arc_width(arc, width_px, LV_PART_INDICATOR);
    lv_obj_set_style_arc_width(arc, width_px, LV_PART_MAIN);
    lv_arc_set_range(arc, 0, 100);
    lv_arc_set_value(arc, 100);
}

void Show(lv_obj_t* obj, bool visible) {
    if (obj == nullptr) {
        return;
    }
    if (visible) {
        lv_obj_remove_flag(obj, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
    }
}

// 眼绘制分发：形状件（capsule/dot/bar）或弧线件（∩/∪），互斥显隐。
// 弧线眼 = 方形 arc 对象（边长 = 眼宽）居中于眼 bbox，上半弧（∩ 180..360）
// 或下半弧（∪ 0..180）；LVGL arc 半径 = min(w,h)/2，方形保证半圆不畸变。
void ApplyEye(lv_obj_t* obj, lv_obj_t* arc, EyeStyle style, int x, int y, int w, int h,
              int tilt_deg) {
    const bool is_arc = (style == EyeStyle::kArcDown || style == EyeStyle::kArcUp);
    if (is_arc) {
        Show(obj, false);
        Show(arc, true);
        lv_obj_set_size(arc, w, w);
        lv_obj_set_pos(arc, x, y + (h - w) / 2);
        if (style == EyeStyle::kArcDown) {
            lv_arc_set_bg_angles(arc, 180, 360);  // ∩ 上半弧（开心眯眼）
        } else {
            lv_arc_set_bg_angles(arc, 0, 180);    // ∪ 下半弧（委屈闭眼）
        }
        StyleArc(arc, w < 8 ? 2 : w / 5);
        lv_obj_set_style_transform_rotation(arc, tilt_deg * 10, 0);
    } else {
        Show(arc, false);
        Show(obj, true);
        lv_obj_set_size(obj, w, h);
        lv_obj_set_pos(obj, x, y);
        lv_obj_set_style_radius(obj, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_transform_rotation(obj, tilt_deg * 10, 0);
    }
}

}  // namespace

void FaceView::Build(lv_obj_t* parent, int x, int y, int box_size) {
    if (parent == nullptr) {
        return;
    }
    x_ = x;
    y_ = y;
    box_ = box_size;

    // 脸板（白底圆角矩形——圆润主体，Grok bot 造型语言）
    plate_ = lv_obj_create(parent);
    StylePlain(plate_);
    lv_obj_set_style_bg_opa(plate_, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(plate_, lv_color_white(), 0);

    eye_l_obj_ = lv_obj_create(parent);
    StyleBlackShape(eye_l_obj_);
    eye_l_arc_ = lv_arc_create(parent);
    eye_r_obj_ = lv_obj_create(parent);
    StyleBlackShape(eye_r_obj_);
    eye_r_arc_ = lv_arc_create(parent);

    mouth_arc_ = lv_arc_create(parent);
    mouth_obj_ = lv_obj_create(parent);
    StyleBlackShape(mouth_obj_);
    tongue_obj_ = lv_obj_create(parent);
    StyleBlackShape(tongue_obj_);

    extra_obj_ = lv_obj_create(parent);
    StyleBlackShape(extra_obj_);
    extra_obj2_ = lv_obj_create(parent);
    StyleBlackShape(extra_obj2_);
    extra_obj3_ = lv_obj_create(parent);
    StyleBlackShape(extra_obj3_);

    Apply();
}

void FaceView::SetBox(int x, int y, int box_size) {
    if (x_ == x && y_ == y && box_ == box_size) {
        return;  // 未变：不制造脏区
    }
    x_ = x;
    y_ = y;
    box_ = box_size;
    Apply();
}

void FaceView::SetEmotion(const char* emotion) {
    std::string e = (emotion != nullptr && emotion[0] != '\0') ? emotion : "neutral";
    if (emotion_ == e) {
        return;  // "变化才写"：情绪不变零重摆（250ms 轮询安全）
    }
    emotion_ = e;
    Apply();
}

void FaceView::Destroy() {
    // 对象树随父容器（组合的中央区）级联销毁；只复位指针与缓存
    plate_ = nullptr;
    eye_l_obj_ = nullptr;
    eye_l_arc_ = nullptr;
    eye_r_obj_ = nullptr;
    eye_r_arc_ = nullptr;
    mouth_arc_ = nullptr;
    mouth_obj_ = nullptr;
    tongue_obj_ = nullptr;
    extra_obj_ = nullptr;
    extra_obj2_ = nullptr;
    extra_obj3_ = nullptr;
    emotion_.clear();
}

void FaceView::Apply() {
    if (plate_ == nullptr || box_ <= 0) {
        return;
    }
    const FaceSpec& spec = FaceSpecFor(emotion_.c_str());
    const FaceGeometry g = FaceGeometryFor(spec, box_);

    // 脸板
    lv_obj_set_size(plate_, g.plate_w, g.plate_h);
    lv_obj_set_pos(plate_, x_ + g.plate_x, y_ + g.plate_y);
    lv_obj_set_style_radius(plate_, g.plate_radius, 0);

    // 左眼（spec.eye 原样）
    ApplyEye(eye_l_obj_, eye_l_arc_, spec.eye, x_ + g.eye_lx, y_ + g.eye_ly,
             g.eye_lw, g.eye_lh, g.eye_tilt);
    // 右眼：wink → ∩ 闭眼；asym → 圆点；否则同左眼形（倾斜镜像）
    if (g.eye_wink) {
        ApplyEye(eye_r_obj_, eye_r_arc_, EyeStyle::kArcDown, x_ + g.eye_rx,
                 y_ + g.eye_ry, g.eye_rw, g.eye_rh, -g.eye_tilt);
    } else if (g.eye_asym) {
        ApplyEye(eye_r_obj_, eye_r_arc_, EyeStyle::kDot, x_ + g.eye_rx,
                 y_ + g.eye_ry, g.eye_rw, g.eye_rh, -g.eye_tilt);
    } else {
        ApplyEye(eye_r_obj_, eye_r_arc_, spec.eye, x_ + g.eye_rx, y_ + g.eye_ry,
                 g.eye_rw, g.eye_rh, -g.eye_tilt);
    }

    // 嘴（默认无嘴 → 全部隐藏）
    const int mw = g.mouth_w;
    const int mh = g.mouth_h;
    bool arc_used = false;
    bool shape_used = false;
    bool tongue_used = false;
    switch (spec.mouth) {
        case MouthStyle::kSmile:
        case MouthStyle::kFrown: {
            // 方形对象承载半圆弧（半径 = mw/2 → 可见弧宽 mw、弧高 mw/2）
            arc_used = true;
            lv_obj_set_size(mouth_arc_, mw, mw);
            if (spec.mouth == MouthStyle::kSmile) {
                lv_arc_set_bg_angles(mouth_arc_, 0, 180);    // ∪ 下半弧
                lv_obj_set_pos(mouth_arc_, x_ + g.mouth_x, y_ + g.mouth_y - mw / 2);
            } else {
                lv_arc_set_bg_angles(mouth_arc_, 180, 360);  // ∩ 上半弧
                lv_obj_set_pos(mouth_arc_, x_ + g.mouth_x, y_ + g.mouth_y);
            }
            StyleArc(mouth_arc_, mw < 8 ? 2 : mw / 6);
            break;
        }
        case MouthStyle::kOpen:
            shape_used = true;
            lv_obj_set_size(mouth_obj_, mw, mh);
            lv_obj_set_pos(mouth_obj_, x_ + g.mouth_x, y_ + g.mouth_y);
            lv_obj_set_style_radius(mouth_obj_, mh / 3, 0);
            break;
        case MouthStyle::kFlat:
            shape_used = true;
            lv_obj_set_size(mouth_obj_, mw, mh);
            lv_obj_set_pos(mouth_obj_, x_ + g.mouth_x, y_ + g.mouth_y);
            lv_obj_set_style_radius(mouth_obj_, LV_RADIUS_CIRCLE, 0);
            break;
        case MouthStyle::kSmallO:
            shape_used = true;
            lv_obj_set_size(mouth_obj_, mw, mh);
            lv_obj_set_pos(mouth_obj_, x_ + g.mouth_x, y_ + g.mouth_y);
            lv_obj_set_style_radius(mouth_obj_, LV_RADIUS_CIRCLE, 0);
            break;
        case MouthStyle::kTongue:
            shape_used = true;
            tongue_used = true;
            lv_obj_set_size(mouth_obj_, mw, mh);
            lv_obj_set_pos(mouth_obj_, x_ + g.mouth_x, y_ + g.mouth_y);
            lv_obj_set_style_radius(mouth_obj_, mh / 3, 0);
            lv_obj_set_size(tongue_obj_, g.tongue_w, g.tongue_h);
            lv_obj_set_pos(tongue_obj_, x_ + g.tongue_x, y_ + g.tongue_y);
            lv_obj_set_style_radius(tongue_obj_, LV_RADIUS_CIRCLE, 0);
            break;
        case MouthStyle::kNone:
        default:
            break;
    }
    Show(mouth_arc_, arc_used);
    Show(mouth_obj_, shape_used);
    Show(tongue_obj_, tongue_used);

    // 点缀（泪/汗 = 圆；心 = 菱形 + 双圆瓣；z = 三黑块组合；无 = 全隐藏）
    bool e1 = false, e2 = false, e3 = false;
    switch (spec.extra) {
        case FaceExtra::kTear:
        case FaceExtra::kSweat:
            e1 = true;
            lv_obj_set_size(extra_obj_, g.extra_size, g.extra_size);
            lv_obj_set_pos(extra_obj_, x_ + g.extra_x, y_ + g.extra_y);
            lv_obj_set_style_radius(extra_obj_, LV_RADIUS_CIRCLE, 0);
            lv_obj_set_style_transform_rotation(extra_obj_, 0, 0);
            break;
        case FaceExtra::kHeart: {
            // 风格化心心：45° 菱形 + 顶部双圆瓣（小尺寸下可读的黑色块面）
            const int s = g.extra_size;
            e1 = e2 = e3 = true;
            const int dia = (s * 7) / 10;
            lv_obj_set_size(extra_obj_, dia, dia);
            lv_obj_set_pos(extra_obj_, x_ + g.extra_x + (s - dia) / 2,
                           y_ + g.extra_y + s - dia - s / 10);
            lv_obj_set_style_radius(extra_obj_, dia / 6, 0);
            lv_obj_set_style_transform_rotation(extra_obj_, 450, 0);  // 45°（0.1° 单位）
            const int lobe = (s * 5) / 10;
            lv_obj_set_size(extra_obj2_, lobe, lobe);
            lv_obj_set_pos(extra_obj2_, x_ + g.extra_x + s / 2 - lobe + 1,
                           y_ + g.extra_y + s / 5);
            lv_obj_set_style_radius(extra_obj2_, LV_RADIUS_CIRCLE, 0);
            lv_obj_set_size(extra_obj3_, lobe, lobe);
            lv_obj_set_pos(extra_obj3_, x_ + g.extra_x + s / 2 - 1, y_ + g.extra_y + s / 5);
            lv_obj_set_style_radius(extra_obj3_, LV_RADIUS_CIRCLE, 0);
            break;
        }
        case FaceExtra::kZzz: {
            // 工单 47 R3 B6：PuHui 清零——zzz 由 16px 字体缩放改为三黑块组合
            // （顶横+旋转斜杠+底横，与心心菱形/圆瓣同款物件组合先例）；连续尺寸
            // 自适应、零字体零 transform（旧 ×N/14 非整数倍缩放白名单随之退役）。
            const int s = g.extra_size;
            const int t = std::max(2, s / 6);
            e1 = e2 = e3 = true;
            lv_obj_set_style_radius(extra_obj_, 0, 0);
            lv_obj_set_style_transform_rotation(extra_obj_, 0, 0);
            lv_obj_set_size(extra_obj_, s, t);
            lv_obj_set_pos(extra_obj_, x_ + g.extra_x, y_ + g.extra_y);
            const int len = (s * 141) / 100 - t;  // hypot(s, s-2t) 近似
            lv_obj_set_size(extra_obj2_, len, t);
            lv_obj_set_pos(extra_obj2_, x_ + g.extra_x + (s - len) / 2,
                           y_ + g.extra_y + (s - t) / 2);
            lv_obj_set_style_radius(extra_obj2_, 0, 0);
            lv_obj_set_style_transform_rotation(extra_obj2_, -450 * (s - 3 * t) / (s - t), 0);
            lv_obj_set_style_radius(extra_obj3_, 0, 0);
            lv_obj_set_style_transform_rotation(extra_obj3_, 0, 0);
            lv_obj_set_size(extra_obj3_, s, t);
            lv_obj_set_pos(extra_obj3_, x_ + g.extra_x, y_ + g.extra_y + s - t);
            break;
        }
        case FaceExtra::kNone:
        default:
            break;
    }
    Show(extra_obj_, e1);
    Show(extra_obj2_, e2);
    Show(extra_obj3_, e3);
}

}  // namespace rlcd_ui
