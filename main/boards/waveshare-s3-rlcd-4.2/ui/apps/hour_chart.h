#ifndef RLCD_UI_APPS_HOUR_CHART_H
#define RLCD_UI_APPS_HOUR_CHART_H

#include <lvgl.h>

#include <string>
#include <vector>

#include "ui/apps/hour_chart_model.h"

namespace rlcd_ui {

// 24h 温度/降水折线图渲染组件（工单 44，项目首个图表组件；可复用——未来
// 主页/其他页放得下即可挂）。几何计算全部委托 HourChartModel 纯函数
//（本类只摆 LVGL 控件，绝不重算映射，纪律同 dayview_model/dayview_page 分工）。
//
// 视觉纪律（1-bit 反射屏，与图标/点阵资产一致）：
// - 温度折线：lv_line 2px 粗 + 圆角接头（line_rounded），白线黑底；
// - 降水概率：底部细柱（0..100% → 0..kPopMaxH），白实心矩形，pop=0 隐藏；
// - 最高/最低温标注：16px 字体（font_uni16_global），最高点上方/最低点下方，
//   夹取在绘图区内；恒温（最高=最低）只标一个；
// - 时间标签：每 3h 一个，5×7 单像素笔画字体（font_hint_5x7，ASCII "HH"）；
// - 当前时刻标记：1px 竖虚线（dash 3/3），随分钟 tick 移动；NowToX 返回 -1
//   （时钟未同步/早于数据/超出数据窗）时隐藏；
// - 刷新纪律：Update 由页面 1Hz OnRedraw 调用，但"数据不变且标记 x 不变不写"
//   ——只有分钟推进使标记跨像素（约 4 分钟 1px）或数据换代才产生小脏区，
//   绝无整页闪烁（§2.2）。
//
// 集成模式（页面持有成员，对位 PageChrome）：
//   Build(root, x, y, w, h) → Update(hours, now_hour, now_minute) → Destroy()。
//   hours 为空 → 自动 SetVisible(false)（24h 接口不可用的优雅降级路径）。
class HourChart {
public:
    // ===== 内部几何（组件内相对坐标；宿主断言/渲染测试共同事实来源）=====
    // 常量 = h=78（工单 44 原始契约）下的取值参考；Build 按实际 h 推导实例几何
    // （工单 48 R2 终选头部让位后 h=86）：label_y = h-8、pop_baseline = h-10、
    // plot_h = h-34（h=78 时逐值还原常量）。
    static constexpr int kPlotX0 = 4;        // 绘图区左界（24 槽 × 16px = 384）
    static constexpr int kPlotW = 384;       // 绘图区宽
    static constexpr int kPlotTop = 2;       // 温度绘图区顶
    static constexpr int kPlotH = 44;        // 温度绘图区高（h=78 默认）
    static constexpr int kPopBaseline = 68;  // 降水柱底基线（h=78 默认）
    static constexpr int kPopMaxH = 14;      // 降水柱最高（100%）
    static constexpr int kLabelY = 70;       // 时间标签行顶（5×7，高 7；h=78 默认）
    static constexpr int kBarW = 8;          // 降水柱宽（槽宽 16 的一半）
    static constexpr int kMaxSamples = 24;   // 样本上限（控件数组静态尺寸）
    static constexpr int kMaxLabels = kMaxSamples / HourChartModel::kLabelEvery;  // 8

    void Build(lv_obj_t* parent, int x, int y, int w, int h);
    // 数据刷新（1Hz 调用安全）：hours 空 → 隐藏组件；now_hour < 0 → 隐藏当前标记。
    void Update(const std::vector<WeatherHour>& hours, int now_hour, int now_minute);
    void SetVisible(bool visible);
    // 对象树随页面 root 级联销毁；这里复位指针 + "变化才写"缓存（对位 PageChrome）。
    void Destroy();

    // ---- 测试/验收观测面（外部行为，不断言内部实现）----
    bool visible() const;
    int point_count() const { return point_count_; }
    // 折线顶点绝对坐标（父容器坐标系 = Build 传入 x/y + 内部相对坐标）；越界返回 -1
    int point_x(int index) const;
    int point_y(int index) const;
    int marker_x() const { return marker_x_ < 0 ? -1 : origin_x_ + marker_x_; }  // -1 = 隐藏（绝对坐标）
    int bar_height(int index) const;                 // 0 = 该样本无降水柱
    std::string label_text(int slot) const;          // slot 0..kMaxLabels-1；空 = 隐藏
    int scale_min() const { return scale_min_; }
    int scale_max() const { return scale_max_; }

private:
    void RebuildData();       // hours_cache_ → 折线/柱/标签/标注全量重摆
    void UpdateMarker();      // 当前时刻标记（位置变化才写）

    lv_obj_t* root_ = nullptr;       // 透明容器（页面直接画黑底）
    lv_obj_t* line_ = nullptr;       // 温度折线（2px 圆角）
    lv_obj_t* baseline_ = nullptr;   // 降水基线（1px）
    lv_obj_t* marker_ = nullptr;     // 当前时刻竖虚线
    lv_obj_t* bars_[kMaxSamples] = {};
    lv_obj_t* labels_[kMaxLabels] = {};
    lv_obj_t* max_label_ = nullptr;
    lv_obj_t* min_label_ = nullptr;

    std::vector<lv_point_precise_t> points_;        // 折线顶点（lv_line 引用，须常驻）
    lv_point_precise_t marker_points_[2] = {};
    std::vector<WeatherHour> hours_cache_;          // "数据不变不重摆"
    int origin_x_ = 0, origin_y_ = 0;               // Build 位置（观测面绝对坐标换算）
    // 实例几何（Build 按 h 推导；h=78 时 = 上方常量参考值）
    int plot_h_ = kPlotH;
    int pop_baseline_ = kPopBaseline;
    int label_y_ = kLabelY;
    int point_count_ = 0;
    int marker_x_ = -1;
    int scale_min_ = 0, scale_max_ = 0;
    int bar_h_[kMaxSamples] = {};
    std::string label_cache_[kMaxLabels];
    int now_hour_ = -1, now_minute_ = -1;           // 标记插值输入（Update 参数缓存）
};

}  // namespace rlcd_ui

#endif  // RLCD_UI_APPS_HOUR_CHART_H
