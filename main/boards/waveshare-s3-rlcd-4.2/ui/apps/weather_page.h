#ifndef RLCD_UI_APPS_WEATHER_PAGE_H
#define RLCD_UI_APPS_WEATHER_PAGE_H

#include <lvgl.h>

#include <string>

#include "ui/apps/hour_chart.h"
#include "ui/apps/page_chrome.h"
#include "ui/apps/weather_model.h"
#include "ui/framework/app_context.h"
#include "ui/framework/page.h"

namespace rlcd_ui {

// 天气 App 页（工单 12 创建；工单 44 v2 紧凑布局；工单 48 R2 头部整合终选）。
// 400×300，1-bit 反射屏，契约图：
//
//   y   0  ① 反色头部区（白底黑字，y0..95，视觉一体）：
//   y  24     PageChrome 反色状态栏（左=时间日期 / 中=城市 kCustom / 右=WiFi+电池%）
//             + 白底头部行（y24..95，工单 48 R2 加高）：48px 反色点阵图标 | 48px
//               大温度（黑字）| 中列两行：现象文案 + 体感 | 右区：更新戳（顶行右
//               对齐，工单 40 六态语义保留）+ 图标化指标格两行（湿度/UV | 风 +
//               日出日落竖对，12×10 黑-on-白图标 + 短值）。城市在状态栏中区。
//               底边带恒空白（R2 B 位归属行已随 R4 二次批注撤销——迁 ④ 提示带）。
//   y  98  ② "今天+未来4天"5 列（每列 80px）：星期(y98) / 48px 点阵图标(y115) /
//             "高温/低温"合并一行(y166) / 现象文案(y183)
//   y 202  ③ 24h 折线图区（y202..287，HourChart 组件，绘图区 52px）：温度折线
//             （2px 圆角，每 3h 时间标签 5×7，最高/最低温 16px 标注，当前时刻竖
//             虚线随分钟 tick）+ 降水概率底部细柱（0..100% → 0..14px）；24h 无
//             数据 → 整块隐藏（优雅降级）
//   y 289  ④ PageChrome 5×7 英文按键提示行（"Hold K refresh" 语义保留）+
//             归属行右端（工单 59 R4 用户批注："By QWeather 放屏幕右下角跟快捷键
//             提示放一行贴下边缘"；数据态 && attributions 非空门控，PageChrome
//             持有渲染，条款偏差与范围裁决落档票 59 Comments）
//
// 降级（工单 12 交付物 6，状态机见 WeatherStatus）：
//   kUnconfigured（无 Key 且无数据）→ 居中引导页（Web 配置页/串口 webcfg on 填 Key）；
//   kNoData（已配置未取到）→ "正在获取…"/"天气暂不可用" + 城市与重试提示；
//   kStale（断网/超时）→ 照常显示缓存数据 + "缓存 ·" 更新标记，不白屏；
//   24h 单独失败/订阅档不含（402/403）→ 仅折线图区隐藏，其余四段照常（工单 44）。
// 键位：KEY 长按 = 手动刷新（spec 用户故事 19 的屏上等价入口）；其余不消费
//（BOOT 长按=全局兜底返回、BOOT 双击=AI 对话）。
// 刷新：OnRedraw(1Hz) 从 WeatherProvider 缓存快照重算文案，**文本不变不写
// label**（LVGL 只失效变化脏区，1-bit 屏无整屏闪烁；HourChart 同纪律——数据与
// 钟点未变零脏区，当前时刻标记约 4 分钟才跨 1px）；后台拉取完成经
// UiRouter::PostRedraw 主动投递一次即时上屏（真机 QWeatherClient）。
//
// 头部整合（工单 48 R2 终选 = R1 候选①信息头部，用户批注"我喜欢这个布局"）：
// ① 反色头部区 y0..95 = chrome 栏 y0..23 + 白底头部行 y24..95（加高承接原独立
//    增强行）：左 = 48px 反色图标 + 48px 大温度；中 = 现象/体感两行；右 = 更新戳
//    （顶行，工单 40 六态语义保留）+ 图标化指标格两行（湿度/UV | 风 + 日出日落
//    竖对；12×10 黑-on-白图标 generate_metric_icons.py R2 重设计 + 短值
//    ComposeWeatherMetrics）；② 独立增强行撤销；③ 5 列 y98..199；④ 折线图
//    y202..287（h86，绘图区 52px = 原 44 + 增强行让位增益）；⑤ 提示行 y289。
//    R1 探索开关（WeatherHeaderStyle 三档/面板按钮/sim 导出）已按 43 R4 纪律
//    拆除，形态断言走渲染快照像素特征（sim render §13/§21）。
class WeatherPage : public Page {
public:
    static constexpr const char* kPageId = "weather";
    // 语义标签（工单 46/54；提示行 + 长按文字牌单一事实源）：KEY 长按=手动刷新
    //（本页消费）/ BOOT 长按=回主菜单（全局兜底）。
    static constexpr KeySemantics kSem{
        /*lead=*/nullptr, /*boot_long=*/"menu", /*user_long=*/"refresh",
        /*boot_double=*/nullptr, /*user_double=*/nullptr, /*tail=*/nullptr};

    explicit WeatherPage(const AppContext& ctx) : ctx_(ctx), chrome_(ctx) {}

    const char* Id() const override { return kPageId; }
    const char* Title() const override { return "天气"; }

    void Build(lv_obj_t* parent) override;
    void OnEnter() override;
    void OnLeave() override;
    bool OnKey(const KeyEvent& key) override;
    void OnRedraw() override;
    // 工单 23：销毁对象树 + 清全部"文本不变不写"缓存 + 引导态标志复位，
    // 保证重建后 RefreshAll 全量上屏（否则 SetLabel/SetMode 跳过 → 空白/叠影）。
    bool Destroy() override;

    // ---- 测试观测面（渲染快照/文案断言用，不断言内部实现） ----
    PageChrome& chrome() { return chrome_; }  // 工单 46：chrome 状态注入/断言入口
    HourChart& chart() { return chart_; }     // 工单 44：折线图观测（顶点/标记/柱/标签）
    WeatherStatus status() const { return status_; }
    std::string city_text() const { return city_cache_; }    // = chrome 中区（城市）
    std::string status_text() const { return status_cache_; }// 更新戳（工单 40 六态）
    std::string temp_text() const { return temp_cache_; }
    std::string feels_text() const { return feels_cache_; }
    std::string text_text() const { return text_cache_; }    // 天气现象文案
    std::string day_text(int col) const;    // "今天"/"周一"
    std::string temps_text(int col) const;  // "14°/8°"（高低温合并行）
    std::string ftext(int col) const;       // 现象文案
    WeatherIcon now_icon() const { return now_icon_; }
    WeatherIcon col_icon(int col) const;
    bool col_icon_visible(int col) const;
    bool guide_visible() const { return guide_visible_; }

    // 图标化指标格观测面（工单 48 R2 终选头部消费；渲染断言用）
    std::string metric_humidity() const { return metrics_cache_.humidity; }
    std::string metric_uv() const { return metrics_cache_.uv; }
    std::string metric_wind() const { return metrics_cache_.wind; }
    std::string metric_sunrise() const { return metrics_cache_.sunrise; }
    std::string metric_sunset() const { return metrics_cache_.sunset; }

private:
    static constexpr int kCols = 5;

    void RefreshAll();
    void SetLabel(lv_obj_t* label, const std::string& text, std::string* cache);
    void SetMode(bool guide);  // 切换引导页/数据页控件可见性

    AppContext ctx_;
    PageChrome chrome_;  // 工单 46：反色状态栏 + 5×7 提示行
    HourChart chart_;    // 工单 44：24h 折线图组件

    lv_obj_t* root_ = nullptr;
    // 数据模式控件（① 反色头部行 y24..95）
    lv_obj_t* now_block_ = nullptr;   // 白底头部行容器（反色状态栏区下半）
    lv_obj_t* now_icon_img_ = nullptr;
    lv_obj_t* temp_label_ = nullptr;
    lv_obj_t* text_label_ = nullptr;
    lv_obj_t* feels_label_ = nullptr;
    lv_obj_t* status_label_ = nullptr;  // 更新戳（右对齐）
    // 工单 48 R2：图标化指标格（湿度/UV/风/日出/日落；12×10 黑-on-白图标 +
    // 16px 黑字短值；逐项缺数据逐项隐藏）
    lv_obj_t* met_icons_[5] = {};
    lv_obj_t* met_labels_[5] = {};
    // ② 5 列预报
    lv_obj_t* day_labels_[kCols] = {};
    lv_obj_t* col_icon_imgs_[kCols] = {};
    lv_obj_t* temps_labels_[kCols] = {};
    lv_obj_t* ft_labels_[kCols] = {};
    // 引导/降级模式控件
    lv_obj_t* guide_title_ = nullptr;
    lv_obj_t* guide_l1_ = nullptr;
    lv_obj_t* guide_l2_ = nullptr;
    lv_obj_t* guide_l3_ = nullptr;

    // 文案缓存（"文本不变不写 label"）
    std::string city_cache_, status_cache_, temp_cache_, feels_cache_;
    std::string text_cache_;
    std::string met_cache_[5];               // 工单 48 指标格短值缓存
    std::string day_cache_[kCols], temps_cache_[kCols], ft_cache_[kCols];
    std::string guide_t_cache_, guide_1_cache_, guide_2_cache_, guide_3_cache_;

    WeatherMetricCells metrics_cache_;       // 工单 48 指标格观测面数据
    WeatherStatus status_ = WeatherStatus::kNoData;
    WeatherIcon now_icon_ = WeatherIcon::kOvercast;
    WeatherIcon col_icons_[kCols] = {};
    bool guide_visible_ = true;
};

}  // namespace rlcd_ui

#endif  // RLCD_UI_APPS_WEATHER_PAGE_H
