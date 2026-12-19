#ifndef RLCD_UI_APPS_FACE_VIEW_H
#define RLCD_UI_APPS_FACE_VIEW_H

#include <lvgl.h>

#include <string>

#include "ui/apps/home_model.h"

namespace rlcd_ui {

// Grok 风表情绘制组件（工单 43）。主页 AI 头像的渲染件：圆角矩形脸板 +
// 胶囊眼睛 + 必要情绪才出现的嘴 + 少量点缀，全部以 LVGL 图元实时绘制
//（白脸黑五官，1-bit 阈值管线下边缘干脆；弃用旧 twemoji 资产管线）。
//
// 数据源 = FaceSpecFor(emotion)（home_model 映射表）→ FaceGeometryFor(spec, box)
//（纯函数几何）→ 本组件按几何摆放/换样式。大小两尺寸同一体系（对话态 96 /
// 空闲态 64，SetBox 切换只重算几何，零控件创建销毁）。
//
// 控件池（Build 一次建齐，Update 只改位置/尺寸/样式/显隐——工单 25/33 纪律）：
// 脸板 1 + 眼（左右各：形状 obj + 弧线 arc）4 + 嘴（弧 + 形 + 舌）3 +
// 点缀（圆 ×3 + 文本 ×1）4 = 12 个对象。
//
// 线程/锁契约同页面（ui/README §2.1/§2.2）：全部方法 UI 线程调用，绝不自锁。
class FaceView {
public:
    FaceView() = default;
    FaceView(const FaceView&) = delete;
    FaceView& operator=(const FaceView&) = delete;

    // 在 parent 下建控件池（左上角 x,y；初始 box_size）。Build 可重入（Destroy 后重建）。
    void Build(lv_obj_t* parent, int x, int y, int box_size);
    // 换边长 + 重摆（主页两态过渡：64 ⇄ 96；x/y 同时更新）
    void SetBox(int x, int y, int box_size);
    // 应用情绪（FaceSpecFor 映射；文本不变不重摆——"变化才写"纪律）
    void SetEmotion(const char* emotion);
    // 销毁：对象树随父容器级联删除时只复位指针；独立销毁用 DeleteTree。
    void Destroy();

    // 观测面（渲染断言/截图工具用）
    const std::string& emotion() const { return emotion_; }
    int box_size() const { return box_; }

private:
    void Apply();  // 按 emotion_ + box_ 重算几何并落到控件池

    lv_obj_t* plate_ = nullptr;       // 脸板（白底圆角矩形）
    lv_obj_t* eye_l_obj_ = nullptr;   // 左眼形状（capsule/dot/bar）
    lv_obj_t* eye_l_arc_ = nullptr;   // 左眼弧线（∩/∪）
    lv_obj_t* eye_r_obj_ = nullptr;   // 右眼形状
    lv_obj_t* eye_r_arc_ = nullptr;   // 右眼弧线
    lv_obj_t* mouth_arc_ = nullptr;   // 嘴弧线（微笑/倒弧）
    lv_obj_t* mouth_obj_ = nullptr;   // 嘴形状（张嘴/平直/小圆口）
    lv_obj_t* tongue_obj_ = nullptr;  // 舌头（吐舌嘴下方小胶囊）
    lv_obj_t* extra_obj_ = nullptr;   // 点缀圆 1（泪/汗/心主体）
    lv_obj_t* extra_obj2_ = nullptr;  // 点缀圆 2（心左瓣）
    lv_obj_t* extra_obj3_ = nullptr;  // 点缀圆 3（心右瓣）
    lv_obj_t* extra_label_ = nullptr; // 点缀文本（z 睡符）

    int x_ = 0, y_ = 0, box_ = 0;
    std::string emotion_;  // 当前情绪（"变化才写"缓存）
};

}  // namespace rlcd_ui

#endif  // RLCD_UI_APPS_FACE_VIEW_H
