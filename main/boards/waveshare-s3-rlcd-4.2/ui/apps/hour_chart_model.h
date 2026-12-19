#ifndef RLCD_UI_APPS_HOUR_CHART_MODEL_H
#define RLCD_UI_APPS_HOUR_CHART_MODEL_H

#include <cstddef>
#include <vector>

#include "ui/framework/services.h"

namespace rlcd_ui {

// ==================== 24h 温度/降水折线图纯逻辑模型（工单 44） ====================
//
// 项目首个图表组件的"数据→几何"唯一实现（纪律与 dayview_model 的
// MinuteToContentY 同款）：坐标映射/Y 轴自适应刻度/标签抽稀/当前时刻插值
// 全部静态纯函数，宿主断言测试见 ui/tests/test_framework.cc §23；渲染在
// apps/hour_chart.{h,cc}（LVGL 层只摆控件，绝不重算几何，杜绝两端各一套）。
//
// 几何契约（渲染层与宿主断言的共同事实来源）：
// - X 轴：count 个整点样本均分 plot_w，样本 i 落在槽中心
//     x(i) = x0 + slot*i + slot/2，slot = plot_w / count（整除，余量留在右侧）；
// - Y 轴：NiceScale 把 [tmin,tmax] 扩张为整数步长（1/2/5/10 档）倍数区间，
//     温度线性映射进 [plot_top, plot_top+plot_h]（y 向下增大，最高温在顶）；
//     恒温（零跨度）→ 绘图区中线；越界夹取；
// - 当前时刻标记：base_hour（首样本小时）与墙钟小时差做分钟级插值
//     f = diff + minute/60，x = x0 + slot*(f+0.5)；diff > 12（时钟早于数据/
//     跨日失效）或 f 超出末样本槽（数据窗不足）→ -1 = 隐藏标记；
// - 降水柱：pop（0..100%）线性比例到 0..max_h，四舍五入；
// - 时间标签：每 kLabelEvery(3) 个样本一个，文案 "HH"（两位补零）。
class HourChartModel {
public:
    static constexpr int kLabelEvery = 3;  // 时间标签抽稀间隔（小时）

    // Y 轴自适应刻度：span = ceil(tmax) - floor(tmin)（入参颠倒自动归一）；
    // step 档位：span<=4→1、<=8→2、<=20→5、否则→10；
    // out_min = floor(tmin/step)*step、out_max = ceil(tmax/step)*step（覆盖原区间）。
    static void NiceScale(float tmin, float tmax, int* out_min, int* out_max, int* out_step);

    // 温度 → y（top..top+h 线性，最高温在顶）；scale_max<=scale_min（恒温）→
    // 中线 top+h/2；结果夹取到绘图区。
    static int TempToY(float temp_c, int scale_min, int scale_max, int plot_top, int plot_h);

    // 样本索引 → x（槽中心）；count<=0 → x0（防御）。
    static int IndexToX(int index, int count, int x0, int plot_w);

    // 当前时刻标记 x：分钟级插值；-1 = 隐藏（时钟早于数据首条 / 超出数据窗 /
    // count<=0 / now_minute<0 按 0 计）。
    static int NowToX(int base_hour, int now_hour, int now_minute, int count, int x0, int plot_w);

    // 降水概率 → 柱高：0..100 线性比例到 0..max_h（四舍五入；负按 0、超 100 夹取）。
    static int PopToBarH(int pop, int max_h);

    // 时间标签抽稀：index 为 kLabelEvery 的整数倍（含 0）时出标签。
    static bool IsLabelIndex(int index);

    // 标签文案 "HH"（hour mod 24 归一，两位补零）；buf_size < 3 → 写空串不截半。
    static void FormatHourLabel(int hour, char* buf, size_t buf_size);

    // 最高/最低温样本下标（平票取首现；空 vector → -1）。
    static int ArgMaxTemp(const std::vector<WeatherHour>& hours);
    static int ArgMinTemp(const std::vector<WeatherHour>& hours);
};

}  // namespace rlcd_ui

#endif  // RLCD_UI_APPS_HOUR_CHART_MODEL_H
