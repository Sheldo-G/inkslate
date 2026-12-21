// 24h 折线图渲染组件实现（工单 44）。组件契约/几何/刷新纪律见 hour_chart.h 头注释。
// 字体复用固件已链接的 font_uni16_global + font_hint_5x7（体积零增长）。
#include "ui/apps/hour_chart.h"

#include <cstdio>

#include "ui/apps/weather_model.h"  // FormatWeatherTemp（最高/最低温标注文案）

LV_FONT_DECLARE(font_uni16_global);  // 工单 47 R2：全局 Unifont
LV_FONT_DECLARE(font_hint_5x7);

namespace rlcd_ui {
namespace {

// 1px 白色实线小对象（降水基线）
lv_obj_t* MakeHLine(lv_obj_t* parent, int x, int y, int w) {
    lv_obj_t* line = lv_obj_create(parent);
    lv_obj_set_size(line, w, 1);
    lv_obj_set_pos(line, x, y);
    lv_obj_set_style_bg_opa(line, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(line, lv_color_white(), 0);
    lv_obj_set_style_border_width(line, 0, 0);
    lv_obj_set_style_radius(line, 0, 0);
    lv_obj_set_style_pad_all(line, 0, 0);
    lv_obj_remove_flag(line, LV_OBJ_FLAG_SCROLLABLE);
    return line;
}

}  // namespace

void HourChart::Build(lv_obj_t* parent, int x, int y, int w, int h) {
    origin_x_ = x;
    origin_y_ = y;
    // 实例几何推导（h=78 时逐值还原 kPlotH/kPopBaseline/kLabelY 常量，工单 48）
    plot_h_ = h - 34;
    pop_baseline_ = h - 10;
    label_y_ = h - 8;

    root_ = lv_obj_create(parent);
    lv_obj_set_size(root_, w, h);
    lv_obj_set_pos(root_, x, y);
    lv_obj_set_style_bg_opa(root_, LV_OPA_TRANSP, 0);  // 透明：页面黑底直接透出
    lv_obj_set_style_border_width(root_, 0, 0);
    lv_obj_set_style_pad_all(root_, 0, 0);
    lv_obj_remove_flag(root_, LV_OBJ_FLAG_SCROLLABLE);

    // 降水基线（1px 白线，柱区底）
    baseline_ = MakeHLine(root_, kPlotX0, pop_baseline_, kPlotW);

    // 降水细柱（静态 24 个，pop=0 隐藏）
    for (int i = 0; i < kMaxSamples; ++i) {
        bars_[i] = lv_obj_create(root_);
        lv_obj_set_size(bars_[i], kBarW, 1);
        lv_obj_set_style_bg_opa(bars_[i], LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(bars_[i], lv_color_white(), 0);
        lv_obj_set_style_border_width(bars_[i], 0, 0);
        lv_obj_set_style_radius(bars_[i], 0, 0);
        lv_obj_set_style_pad_all(bars_[i], 0, 0);
        lv_obj_remove_flag(bars_[i], LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(bars_[i], LV_OBJ_FLAG_HIDDEN);
    }

    // 温度折线（2px 粗 + 圆角接头，与图标点阵纪律一致）
    line_ = lv_line_create(root_);
    lv_obj_set_style_line_width(line_, 2, 0);
    lv_obj_set_style_line_color(line_, lv_color_white(), 0);
    lv_obj_set_style_line_rounded(line_, true, 0);
    lv_obj_add_flag(line_, LV_OBJ_FLAG_HIDDEN);

    // 当前时刻标记（1px 竖虚线 dash 3/3）
    marker_ = lv_line_create(root_);
    lv_obj_set_style_line_width(marker_, 1, 0);
    lv_obj_set_style_line_color(marker_, lv_color_white(), 0);
    lv_obj_set_style_line_dash_width(marker_, 3, 0);
    lv_obj_set_style_line_dash_gap(marker_, 3, 0);
    lv_obj_add_flag(marker_, LV_OBJ_FLAG_HIDDEN);

    // 时间标签（5×7 ASCII，每 3h 一个，最多 8 个）
    for (int i = 0; i < kMaxLabels; ++i) {
        labels_[i] = lv_label_create(root_);
        lv_obj_set_style_text_font(labels_[i], &font_hint_5x7, 0);
        lv_obj_set_style_text_color(labels_[i], lv_color_white(), 0);
        lv_obj_set_size(labels_[i], 14, 8);
        lv_obj_set_style_text_align(labels_[i], LV_TEXT_ALIGN_CENTER, 0);
        lv_label_set_long_mode(labels_[i], LV_LABEL_LONG_CLIP);
        lv_label_set_text(labels_[i], "");
        lv_obj_add_flag(labels_[i], LV_OBJ_FLAG_HIDDEN);
    }

    // 最高/最低温标注（16px）
    max_label_ = lv_label_create(root_);
    min_label_ = lv_label_create(root_);
    for (lv_obj_t* l : {max_label_, min_label_}) {
        lv_obj_set_style_text_font(l, &font_uni16_global, 0);
        lv_obj_set_style_text_color(l, lv_color_white(), 0);
        lv_obj_set_size(l, 48, 18);
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
        lv_label_set_long_mode(l, LV_LABEL_LONG_CLIP);
        lv_label_set_text(l, "");
        lv_obj_add_flag(l, LV_OBJ_FLAG_HIDDEN);
    }

    if (hours_cache_.empty()) {
        lv_obj_add_flag(root_, LV_OBJ_FLAG_HIDDEN);  // 无数据初始态：整块隐藏
    }
}

void HourChart::Destroy() {
    // 对象树随页面 root 级联销毁；复位指针 + "变化才写"缓存（视图态）
    root_ = nullptr;
    line_ = nullptr;
    baseline_ = nullptr;
    marker_ = nullptr;
    for (int i = 0; i < kMaxSamples; ++i) bars_[i] = nullptr;
    for (int i = 0; i < kMaxLabels; ++i) labels_[i] = nullptr;
    max_label_ = nullptr;
    min_label_ = nullptr;
    points_.clear();
    hours_cache_.clear();
    point_count_ = 0;
    marker_x_ = -1;
    plot_h_ = kPlotH;            // 实例几何回参考值（视图态，重建复位）
    pop_baseline_ = kPopBaseline;
    label_y_ = kLabelY;
    for (int i = 0; i < kMaxSamples; ++i) bar_h_[i] = 0;
    for (int i = 0; i < kMaxLabels; ++i) label_cache_[i].clear();
    now_hour_ = -1;
    now_minute_ = -1;
}

void HourChart::SetVisible(bool visible) {
    if (root_ == nullptr) {
        return;
    }
    if (visible) {
        lv_obj_remove_flag(root_, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(root_, LV_OBJ_FLAG_HIDDEN);
    }
}

bool HourChart::visible() const {
    return root_ != nullptr && !lv_obj_has_flag(root_, LV_OBJ_FLAG_HIDDEN);
}

void HourChart::Update(const std::vector<WeatherHour>& hours, int now_hour, int now_minute) {
    const bool data_changed = !(hours == hours_cache_);
    const bool clock_changed = (now_hour != now_hour_) || (now_minute != now_minute_);
    if (!data_changed && !clock_changed) {
        // 数据/钟点都没变：仅校正可见性（引导态 SetMode(true) 隐藏后回到数据模式
        // 的恢复场景），其余零脏区
        const bool want = !hours_cache_.empty();
        if (visible() != want) {
            SetVisible(want);
        }
        return;
    }
    if (data_changed) {
        hours_cache_ = hours;
        now_hour_ = now_hour;
        now_minute_ = now_minute;
        if (hours_cache_.empty()) {
            SetVisible(false);  // 24h 无数据/接口不可用 → 整块优雅降级隐藏
            point_count_ = 0;
            marker_x_ = -1;
            return;
        }
        RebuildData();
        SetVisible(true);
    } else {
        now_hour_ = now_hour;
        now_minute_ = now_minute;
    }
    UpdateMarker();
}

void HourChart::RebuildData() {
    const int count = static_cast<int>(hours_cache_.size());
    point_count_ = count;

    // Y 轴自适应刻度 + 折线顶点（几何全走 HourChartModel 纯函数）
    float tmin = hours_cache_[0].temp_c, tmax = tmin;
    for (const WeatherHour& h : hours_cache_) {
        if (h.temp_c < tmin) tmin = h.temp_c;
        if (h.temp_c > tmax) tmax = h.temp_c;
    }
    int step = 1;
    HourChartModel::NiceScale(tmin, tmax, &scale_min_, &scale_max_, &step);

    points_.resize(static_cast<size_t>(count));
    for (int i = 0; i < count; ++i) {
        const int px = HourChartModel::IndexToX(i, count, kPlotX0, kPlotW);
        const int py = HourChartModel::TempToY(hours_cache_[static_cast<size_t>(i)].temp_c,
                                               scale_min_, scale_max_, kPlotTop, plot_h_);
        points_[static_cast<size_t>(i)].x = px;
        points_[static_cast<size_t>(i)].y = py;
    }
    if (line_ != nullptr) {
        lv_line_set_points(line_, points_.data(), static_cast<uint32_t>(count));
        if (count >= 2) {
            lv_obj_remove_flag(line_, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(line_, LV_OBJ_FLAG_HIDDEN);  // 单点无线可画
        }
    }

    // 降水概率细柱（pop=0 隐藏；基线恒显）
    for (int i = 0; i < kMaxSamples; ++i) {
        if (bars_[i] == nullptr) continue;
        if (i < count) {
            const int h = HourChartModel::PopToBarH(
                hours_cache_[static_cast<size_t>(i)].pop, kPopMaxH);
            bar_h_[i] = h;
            if (h > 0) {
                const int cx = HourChartModel::IndexToX(i, count, kPlotX0, kPlotW);
                lv_obj_set_size(bars_[i], kBarW, h);
                lv_obj_set_pos(bars_[i], cx - kBarW / 2, pop_baseline_ - h);
                lv_obj_remove_flag(bars_[i], LV_OBJ_FLAG_HIDDEN);
            } else {
                lv_obj_add_flag(bars_[i], LV_OBJ_FLAG_HIDDEN);
            }
        } else {
            bar_h_[i] = 0;
            lv_obj_add_flag(bars_[i], LV_OBJ_FLAG_HIDDEN);
        }
    }

    // 时间标签（每 3h 抽稀，槽中心对齐）
    for (int s = 0; s < kMaxLabels; ++s) {
        if (labels_[s] == nullptr) continue;
        const int index = s * HourChartModel::kLabelEvery;
        if (index < count && HourChartModel::IsLabelIndex(index)) {
            char buf[4];
            HourChartModel::FormatHourLabel(
                hours_cache_[static_cast<size_t>(index)].hour, buf, sizeof(buf));
            if (label_cache_[s] != buf) {
                label_cache_[s] = buf;
                lv_label_set_text(labels_[s], buf);
            }
            const int cx = HourChartModel::IndexToX(index, count, kPlotX0, kPlotW);
            lv_obj_set_pos(labels_[s], cx - 7, label_y_);
            lv_obj_remove_flag(labels_[s], LV_OBJ_FLAG_HIDDEN);
        } else {
            if (!label_cache_[s].empty()) {
                label_cache_[s].clear();
                lv_label_set_text(labels_[s], "");
            }
            lv_obj_add_flag(labels_[s], LV_OBJ_FLAG_HIDDEN);
        }
    }

    // 最高/最低温标注（16px "14°"；最高点上方/最低点下方，夹取在绘图区内；
    // 恒温（同一点）只标最高）
    const int imax = HourChartModel::ArgMaxTemp(hours_cache_);
    const int imin = HourChartModel::ArgMinTemp(hours_cache_);
    auto place = [this](lv_obj_t* label, const std::string& text, int px, int py, bool above) {
        if (label == nullptr) return;
        lv_label_set_text(label, text.c_str());
        int lx = px - 24;                       // 标注宽 48，中心对齐样本点
        if (lx < 0) lx = 0;
        if (lx > HourChart::kPlotX0 + HourChart::kPlotW - 48) {
            lx = HourChart::kPlotX0 + HourChart::kPlotW - 48;
        }
        int ly = above ? py - 19 : py + 4;      // 上标盖线上方 / 下标垂线下方
        if (ly < 0) ly = 0;
        if (ly > HourChart::kPlotTop + plot_h_ - 18) {
            ly = HourChart::kPlotTop + plot_h_ - 18;
        }
        lv_obj_set_pos(label, lx, ly);
        lv_obj_remove_flag(label, LV_OBJ_FLAG_HIDDEN);
    };
    if (imax >= 0 && max_label_ != nullptr) {
        const std::string tmax_text =
            FormatWeatherTemp(hours_cache_[static_cast<size_t>(imax)].temp_c);
        place(max_label_, tmax_text, points_[static_cast<size_t>(imax)].x,
              points_[static_cast<size_t>(imax)].y, true);
    }
    if (imin >= 0 && imin != imax && min_label_ != nullptr) {
        const std::string tmin_text =
            FormatWeatherTemp(hours_cache_[static_cast<size_t>(imin)].temp_c);
        place(min_label_, tmin_text, points_[static_cast<size_t>(imin)].x,
              points_[static_cast<size_t>(imin)].y, false);
    } else if (min_label_ != nullptr) {
        lv_obj_add_flag(min_label_, LV_OBJ_FLAG_HIDDEN);  // 恒温：只留最高标注
    }
}

void HourChart::UpdateMarker() {
    if (marker_ == nullptr || hours_cache_.empty()) {
        return;
    }
    const int count = static_cast<int>(hours_cache_.size());
    const int mx = (now_hour_ >= 0)
                       ? HourChartModel::NowToX(hours_cache_[0].hour, now_hour_, now_minute_,
                                                count, kPlotX0, kPlotW)
                       : -1;
    if (mx == marker_x_) {
        return;  // 位置没跨像素：不制造脏区（分钟 tick 下约 4 分钟才动 1px）
    }
    marker_x_ = mx;
    if (mx < 0) {
        lv_obj_add_flag(marker_, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    marker_points_[0].x = mx;
    marker_points_[0].y = kPlotTop;
    marker_points_[1].x = mx;
    marker_points_[1].y = pop_baseline_;
    lv_line_set_points(marker_, marker_points_, 2);
    lv_obj_remove_flag(marker_, LV_OBJ_FLAG_HIDDEN);
}

int HourChart::point_x(int index) const {
    if (index < 0 || index >= point_count_) return -1;
    return origin_x_ + static_cast<int>(points_[static_cast<size_t>(index)].x);
}

int HourChart::point_y(int index) const {
    if (index < 0 || index >= point_count_) return -1;
    return origin_y_ + static_cast<int>(points_[static_cast<size_t>(index)].y);
}

int HourChart::bar_height(int index) const {
    if (index < 0 || index >= kMaxSamples) return 0;
    return bar_h_[index];
}

std::string HourChart::label_text(int slot) const {
    if (slot < 0 || slot >= kMaxLabels) return std::string();
    return label_cache_[slot];
}

}  // namespace rlcd_ui
