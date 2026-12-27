// 主页仪表盘实现（工单 43）。架构/布局/生命周期契约见 home_page.h 头注释；
// 中央区组合架构见 home_combination.h；表情体系/规则引擎/状态行组合等纯逻辑
// 见 home_model.h（宿主可测）。
//
// 刷新纪律（ui/README §2.2/§2.5、工单 25/33）：
// - 全部数据只读服务缓存快照（ChatFeed/Calendar/Memo/Weather 互斥缓存，
//   Recorder/Pomodoro 原子快照，Battery 页面侧 10s 缓存——PageChrome 同款）；
// - 文本"变化才写"、图标"档位变化才换 src"、状态行"签名变化才重摆"；
// - 分钟戳用绝对分钟（CalendarModel::ToMinutes，工单 10 决策 7——同分钟值
//   跨小时跳变不漏刷）；
// - 250ms 页内轮询（对话文字/图标延迟上界）+ 1Hz OnRedraw 兜底。
#include "ui/apps/home_page.h"

#include <cstdio>

#include "ui/apps/chat_model.h"     // StateText/EmotionText/ComposeTranscript（对话页同源）
#include "ui/apps/memo_model.h"     // 备忘显示窗口/行格式化（组合 1 右列）
#include "ui/apps/weather_model.h"  // 天气图标映射/温度文案（weather App 同源）

LV_FONT_DECLARE(alibaba_black_64);  // 大钟 HH:MM（稀疏子集 0-9 : -，与走时大字同款）
LV_FONT_DECLARE(font_uni16_global);  // 工单 47 R2：全局 Unifont
LV_FONT_DECLARE(font_uni_d32_temp);  // 47 R2：温度 32px（scale 2 预生成，决策 a）
LV_FONT_DECLARE(font_uni16_global);  // 工单 47 B1：统一全局 Unifont 资产
// 日出日落文字行（工单 48 R2：1bpp 逐像素精确，↑/↓ 增补字形）

// 天气图标（48×48 RGB565）：终选 C-round 反色横幅用**黑-on-白反色变体**
//（generate_weather_icons.py 同源生成；白底横幅上的黑色图形，PageChrome 图标同款配色）
LV_IMAGE_DECLARE(ui_img_weather_inv_clear);
LV_IMAGE_DECLARE(ui_img_weather_inv_partly);
LV_IMAGE_DECLARE(ui_img_weather_inv_overcast);
LV_IMAGE_DECLARE(ui_img_weather_inv_rain);
LV_IMAGE_DECLARE(ui_img_weather_inv_snow);
LV_IMAGE_DECLARE(ui_img_weather_inv_fog);

// b2 图标状态行（20×20 A8 白图标，scripts/generate_menu_icons.py 生成；
// 与主菜单图标同纪律：圆润、粗笔画、少锯齿；A8 掩模 recolor 白色）
LV_IMAGE_DECLARE(ui_img_status_wifi);
LV_IMAGE_DECLARE(ui_img_status_wifi_low);
LV_IMAGE_DECLARE(ui_img_status_wifi_off);
LV_IMAGE_DECLARE(ui_img_status_batt_full);
LV_IMAGE_DECLARE(ui_img_status_batt_med);
LV_IMAGE_DECLARE(ui_img_status_batt_low);
LV_IMAGE_DECLARE(ui_img_status_batt_charging);
LV_IMAGE_DECLARE(ui_img_status_rec);
LV_IMAGE_DECLARE(ui_img_status_webcfg);
LV_IMAGE_DECLARE(ui_img_status_pomo);

// 工单 52 R1：横幅指标格 12×10 黑-on-白图标（generate_metric_icons.py；湿度/UV/风
// = 48 R1 先例，体感温度计/降水伞 = 52 新增，昼长跨度 = wc 位图反色变体）
LV_IMAGE_DECLARE(ui_img_met_feels_inv);
LV_IMAGE_DECLARE(ui_img_met_humidity_inv);
LV_IMAGE_DECLARE(ui_img_met_uv_inv);
LV_IMAGE_DECLARE(ui_img_met_wind_inv);
LV_IMAGE_DECLARE(ui_img_met_pop_inv);
LV_IMAGE_DECLARE(ui_img_wc_daylen_inv);
LV_IMAGE_DECLARE(ui_img_met_pressure_inv);  // 工单 53：气压表盘
LV_IMAGE_DECLARE(ui_img_met_vis_inv);       // 工单 53：能见度眼睛
LV_IMAGE_DECLARE(ui_img_met_cloud_inv);     // 工单 53：云量圆顶云

namespace rlcd_ui {
namespace {

const lv_image_dsc_t* WeatherIconAsset(const WeatherNow& w) {
    WeatherIcon icon = (w.icon_code >= 0) ? WeatherIconFromCode(w.icon_code)
                                          : WeatherIconFromText(w.text.c_str());
    switch (icon) {
        case WeatherIcon::kClear: return &ui_img_weather_inv_clear;
        case WeatherIcon::kPartly: return &ui_img_weather_inv_partly;
        case WeatherIcon::kRain: return &ui_img_weather_inv_rain;
        case WeatherIcon::kSnow: return &ui_img_weather_inv_snow;
        case WeatherIcon::kFog: return &ui_img_weather_inv_fog;
        case WeatherIcon::kOvercast:
        default: return &ui_img_weather_inv_overcast;
    }
}

// 状态图标资产映射（id + variant → A8 图标；新图标 = home_model 注册表加行 +
// 这里加 case + 资产文件，框架零改动——可扩展注册机制的页面侧落点）
const lv_image_dsc_t* StatusIconAsset(StatusIconId id, int variant) {
    switch (id) {
        case StatusIconId::kWifi:
            switch (variant) {
                case 0: return &ui_img_status_wifi_off;
                case 1: return &ui_img_status_wifi_low;
                default: return &ui_img_status_wifi;
            }
        case StatusIconId::kBattery:
            switch (variant) {
                case 0: return &ui_img_status_batt_low;
                case 1: return &ui_img_status_batt_med;
                case 2: return &ui_img_status_batt_full;
                default: return &ui_img_status_batt_charging;  // 3 = 充电闪电
            }
        case StatusIconId::kRecorder: return &ui_img_status_rec;
        case StatusIconId::kWebcfg: return &ui_img_status_webcfg;
        case StatusIconId::kPomodoro: return &ui_img_status_pomo;
        default: return nullptr;
    }
}

void SetTextIfChanged(lv_obj_t* label, const std::string& text, std::string* cache) {
    if (label == nullptr || *cache == text) {
        return;  // 文本不变不写 label（1-bit 屏避免无谓脏区 → 整屏推送）
    }
    *cache = text;
    lv_label_set_text(label, text.c_str());
}

// ==================== 工单 52 R2 终排（候选①时钟左置+右指标格阵）带内坐标 ====================
// 带高 137 不变；顶部 padding 14（时间不贴顶）；左列竖排 时间/日期/日出落；
// 右区 x200..390 行1 图标+温度 chip / 行2 指标四格 / 行3 降水·范围+现象。
// 包围盒两两不相交：左列 x12..192（时间 w180）与右区 x200 起 x 带互斥；
// 左列三行 y14..77 / y83..98 / y104..119 与右区三行 y14..61 / y66..82 /
// y90..106 y 带交错但 x 带互斥（左 ≤192 < 右 ≥200）。
// 指标格图标位（工单 53 R2 固化 = 用户 2026-12-19 选定候选 A 主页 3×3 格阵；
// R1 探索开关已按 43 R4 纪律拆除，形态断言走渲染快照 §22）。
// 序：体感/湿度/UV/风/降水/范围/气压/能见度/云量；label = icon + (+14,-3)；
// 列3 x328 label w56 承 "1013hPa" 7 字符，列1/2 w48 防越列：
// 行2 y69 体感/湿度/UV | 行3 y93 风/降水/气压 | 行4 y117 能见度/云量/范围；
// 现象 label 行1 chip 右（HomeGeometry kPhen 322,28,w70）；带高 137 不变
// （行4 底 y130 + margin 7）。
// 包围盒两两不相交：左列 x12..192 与右区 x200.. x 带互斥；行2/3/4 y 带互斥
// （y66..82 / y90..106 / y114..130）；行1 phen(y28..44) 与行2 y 带互斥。
constexpr int kMetX[9] = {200, 264, 328, 200, 264, 328, 328, 200, 264};
constexpr int kMetY[9] = {69, 69, 69, 93, 93, 117, 93, 117, 117};

// 1px 白描边空框（终选 C-round 左右列圆角细框用；透明底、不可点、不滚）
lv_obj_t* MakeFrame(lv_obj_t* parent) {
    lv_obj_t* frame = lv_obj_create(parent);
    lv_obj_set_style_bg_opa(frame, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(frame, 2, 0);
    lv_obj_set_style_border_color(frame, lv_color_white(), 0);
    lv_obj_set_style_pad_all(frame, 0, 0);
    lv_obj_set_style_radius(frame, 0, 0);
    lv_obj_remove_flag(frame, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(frame, LV_OBJ_FLAG_CLICKABLE);
    return frame;
}

}  // namespace

// ==================== 生命周期 ====================

void HomePage::Build(lv_obj_t* parent) {
    root_ = lv_obj_create(parent);
    lv_obj_set_size(root_, 400, 300);
    lv_obj_set_pos(root_, 0, 0);
    lv_obj_set_style_bg_opa(root_, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(root_, lv_color_black(), 0);
    lv_obj_set_style_border_width(root_, 0, 0);
    lv_obj_set_style_pad_all(root_, 0, 0);
    lv_obj_remove_flag(root_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(root_, LV_OBJ_FLAG_HIDDEN);

    // 反色横幅白底（终选 C-round 常显；先建于带内文本之下，Z 序在底；两端圆角）
    band_bg_ = lv_obj_create(root_);
    lv_obj_set_style_bg_opa(band_bg_, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(band_bg_, lv_color_white(), 0);
    lv_obj_set_style_border_width(band_bg_, 0, 0);
    lv_obj_set_style_pad_all(band_bg_, 0, 0);
    lv_obj_set_style_radius(band_bg_, kFrameRadiusPx, 0);
    lv_obj_remove_flag(band_bg_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(band_bg_, LV_OBJ_FLAG_CLICKABLE);

    // ---- a. 时钟带（两态控件一次建齐，ApplyBandMode 显隐/重摆） ----
    big_time_label_ = lv_label_create(root_);
    lv_obj_set_style_text_font(big_time_label_, &alibaba_black_64, 0);
    lv_obj_set_style_text_color(big_time_label_, lv_color_white(), 0);
    // 工单 52 R2 终排：时钟左置 + 顶部呼吸 padding 14px（用户批注"时间不要贴顶"）
    lv_obj_set_size(big_time_label_, HomeGeometry::kBigTimeW, 64);
    lv_obj_set_pos(big_time_label_, HomeGeometry::kBigTimeX, HomeGeometry::kBigTimeY);
    lv_obj_set_style_text_align(big_time_label_, LV_TEXT_ALIGN_LEFT, 0);
    lv_label_set_long_mode(big_time_label_, LV_LABEL_LONG_CLIP);
    lv_label_set_text(big_time_label_, "--:--");

    // 工单 52 R2 终排（候选①时钟左置）：日期 = Unifont 左列第二行
    date_label_ = lv_label_create(root_);
    lv_obj_set_style_text_font(date_label_, &font_uni16_global, 0);
    lv_obj_set_style_text_color(date_label_, lv_color_white(), 0);
    lv_obj_set_size(date_label_, HomeGeometry::kDateW, 16);
    lv_obj_set_pos(date_label_, HomeGeometry::kDateX, HomeGeometry::kDateY);
    lv_obj_set_style_text_align(date_label_, LV_TEXT_ALIGN_LEFT, 0);
    lv_label_set_long_mode(date_label_, LV_LABEL_LONG_CLIP);
    lv_label_set_text(date_label_, "");

    weather_img_ = lv_image_create(root_);
    lv_obj_set_pos(weather_img_, HomeGeometry::kWeatherIconX, HomeGeometry::kWeatherY);

    // 温度：工单 47 R2 原生 32px 预生成变体 font_uni_d32_temp（scale 2 最近邻，
    // 闭集 0-9 - °，缺字回退 uni16_global），替代旧 16px×2 transform（决策 a）
    temp_label_ = lv_label_create(root_);
    lv_obj_set_style_text_font(temp_label_, &font_uni_d32_temp, 0);
    lv_obj_set_style_text_color(temp_label_, lv_color_white(), 0);
    lv_obj_set_pos(temp_label_, HomeGeometry::kTempX, HomeGeometry::kTempY);
    lv_label_set_text(temp_label_, "");

    // 日出日落文字行（工单 48 R2 终选文字形态 / R3 并入信息行右端右对齐：
    // 日期左 + 日出落右；Unifont "↑06:32 ↓17:45"，1bpp 逐像素精确）
    sun_label_ = lv_label_create(root_);
    lv_obj_set_style_text_font(sun_label_, &font_uni16_global, 0);
    lv_obj_set_style_text_color(sun_label_, lv_color_white(), 0);
    lv_obj_set_size(sun_label_, HomeGeometry::kSunW, 16);
    lv_obj_set_pos(sun_label_, HomeGeometry::kSunX, HomeGeometry::kSunY);
    lv_obj_set_style_text_align(sun_label_, LV_TEXT_ALIGN_LEFT, 0);
    lv_label_set_long_mode(sun_label_, LV_LABEL_LONG_CLIP);
    lv_label_set_text(sun_label_, "");

    // 工单 52 R1：现象独立 label（候选档消费；档 0 隐藏——chip 含现象文案）
    phen_label_ = lv_label_create(root_);
    lv_obj_set_style_text_font(phen_label_, &font_uni16_global, 0);
    lv_obj_set_style_text_color(phen_label_, lv_color_black(), 0);
    lv_obj_set_size(phen_label_, HomeGeometry::kPhenW, 18);
    lv_obj_set_pos(phen_label_, HomeGeometry::kPhenX, HomeGeometry::kPhenY);
    lv_label_set_long_mode(phen_label_, LV_LABEL_LONG_CLIP);
    lv_label_set_text(phen_label_, "");
    lv_obj_add_flag(phen_label_, LV_OBJ_FLAG_HIDDEN);
    // 工单 52 R1 / 53 R2 固化：9 指标格（体感/湿度/UV/风/降水/范围/气压/能见度/
    // 云量；3×3 格阵终排直落；逐项缺数据逐项隐藏；顺序 = met_* 数组下标契约 =
    // HomeBandCells 字段序）。列3 label w56 承 "1013hPa"，列1/2 w48 防越列。
    {
        const lv_image_dsc_t* met_assets[kBandMetricCount] = {
            &ui_img_met_feels_inv, &ui_img_met_humidity_inv, &ui_img_met_uv_inv,
            &ui_img_met_wind_inv, &ui_img_met_pop_inv, &ui_img_wc_daylen_inv,
            &ui_img_met_pressure_inv, &ui_img_met_vis_inv, &ui_img_met_cloud_inv,
        };
        for (int i = 0; i < kBandMetricCount; ++i) {
            const int w = (kMetX[i] == 328) ? 56 : 48;
            met_icons_[i] = lv_image_create(root_);
            lv_image_set_src(met_icons_[i], met_assets[i]);
            lv_obj_set_pos(met_icons_[i], kMetX[i], kMetY[i]);
            lv_obj_add_flag(met_icons_[i], LV_OBJ_FLAG_HIDDEN);
            met_labels_[i] = lv_label_create(root_);
            lv_obj_set_style_text_font(met_labels_[i], &font_uni16_global, 0);
            lv_obj_set_style_text_color(met_labels_[i], lv_color_black(), 0);
            lv_obj_set_size(met_labels_[i], w, 16);
            lv_obj_set_pos(met_labels_[i], kMetX[i] + 14, kMetY[i] - 3);
            lv_label_set_long_mode(met_labels_[i], LV_LABEL_LONG_CLIP);
            lv_label_set_text(met_labels_[i], "");
            lv_obj_add_flag(met_labels_[i], LV_OBJ_FLAG_HIDDEN);
        }
    }

    small_label_ = lv_label_create(root_);
    lv_obj_set_style_text_font(small_label_, &font_uni16_global, 0);
    lv_obj_set_style_text_color(small_label_, lv_color_white(), 0);
    lv_obj_set_size(small_label_, 388, 18);
    lv_obj_set_pos(small_label_, 6, 2);
    lv_label_set_long_mode(small_label_, LV_LABEL_LONG_CLIP);
    lv_label_set_text(small_label_, "");
    lv_obj_add_flag(small_label_, LV_OBJ_FLAG_HIDDEN);

    // ---- c. 中央区（组合渲染容器；顶部 = 对话态带底，空闲态上半由时钟带让位） ----
    center_region_ = lv_obj_create(root_);
    lv_obj_set_size(center_region_, 400,
                    HomeGeometry::kCenterBottom - (HomeGeometry::kChatBandH + 1) + 1);
    lv_obj_set_pos(center_region_, 0, HomeGeometry::kChatBandH + 1);
    lv_obj_set_style_bg_opa(center_region_, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(center_region_, 0, 0);
    lv_obj_set_style_pad_all(center_region_, 0, 0);
    lv_obj_remove_flag(center_region_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(center_region_, LV_OBJ_FLAG_CLICKABLE);

    // 组合注册（本轮 = 组合 1 dashboard；注册表 + 规则引擎骨架见 home_combination.h。
    // combos_ 是逻辑态成员，Destroy/重建不丢——Register 幂等去重）
    combos_.Register(&dashboard_);
    dashboard_.Build(center_region_);
    active_combo_ = &dashboard_;
    active_combo_id_ = dashboard_.Id();

    // ---- b2. 图标状态行（控件池：5 图标 + 电池 % 文本；组合经 ComposeStatusRow） ----
    for (int i = 0; i < kStatusIconKindCount; ++i) {
        status_img_[i] = lv_image_create(root_);
        lv_obj_set_pos(status_img_[i], HomeGeometry::kStatusRowX0,
                       HomeGeometry::kStatusRowY + 2);
        lv_obj_add_flag(status_img_[i], LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_image_recolor(status_img_[i], lv_color_white(), 0);
        lv_obj_set_style_image_recolor_opa(status_img_[i], LV_OPA_COVER, 0);
    }
    batt_label_ = lv_label_create(root_);
    lv_obj_set_style_text_font(batt_label_, &font_uni16_global, 0);
    lv_obj_set_style_text_color(batt_label_, lv_color_white(), 0);
    lv_obj_set_size(batt_label_, 40, 16);
    lv_obj_set_pos(batt_label_, 0, HomeGeometry::kStatusRowY + 4);
    lv_label_set_long_mode(batt_label_, LV_LABEL_LONG_CLIP);
    lv_label_set_text(batt_label_, "");
    lv_obj_add_flag(batt_label_, LV_OBJ_FLAG_HIDDEN);

    // 终选 C-round 左右列圆角细框（2px/半径12；替代旧竖分隔线，常显）
    frame_left_ = MakeFrame(root_);
    frame_right_ = MakeFrame(root_);

    // ---- b1. 提示行（PageChrome 组件；主页隐藏反色状态栏——a 区时钟带就是
    // 主页的状态栏，工单 46 SetBarVisible(false) 消费方式）----
    chrome_.Build(root_, kPageId, kSemIdle);
    chrome_.SetBarVisible(false);
    hint_cache_ = ComposeHintLine(kSemIdle);

    ApplyFinalStyle();   // 终选形态首帧套用（横幅/圆角框/黑字，含两态几何）
    poll_timer_.Create(&HomePage::PollTimerCb, kPollPeriodMs, this);  // 建后即暂停
}

void HomePage::OnEnter() {
    if (root_ == nullptr) {
        return;  // 框架保证 Build 先于 OnEnter；防御式判空
    }
    lv_obj_remove_flag(root_, LV_OBJ_FLAG_HIDDEN);
    data_dirty_ = true;  // 重进全量刷新（日程/备忘可能已在后台变更）
    poll_timer_.OnEnter();
    Refresh();
}

void HomePage::OnLeave() {
    if (root_ != nullptr) {
        lv_obj_add_flag(root_, LV_OBJ_FLAG_HIDDEN);
    }
    poll_timer_.OnLeave();
}

// 工单 23 常驻内存预算 + 工单 43 LRU 决策：**不豁免销毁**——主页对象树与
// 月历同量级（~45 控件、零位图缓存），低成本重建维持 cap=1 红线；逻辑态
//（组合注册表/规则参数/脏标志）跨重建保持，视图缓存全清（防"变化才写"跳写）。
bool HomePage::Destroy() {
    poll_timer_.Destroy();
    dashboard_.Destroy();
    chrome_.Destroy();
    if (root_ != nullptr) {
        lv_obj_delete(root_);
        root_ = nullptr;
    }
    big_time_label_ = nullptr;
    date_label_ = nullptr;
    weather_img_ = nullptr;
    temp_label_ = nullptr;
    sun_label_ = nullptr;
    small_label_ = nullptr;
    phen_label_ = nullptr;
    for (int i = 0; i < kBandMetricCount; ++i) {
        met_icons_[i] = nullptr;
        met_labels_[i] = nullptr;
    }
    band_bg_ = nullptr;
    frame_left_ = nullptr;
    frame_right_ = nullptr;
    center_region_ = nullptr;
    for (int i = 0; i < kStatusIconKindCount; ++i) {
        status_img_[i] = nullptr;
    }
    batt_label_ = nullptr;
    // 视图态缓存清空（重建后首刷全量重写）
    last_clock_text_.clear();
    last_date_text_.clear();
    last_weather_chip_.clear();
    last_sun_text_.clear();
    last_phen_text_.clear();
    for (int i = 0; i < kBandMetricCount; ++i) {
        met_cache_[i].clear();
    }
    cells_cache_ = HomeBandCells{};
    last_small_text_.clear();
    last_minute_stamp_ = -1;
    weather_icon_rendered_ = -1;
    status_row_sig_.clear();
    status_row_.clear();
    battery_level_ = -2;
    charging_ = false;
    last_battery_ms_ = 0;
    hint_cache_.clear();
    chat_mode_ = false;
    center_mode_ = HomeCenterMode::kDefault;
    active_combo_ = nullptr;
    active_combo_id_.clear();
    has_imminent_ = false;
    center_data_ = HomeCenterData{};
    data_dirty_ = true;
    return true;
}

bool HomePage::OnKey(const KeyEvent& key) {
    // 对话态：短按翻页（chat_page 同款语义——主页即对话页）；
    // 空闲态：短按不消费（静默丢弃）。长按/双击恒不消费 → 全局兜底
    //（BOOT 长按=回主菜单、BOOT 双击=原地进对话/打断，工单 43 语义不变）。
    if (chat_mode_ && key.action == KeyAction::kShortPress) {
        if (key.key == Key::kBoot) {
            dashboard_.ScrollPage(-HomeComboDashboard::kScrollPagePx);
            return true;
        }
        if (key.key == Key::kUser) {
            dashboard_.ScrollPage(HomeComboDashboard::kScrollPagePx);
            return true;
        }
    }
    return false;
}

void HomePage::OnRedraw() {
    Refresh();  // 1Hz 兜底刷新（250ms 轮询为主，宿主周期心跳保底）
}

// ==================== 刷新 ====================

void HomePage::Refresh() {
    if (root_ == nullptr) {
        return;
    }

    // ---- 时钟/天气快照（只读缓存，§2.2 纪律） ----
    struct tm t {};
    bool synced = false;
    if (ctx_.clock != nullptr) {
        synced = ctx_.clock->IsTimeSynced() && ctx_.clock->GetLocalTime(&t);
    }
    WeatherNow weather;  // 无服务 = 空快照（valid=false，天气部件隐藏）
    if (ctx_.weather != nullptr) {
        weather = ctx_.weather->GetNow();
    }
    // 归属行门控（工单 59 R4，chrome hint 带右端"By QWeather"）：主页渲染
    // QWeather 数据（时钟带 chip / 横幅指标格）= now.valid 且归因非空 → 显示；
    // 无数据/AI 覆盖写入（归因空）→ 隐藏（条款"归因随数据视图"+ 不 false
    // attribution）。逻辑态未变短路，1Hz Refresh 零脏区。
    chrome_.SetAttributionVisible(weather.valid && !weather.attribution.empty());

    // ---- 对话快照（ChatFeed 互斥缓存） ----
    ChatState state = ChatState::kIdle;
    std::string emotion;
    std::vector<ChatMessage> messages;
    if (ctx_.chat != nullptr) {
        state = ctx_.chat->GetState();
        emotion = ctx_.chat->GetEmotion();
        messages = ctx_.chat->GetMessages();
    }
    const bool chat_active = (state != ChatState::kIdle);

    // ---- 分钟戳/脏标志驱动：右列缓存数据重建（日程/备忘） ----
    const CalendarNow now = synced ? CalendarNow::FromTm(t) : CalendarNow{};
    const int64_t minute_stamp = synced ? CalendarModel::ToMinutes(now) : -1;
    const bool dirty = data_dirty_.exchange(false);
    if (minute_stamp != last_minute_stamp_ || dirty) {
        last_minute_stamp_ = minute_stamp;
        RebuildCachedData(now, synced);
    }

    // ---- 规则引擎（优先级层：对话中 > imminent > 默认；参数层接口预留） ----
    HomeRuleInputs inputs;
    inputs.chat_active = chat_active;
    inputs.has_imminent = has_imminent_;
    const HomeRuleDecision decision = HomeRuleSelect(inputs, rule_params_);
    HomeCombination* combo = combos_.Find(decision.combination_id);
    if (combo == nullptr) {
        combo = &dashboard_;  // 注册表未命中（参数层配错）→ 兜底组合 1
    }
    active_combo_ = combo;
    active_combo_id_ = combo->Id();
    center_mode_ = decision.mode;

    // ---- a/c 两态过渡（Q6-A：时钟带展开收缩 + 中区 mode 档位） ----
    const bool chat = (decision.mode == HomeCenterMode::kChat);
    if (chat != chat_mode_) {
        chat_mode_ = chat;
        ApplyBandMode(chat);
    }

    // ---- 中央区数据组装 + 组合刷新 ----
    center_data_.mode = decision.mode;
    center_data_.emotion = emotion;
    center_data_.status_text = ChatViewModel::StateText(state);
    center_data_.emotion_text = ChatViewModel::EmotionText(emotion.c_str());
    center_data_.transcript =
        ChatViewModel::ComposeTranscript(messages, kTranscriptBudgetBytes);
    active_combo_->Update(center_data_);

    // ---- 时钟带文本 + b2 状态行 ----
    const HomeClockTexts texts = synced ? ComposeClockTexts(t, true, weather)
                                        : ComposeClockTextsUnsynced(weather);
    if (chat_mode_) {
        SetTextIfChanged(small_label_, texts.small_line, &last_small_text_);
        last_clock_text_ = texts.small_line;
    } else {
        SetTextIfChanged(big_time_label_, texts.big_time, &last_clock_text_);
        SetTextIfChanged(date_label_, texts.date_line, &last_date_text_);
        // 天气部件（图标档位变化才换 src；无数据全隐藏）
        if (weather.valid) {
            const int icon_id = static_cast<int>(
                (weather.icon_code >= 0) ? WeatherIconFromCode(weather.icon_code)
                                         : WeatherIconFromText(weather.text.c_str()));
            // 工单 52 R2 终排：chip 只含温度（现象拆独立 label）
            const std::string chip_text = texts.temp_chip;
            if (weather_img_ != nullptr && icon_id != weather_icon_rendered_) {
                weather_icon_rendered_ = icon_id;
                lv_image_set_src(weather_img_, WeatherIconAsset(weather));
                lv_obj_remove_flag(weather_img_, LV_OBJ_FLAG_HIDDEN);
            }
            SetTextIfChanged(temp_label_, chip_text, &last_weather_chip_);
            SetTextIfChanged(sun_label_, texts.sun_line, &last_sun_text_);
            // 工单 52：现象独立 label + 6 指标格（逐项缺数据逐项隐藏。数据源 =
            // WeatherProvider 只读缓存快照：now/forecast[0]/24h 峰值 pop，§2.2
            // 纪律零阻塞；映射表见 home_model.h ComposeHomeBandCells 注释）
            SetTextIfChanged(phen_label_, weather.text, &last_phen_text_);
            std::vector<WeatherForecastDay> forecast;
            std::vector<WeatherHour> hourly;
            if (ctx_.weather != nullptr) {  // 只读缓存快照（§2.2）；观测面各档恒定
                forecast = ctx_.weather->GetForecast();
                hourly = ctx_.weather->GetHourly();
            }
            const WeatherForecastDay* today =
                forecast.empty() ? nullptr : &forecast[0];
            cells_cache_ = ComposeHomeBandCells(weather, today, MaxPopToday(hourly));
            {
                const std::string cells[kBandMetricCount] = {
                    cells_cache_.feels, cells_cache_.humidity, cells_cache_.uv,
                    cells_cache_.wind, cells_cache_.pop, cells_cache_.range,
                    cells_cache_.pressure, cells_cache_.visibility,
                    cells_cache_.cloud};  // 工单 53：+气压/能见度/云量
                for (int i = 0; i < kBandMetricCount; ++i) {
                    SetTextIfChanged(met_labels_[i], cells[i], &met_cache_[i]);
                    const bool vis = !met_cache_[i].empty();
                    if (met_icons_[i] != nullptr) {
                        if (vis) lv_obj_remove_flag(met_icons_[i], LV_OBJ_FLAG_HIDDEN);
                        else lv_obj_add_flag(met_icons_[i], LV_OBJ_FLAG_HIDDEN);
                    }
                    if (met_labels_[i] != nullptr) {
                        if (vis) lv_obj_remove_flag(met_labels_[i], LV_OBJ_FLAG_HIDDEN);
                        else lv_obj_add_flag(met_labels_[i], LV_OBJ_FLAG_HIDDEN);
                    }
                }
            }
            if (phen_label_ != nullptr) {
                if (!last_phen_text_.empty()) {
                    lv_obj_remove_flag(phen_label_, LV_OBJ_FLAG_HIDDEN);
                } else {
                    lv_obj_add_flag(phen_label_, LV_OBJ_FLAG_HIDDEN);
                }
            }
            // 工单 49：对话中重建的主页（weather_icon_rendered_ 复位 -1）在对话
            // 结束那一拍，ApplyBandMode(false) 按复位后的旧值把文本部件判为
            // "无数据"隐藏，而本分支只恢复图标——chip/日出落从此长隐（真机
            // evidence/t50/repro1：切页回弹=对话中重建主页的稳定路径）。数据
            // 有效即按当前文案恢复可见；flag 写入幂等，状态未变不产生脏区。
            if (temp_label_ != nullptr) {
                lv_obj_remove_flag(temp_label_, LV_OBJ_FLAG_HIDDEN);
            }
            if (sun_label_ != nullptr) {
                if (texts.sun_line.empty()) {
                    lv_obj_add_flag(sun_label_, LV_OBJ_FLAG_HIDDEN);
                } else {
                    lv_obj_remove_flag(sun_label_, LV_OBJ_FLAG_HIDDEN);
                }
            }
        } else if (weather_icon_rendered_ != -1) {
            weather_icon_rendered_ = -1;
            if (weather_img_ != nullptr) {
                lv_obj_add_flag(weather_img_, LV_OBJ_FLAG_HIDDEN);
            }
            SetTextIfChanged(temp_label_, "", &last_weather_chip_);
            SetTextIfChanged(sun_label_, "", &last_sun_text_);
            SetTextIfChanged(phen_label_, "", &last_phen_text_);
            for (int i = 0; i < kBandMetricCount; ++i) {
                SetTextIfChanged(met_labels_[i], "", &met_cache_[i]);
            }
            // 工单 52 R2：无天气时指标图标/现象 label 同步隐藏（防"上次有效态"
            // 残留孤儿图标——R1 主页无指标格时无此路径，52 引入后补）
            if (phen_label_ != nullptr) {
                lv_obj_add_flag(phen_label_, LV_OBJ_FLAG_HIDDEN);
            }
            for (int i = 0; i < kBandMetricCount; ++i) {
                if (met_icons_[i] != nullptr) {
                    lv_obj_add_flag(met_icons_[i], LV_OBJ_FLAG_HIDDEN);
                }
                if (met_labels_[i] != nullptr) {
                    lv_obj_add_flag(met_labels_[i], LV_OBJ_FLAG_HIDDEN);
                }
            }
        }
    }
    RefreshStatusRow();
}

void HomePage::RebuildCachedData(const CalendarNow& now, bool synced) {
    // ---- 日程：最近 3 条（升序滤过期，月历底部条同源契约）+ imminent 反白 ----
    std::vector<CalendarEvent> events;
    if (ctx_.calendar != nullptr && ctx_.calendar->Ready()) {
        events = ctx_.calendar->List();
    }
    const std::vector<size_t> upcoming =
        CalendarModel::UpcomingIndices(events, now, Combo1Geometry::kScheduleRows);
    center_data_.schedule_empty = upcoming.empty();
    has_imminent_ = false;
    for (size_t i = 0; i < Combo1Geometry::kScheduleRows; ++i) {
        if (i < upcoming.size() && upcoming[i] < events.size()) {
            const CalendarEvent& e = events[upcoming[i]];
            char buf[96];
            if (synced && CalendarModel::FormatEventLine(e, now, buf, sizeof(buf))) {
                center_data_.schedule_lines[i] = buf;
            } else {
                center_data_.schedule_lines[i] = e.content;  // 未同步降级：裸内容
            }
            const bool imm = synced && CalendarModel::IsImminent(e, now);
            center_data_.schedule_imminent[i] = imm;
            if (imm) {
                has_imminent_ = true;
            }
        } else {
            center_data_.schedule_lines[i].clear();
            center_data_.schedule_imminent[i] = false;
        }
    }

    // ---- 备忘：未完成项（行数随 mode 两档）----
    memo_cache_.clear();
    if (ctx_.memo != nullptr && ctx_.memo->Ready()) {
        memo_cache_ = ctx_.memo->List();
    }
    FormatMemoSection(chat_mode_ ? Combo1Geometry::kMemoRowsChat
                                 : Combo1Geometry::kMemoRowsIdle);
}

void HomePage::FormatMemoSection(size_t max_rows) {
    center_data_.memo_lines.clear();
    const std::vector<size_t> show = MemoModel::HomeDisplayIndices(memo_cache_, max_rows);
    // 行文本预算：右列 200px / 16px CJK ≈ 12 字（含 "· " 前缀）→ 36 字节
    for (size_t idx : show) {
        center_data_.memo_lines.push_back(
            MemoModel::FormatHomeLine(memo_cache_[idx], 36));
    }
    center_data_.memo_overflow = MemoModel::HomeOverflowCount(memo_cache_, max_rows);
}

void HomePage::ApplyBandMode(bool chat) {
    // a 区两态切换：大钟态 widgets ⇄ 单行小态；分隔线重摆；提示行换文案
    const bool big = !chat;
    // 各指针自守卫（控件在 Build 同批创建，判空语义等价；不再以 big_time_label_
    // 单点判空护卫其余指针）
    if (big_time_label_ != nullptr) {
        if (big) {
            lv_obj_remove_flag(big_time_label_, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(big_time_label_, LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (date_label_ != nullptr) {
        if (big) {
            lv_obj_remove_flag(date_label_, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(date_label_, LV_OBJ_FLAG_HIDDEN);
        }
    }
    // 天气部件（无数据时 weather_icon_rendered_ == -1，保持隐藏）
    const bool weather_shown = big && weather_icon_rendered_ != -1;
    if (weather_img_ != nullptr) {
        if (weather_shown) {
            lv_obj_remove_flag(weather_img_, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(weather_img_, LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (temp_label_ != nullptr) {
        if (weather_shown) {
            lv_obj_remove_flag(temp_label_, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(temp_label_, LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (sun_label_ != nullptr) {
        if (weather_shown && !last_sun_text_.empty()) {
            lv_obj_remove_flag(sun_label_, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(sun_label_, LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (small_label_ != nullptr) {
        if (chat) {
            lv_obj_remove_flag(small_label_, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(small_label_, LV_OBJ_FLAG_HIDDEN);
        }
    }
    // 工单 52：对话小态指标格/现象 label 全让位隐藏（四档小态渲染一致）；
    // 回大钟态的显隐由本拍 Refresh 的数据段按缓存落定
    if (chat) {
        if (phen_label_ != nullptr) {
            lv_obj_add_flag(phen_label_, LV_OBJ_FLAG_HIDDEN);
        }
        for (int i = 0; i < kBandMetricCount; ++i) {
            if (met_icons_[i] != nullptr) lv_obj_add_flag(met_icons_[i], LV_OBJ_FLAG_HIDDEN);
            if (met_labels_[i] != nullptr) lv_obj_add_flag(met_labels_[i], LV_OBJ_FLAG_HIDDEN);
        }
    }
    // 备忘行数随 mode 两档（Q6-A：日程+备忘语义与顺序不动，行数用满让出空间）
    FormatMemoSection(chat ? Combo1Geometry::kMemoRowsChat
                           : Combo1Geometry::kMemoRowsIdle);
    // b1 提示行两态语义（工单 54 单一事实源：提示行 + 文字牌同源切换）
    const std::string hint = ComposeHintLine(chat ? kSemChat : kSemIdle);
    if (hint_cache_ != hint) {
        hint_cache_ = hint;
        chrome_.SetKeySemantics(kPageId, chat ? kSemChat : kSemIdle);
    }
    ApplyFinalStyle();  // 终选几何随两态重摆（横幅/圆角框尺寸跟带高）
}

// R4 终选形态套用（用户批注选定 = round3b ② C-round @12px 横幅圆角端）：
// - 反色白底横幅覆盖时钟带（两端圆角 12px）+ 带内文本黑字 + 黑-on-白天气图标；
// - 左右列 2px 圆角细框（半径 12px）替代旧竖/横分隔线（组合 split 线已拆除）；
// - 两态一致：对话小态横幅/列框同结构同半径收缩（小横幅 y0..21 / 列框 y24 起）。
// 探索期六档风格开关与半径参数已拆除（决策记录见工单 43 Comments R4）。
void HomePage::ApplyFinalStyle() {
    if (root_ == nullptr) {
        return;
    }
    const int band_h = chat_mode_ ? HomeGeometry::kChatBandH + 1
                                  : HomeGeometry::kIdleBandH + 1;
    const int col_top = chat_mode_ ? HomeGeometry::kChatBandH + 2
                                   : HomeGeometry::kIdleBandH + 2;
    const int col_h = HomeGeometry::kCenterBottom - col_top + 1;

    // 反色横幅（两端圆角）
    if (band_bg_ != nullptr) {
        lv_obj_set_size(band_bg_, 400, band_h);
        lv_obj_set_pos(band_bg_, 0, 0);
        lv_obj_set_style_radius(band_bg_, kFrameRadiusPx, 0);
    }
    // 带内文本 = 黑字（反色纪律；各指针自守卫）
    if (big_time_label_ != nullptr) {
        lv_obj_set_style_text_color(big_time_label_, lv_color_black(), 0);
    }
    if (temp_label_ != nullptr) {
        lv_obj_set_style_text_color(temp_label_, lv_color_black(), 0);
    }
    if (date_label_ != nullptr) {
        lv_obj_set_style_text_color(date_label_, lv_color_black(), 0);
    }
    if (sun_label_ != nullptr) {
        lv_obj_set_style_text_color(sun_label_, lv_color_black(), 0);
    }
    if (small_label_ != nullptr) {
        lv_obj_set_style_text_color(small_label_, lv_color_black(), 0);
    }
    // 左右列圆角细框
    if (frame_left_ != nullptr) {
        lv_obj_set_pos(frame_left_, 2, col_top);
        lv_obj_set_size(frame_left_, HomeGeometry::kLeftW - 4, col_h);
        lv_obj_set_style_radius(frame_left_, kFrameRadiusPx, 0);
        lv_obj_set_style_border_width(frame_left_, kRoundBorderPx, 0);
    }
    if (frame_right_ != nullptr) {
        lv_obj_set_pos(frame_right_, HomeGeometry::kRightX + 1, col_top);
        lv_obj_set_size(frame_right_, HomeGeometry::kRightW - 3, col_h);
        lv_obj_set_style_radius(frame_right_, kFrameRadiusPx, 0);
        lv_obj_set_style_border_width(frame_right_, kRoundBorderPx, 0);
    }
}

std::string HomePage::metric_text(int i) const {
    return (i >= 0 && i < kBandMetricCount) ? met_cache_[i] : std::string();
}

void HomePage::RefreshStatusRow() {
    // ---- 输入：全部现有服务只读缓存（工单 43 技术约束；§2.2 锁纪律） ----
    StatusRowInputs in;
    if (ctx_.system != nullptr) {
        in.wifi = ctx_.system->GetWifiLevel();
    }
    const uint32_t now_ms = (ctx_.clock != nullptr) ? ctx_.clock->Millis() : 0;
    if (ctx_.battery != nullptr &&
        (battery_level_ == -2 ||
         static_cast<int32_t>(now_ms - last_battery_ms_) >= 10000)) {
        battery_level_ = ctx_.battery->GetLevelPercent();  // 10s 页面侧缓存
        charging_ = ctx_.battery->IsCharging();
        last_battery_ms_ = now_ms;
    }
    in.battery_percent = battery_level_ == -2 ? -1 : battery_level_;
    in.charging = charging_;
    if (recorder_ != nullptr) {
        in.recorder_active = (recorder_->GetSnapshot().state != RecorderState::kIdle);
    }
    if (ctx_.webcfg != nullptr) {
        in.webcfg_running = ctx_.webcfg->IsRunning();
    }
    if (pomodoro_ != nullptr) {
        in.pomodoro_active = (pomodoro_->GetSnapshot().state != PomodoroState::kIdle);
    }

    // ---- 组合 + 签名比较（无变化零重摆；无闪烁动画纪律） ----
    const std::vector<StatusRowItem> row = ComposeStatusRow(in);
    std::string sig;
    for (const StatusRowItem& item : row) {
        sig += static_cast<char>('a' + static_cast<int>(item.icon));
        sig += static_cast<char>('0' + item.variant);
        sig += item.text;
        sig += '|';
    }
    if (sig == status_row_sig_) {
        return;
    }
    status_row_sig_ = sig;
    status_row_ = row;

    // ---- 布局：固定顺序左起摆放；未出现的图标隐藏 ----
    bool placed[kStatusIconKindCount] = {};
    int cursor = HomeGeometry::kStatusRowX0;
    for (const StatusRowItem& item : row) {
        const int slot = static_cast<int>(item.icon);
        if (slot < 0 || slot >= kStatusIconKindCount || status_img_[slot] == nullptr) {
            continue;
        }
        placed[slot] = true;
        const lv_image_dsc_t* asset = StatusIconAsset(item.icon, item.variant);
        if (asset != nullptr) {
            lv_image_set_src(status_img_[slot], asset);
        }
        lv_obj_set_pos(status_img_[slot], cursor, HomeGeometry::kStatusRowY + 2);
        lv_obj_remove_flag(status_img_[slot], LV_OBJ_FLAG_HIDDEN);
        cursor += HomeGeometry::kStatusIconSize + 2;
        if (!item.text.empty()) {
            if (batt_label_ != nullptr) {
                lv_label_set_text(batt_label_, item.text.c_str());
                lv_obj_set_pos(batt_label_, cursor, HomeGeometry::kStatusRowY + 4);
                lv_obj_remove_flag(batt_label_, LV_OBJ_FLAG_HIDDEN);
            }
            cursor += 36 + HomeGeometry::kStatusIconGap - 2;
        } else if (batt_label_ != nullptr) {
            lv_obj_add_flag(batt_label_, LV_OBJ_FLAG_HIDDEN);
        }
        cursor += HomeGeometry::kStatusIconGap - 2;
    }
    for (int i = 0; i < kStatusIconKindCount; ++i) {
        if (!placed[i] && status_img_[i] != nullptr) {
            lv_obj_add_flag(status_img_[i], LV_OBJ_FLAG_HIDDEN);
        }
    }
}

bool HomePage::schedule_row_inverted(size_t i) const {
    return dashboard_.schedule_row_inverted(i);
}

bool HomePage::hint_is_chat() const {
    return chrome_.hint_text() == ComposeHintLine(kSemChat);
}

// 工单 49 观测面：a 区天气部件（图标/温度 chip）的实际可见性——文本缓存
// 非空但部件仍带 HIDDEN 是本票回归形态（对话中重建的主页在对话结束时
// ApplyBandMode 按复位后的 weather_icon_rendered_==-1 误判"无数据"藏文本），
// 渲染级断言须看可见性而非文本缓存。日出落行随 sun_line 空串合法隐藏，不计入。
bool HomePage::weather_widgets_visible() const {
    if (weather_img_ == nullptr || temp_label_ == nullptr) {
        return false;
    }
    return !lv_obj_has_flag(weather_img_, LV_OBJ_FLAG_HIDDEN) &&
           !lv_obj_has_flag(temp_label_, LV_OBJ_FLAG_HIDDEN);
}

void HomePage::PollTimerCb(lv_timer_t* timer) {
    auto* self = static_cast<HomePage*>(lv_timer_get_user_data(timer));
    if (self != nullptr && self->root_ != nullptr &&
        !lv_obj_has_flag(self->root_, LV_OBJ_FLAG_HIDDEN)) {
        self->Refresh();
    }
}

}  // namespace rlcd_ui
