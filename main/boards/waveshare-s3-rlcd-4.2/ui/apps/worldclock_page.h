#ifndef RLCD_UI_APPS_WORLDCLOCK_PAGE_H
#define RLCD_UI_APPS_WORLDCLOCK_PAGE_H

#include <lvgl.h>

#include <cstdint>
#include <string>
#include <vector>

#include "ui/apps/page_chrome.h"
#include "ui/apps/worldclock_model.h"
#include "ui/framework/app_context.h"
#include "ui/framework/page.h"

namespace rlcd_ui {

// 世界时钟页（工单 11；工单 45 v2：昼夜晨昏线地图 + 底部信息区）。
// 布局（400×300，1-bit 反射屏）：
//   y 0..159   点阵世界地图（assets/map/ui_img_world_map.c 为底图）+ 昼夜合成
//              （lv_canvas 运行时缓冲：夜半球 Bayer 4×4 点状抖动，晨昏带
//              90.833°..96° 密点过渡；城市标点半径 6px 静区保证可读）+
//              三城市反白圆点标点（经纬度→像素等距圆柱投影）；
//              工单 46 反色状态栏盖在地图顶端（y0..23 北极洋面区）。
//   y 160      1px 分隔线；
//   y 161..288 底部信息区（R3 重排——用户 round2 批注"空间挤"：删日期行、
//              出/落各占一行、行距放宽到 22px）：三城市列（x=4/136/268，宽 128）：
//                y162 h20 行1 城市名（font_puhui_16_4；用户配置保留中文）
//                y186 h16 行2 HH:MM + DST
//                y208 h16 行3 [出图标]HH:MM（极区/无效整行 POLAR DAY/NIGHT/--）
//                y230 h16 行4 [落图标]HH:MM
//                y252 h16 行5 [昼长图标]HH:MM + UTC±X
//              除城市名外全部文本 = GNU Unifont 16 子集字体 font_wc_uni16
//              （1bpp 8×16 原生位图，assets/fonts/font_wc_uni16.c，生成脚本
//              scripts/generate_unifont_glyphs.py；来源/许可 GPLv2+font exception
//              或 OFL-1.1 见 assets/unifont/README.md）——修复 font_puhui_16_4
//              （4bpp 抗锯齿）在 1-bit 阈值管线下细笔画被侵蚀的"显示不全"；
//              图标 12×10 白-on-黑（assets/icons/ui_img_wc_sunrise/sunset/
//              daylen.c，scripts/generate_wc_sun_icons.py 可复现生成）；
//   y 272..288 UTC 行（Unifont 居中："UTC 12:00 07-01 Wed"）；
//   y 289..299 工单 46 底部 5×7 提示行（PageChrome）。
// 键位：本页不消费任何键——BOOT 长按=全局兜底回主菜单（工单 30）、BOOT 双击=
// AI 对话（spec"永不迷路"语义）；城市配置走语音 self.clock.set_cities / 串口
// clock cities / Web 配置页（工单 08），不做屏上文本输入（spec 用户故事 38）。
// 每分钟刷新：OnRedraw(1Hz) 分钟戳变化才动作——文本"变化才写 label"（局部
// 失效）；昼夜地图分钟戳变化才重合成（64k 像素 ~2ms）并 invalidate 画布。
// 晨昏线随分钟西移 ~0.28px，面板级按帧批处理整屏推送但仅晨昏带像素变化
// （无全屏闪烁语义与工单 11 相同）。
// 时间未同步（ClockProvider::IsTimeSynced=false）：时间列"Syncing"、日出日落/
// 昼长/UTC 行"--"降级（R2 全英文），地图退回纯底图（不叠加昼夜——无可信时刻）。
class WorldClockPage : public Page {
public:
    static constexpr const char* kPageId = "worldclock";
    // 语义标签（工单 46/54；提示行 + 长按文字牌单一事实源）：本页不消费键位，
    // 呈现全局兜底语义：BOOT 长按=回主菜单 / BOOT 双击=AI 对话。
    static constexpr KeySemantics kSem{
        /*lead=*/nullptr, /*boot_long=*/"menu", /*user_long=*/nullptr,
        /*boot_double=*/"chat", /*user_double=*/nullptr, /*tail=*/nullptr};

    // 标点静区半径（px）：昼夜合成时标点中心该半径内恢复底图原样，
    // 夜半球点阵不吞没城市标点（工单 45 验收项）。
    static constexpr int kQuietRadius = 6;

    explicit WorldClockPage(const AppContext& ctx)
        : ctx_(ctx), model_(ctx.settings), chrome_(ctx) {}

    const char* Id() const override { return kPageId; }
    const char* Title() const override { return "世界时钟"; }
    PageChrome& chrome() { return chrome_; }  // 工单 54：单一事实源审计断言入口

    void Build(lv_obj_t* parent) override;
    void OnEnter() override;
    void OnLeave() override;
    bool OnKey(const KeyEvent& key) override;
    void OnRedraw() override;
    // 工单 23：销毁对象树 + 释放昼夜合成缓冲 + 清全部"变化才写"文本缓存
    //（否则重建后全跳写空白，渲染测试 14.2 抓该回归）。
    bool Destroy() override;

    // 控制面（MCP/串口/Web 改城市后）经 UiRouter::PostTask 投递到 UI 线程调用：
    // 重读 NVS 三城市 + 移动标点 + 刷新文案 + 重合成昼夜（静区随标点移动）。
    void ReloadCities();

    // ---- 测试观测面（渲染快照断言用，不断言内部实现） ----
    const WorldClockModel& model() const { return model_; }
    std::string time_text(int slot) const;    // "20:00" / "Syncing"
    std::string dst_text(int slot) const;     // "DST" / ""（R2 英文化）
    std::string offset_text(int slot) const;  // "UTC+8"
    std::string sun_text(int slot) const;     // "04:46 19:46" / "POLAR DAY" / "--"
    std::string daylen_text(int slot) const;  // "14:59" / "24:00" / "--"（R2 无"昼"前缀）
    std::string utc_text() const;             // "UTC 12:00 07-01 Wed" / "UTC --"
    MapPoint marker_point(int slot) const;    // 标点中心（画布坐标）
    bool night_overlay_active() const { return night_active_; }

private:
    void RefreshMarkers();
    void RefreshTimes(bool force);
    void RefreshDayNight(bool force);  // 分钟戳变化才重合成昼夜 + invalidate
    void SetLabel(lv_obj_t* label, const std::string& text, std::string* cache);
    // 行4 正常态（出/落图标+数字）与兜底态（POLAR DAY/-- 整行）切换
    void SetSunRowMode(int slot, bool normal);
    void SetDaylenIconVisible(bool visible);

    AppContext ctx_;
    WorldClockModel model_;
    PageChrome chrome_;  // 工单 46：反色状态栏（盖在地图顶端）+ 5×7 提示行

    lv_obj_t* root_ = nullptr;
    // 昼夜合成画布（工单 45）：底图资产 + 夜半球点状抖动 → RGB565 运行时缓冲。
    // 400×160×2 ≈ 125KB，页面存活期持有（Destroy 释放；真机大块自动落 PSRAM，
    // SPIRAM_MALLOC_ALWAYSINTERNAL=2048 规则——与 pics 页 canvas 同先例）。
    lv_obj_t* map_canvas_ = nullptr;
    std::vector<uint8_t> map_buf_;
    int map_stride_ = 0;
    int64_t last_daynight_stamp_ = INT64_MIN;  // 上次合成的分钟戳（utc/60）
    bool night_active_ = false;                // 昼夜叠加是否生效（未同步=false）

    lv_obj_t* markers_[3] = {nullptr, nullptr, nullptr};
    lv_obj_t* name_labels_[3] = {nullptr, nullptr, nullptr};
    lv_obj_t* time_labels_[3] = {nullptr, nullptr, nullptr};
    lv_obj_t* dst_labels_[3] = {nullptr, nullptr, nullptr};
    // 行3/行4（R3 出/落各占一行）：图标 + 纯数字；极区/无效整行兜底 label
    lv_obj_t* sr_imgs_[3] = {nullptr, nullptr, nullptr};
    lv_obj_t* sr_labels_[3] = {nullptr, nullptr, nullptr};
    lv_obj_t* ss_imgs_[3] = {nullptr, nullptr, nullptr};
    lv_obj_t* ss_labels_[3] = {nullptr, nullptr, nullptr};
    lv_obj_t* span_labels_[3] = {nullptr, nullptr, nullptr};
    // 行5：昼长图标 + 纯数字 + UTC 偏移
    lv_obj_t* dl_imgs_[3] = {nullptr, nullptr, nullptr};
    lv_obj_t* len_labels_[3] = {nullptr, nullptr, nullptr};
    lv_obj_t* offset_labels_[3] = {nullptr, nullptr, nullptr};
    lv_obj_t* utc_label_ = nullptr;

    std::string name_cache_[3];
    std::string time_cache_[3];
    std::string dst_cache_[3];
    std::string sr_cache_[3];
    std::string ss_cache_[3];
    std::string span_cache_[3];
    std::string len_cache_[3];
    std::string offset_cache_[3];
    std::string utc_cache_;
    bool sun_row_normal_[3] = {true, true, true};  // 行4 视图态（图标组合 vs 兜底整行）
    bool dl_icon_visible_ = true;                  // 昼长图标视图态（未同步隐藏）
    MapPoint marker_points_[3];
};

}  // namespace rlcd_ui

#endif  // RLCD_UI_APPS_WORLDCLOCK_PAGE_H
