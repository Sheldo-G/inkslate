// 天气 App 页渲染（工单 12 创建；工单 44 v2 五段紧凑布局）。
// 布局/键位/降级契约见 weather_page.h 头注释。
// 字体复用固件已链接的 font_puhui_16_4 + alibaba_puhui_48 + font_hint_5x7（体积零增长）。
#include "ui/apps/weather_page.h"

#include <cstdio>

LV_FONT_DECLARE(font_uni16_global);  // 工单 47 R2：全局 Unifont
LV_FONT_DECLARE(alibaba_puhui_48);
LV_IMAGE_DECLARE(ui_img_weather_clear);
LV_IMAGE_DECLARE(ui_img_weather_partly);
LV_IMAGE_DECLARE(ui_img_weather_overcast);
LV_IMAGE_DECLARE(ui_img_weather_rain);
LV_IMAGE_DECLARE(ui_img_weather_snow);
LV_IMAGE_DECLARE(ui_img_weather_fog);
// 反色变体（工单 44）：黑图形/白背景，① 反色状态栏区实况行专用
LV_IMAGE_DECLARE(ui_img_weather_clear_inv);
LV_IMAGE_DECLARE(ui_img_weather_partly_inv);
LV_IMAGE_DECLARE(ui_img_weather_overcast_inv);
LV_IMAGE_DECLARE(ui_img_weather_rain_inv);
LV_IMAGE_DECLARE(ui_img_weather_snow_inv);
LV_IMAGE_DECLARE(ui_img_weather_fog_inv);
// 图标化指标格 12×10 黑-on-白（工单 48 R2 终选头部；generate_metric_icons.py——
// 日出/日落按指标图标风格语言重设计（太阳穹顶+地平线+箭头、2px 地平线），
// 湿度水滴/UV 太阳/风掠线 R1 同款；经 generate_weather_icons.py emit_c(inverted=True) 管线）
LV_IMAGE_DECLARE(ui_img_met_humidity_inv);
LV_IMAGE_DECLARE(ui_img_met_uv_inv);
LV_IMAGE_DECLARE(ui_img_met_wind_inv);
LV_IMAGE_DECLARE(ui_img_sunrise_inv);
LV_IMAGE_DECLARE(ui_img_sunset_inv);

namespace rlcd_ui {
namespace {

// 布局常量（400×300；契约图见 weather_page.h）。
// 工单 48 R2 终选头部整合（用户批注选定 R1 候选①）：① 反色头部区 y0..95
// （chrome 栏 y0..23 + 白底头部行 y24..95）→ ② 5 列预报 y98..199 → ③ 折线图
// y202..287 → ④ 提示行 y289..299（PageChrome）。旧独立增强行（44 ②）撤销，
// 信息图标化并入头部右区指标格。
constexpr int kNowBlockY = 24, kNowBlockH = 72;   // ① 白底头部行（与状态栏视觉一体）
constexpr int kNowIconX = 8, kNowIconY = 10;      // 头部行内相对坐标（48px 反色图标）
constexpr int kTempX = 62, kTempY = 3;            // 48px 大温度（黑字）
constexpr int kStampX = 200, kStampY = 2, kStampW = 194;  // 更新戳（右对齐，六态最长形态）
constexpr int kTextX = 152, kTextY = 26, kTextW = 74;     // 天气现象文案（中列）
constexpr int kFeelsX = 152, kFeelsY = 48, kFeelsW = 76;  // 体感（中列第二行）
// 图标化指标格（相对坐标；label = icon + (+14,-3)；顺序 湿度/UV/风/日出/日落）：
// 行1 y46..62 = 湿度 | UV；行2 y70..86 = 风 | 日出日落竖对（右列跨两行）
constexpr int kMetX[5] = {232, 290, 232, 344, 344};
constexpr int kMetY[5] = {25, 25, 49, 25, 49};
constexpr int kMetW[5] = {38, 36, 66, 40, 40};
constexpr int kDayY = 98;                         // ② 5 列：星期
constexpr int kColIconY = 115;                    //        图标（48px）
constexpr int kTempsY = 166;                      //        "高温/低温"合并行
constexpr int kFtY = 183;                         //        现象文案
constexpr int kColW = 80;
constexpr int kIconSize = 48;
constexpr int kChartX = 4, kChartY = 202, kChartW = 392, kChartH = 86;  // ③ 折线图区
// 归属行（工单 59 R4 二次批注裁决）：撤 R2 头部底边带 B 位，迁至 chrome 底部
// 快捷键提示带右端（PageChrome 归属行，"By QWeather" 静态文案右对齐贴屏幕下
// 边缘）——本页只驱动显隐门控（RefreshAll：数据态 && attributions 非空）。

// 点阵图标 → 资产（inverted=true 走反色变体，① 白底实况行用）
const lv_image_dsc_t* IconImage(WeatherIcon icon, bool inverted) {
    switch (icon) {
        case WeatherIcon::kClear:
            return inverted ? &ui_img_weather_clear_inv : &ui_img_weather_clear;
        case WeatherIcon::kPartly:
            return inverted ? &ui_img_weather_partly_inv : &ui_img_weather_partly;
        case WeatherIcon::kRain:
            return inverted ? &ui_img_weather_rain_inv : &ui_img_weather_rain;
        case WeatherIcon::kSnow:
            return inverted ? &ui_img_weather_snow_inv : &ui_img_weather_snow;
        case WeatherIcon::kFog:
            return inverted ? &ui_img_weather_fog_inv : &ui_img_weather_fog;
        case WeatherIcon::kOvercast:
        default:
            return inverted ? &ui_img_weather_overcast_inv : &ui_img_weather_overcast;
    }
}

// 黑字 label（① 反色状态栏区专用；页面其余部分白字黑底）
lv_obj_t* MakeBlackLabel(lv_obj_t* parent, int x, int y, int w, int h,
                         const lv_font_t* font, bool right_align) {
    lv_obj_t* label = lv_label_create(parent);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, lv_color_black(), 0);
    lv_obj_set_pos(label, x, y);
    if (w > 0) {
        lv_obj_set_size(label, w, h);
        lv_label_set_long_mode(label, LV_LABEL_LONG_CLIP);
    }
    if (right_align) {
        lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_RIGHT, 0);
    }
    lv_label_set_text(label, " ");
    return label;
}

lv_obj_t* MakeLabel(lv_obj_t* parent, int x, int y, int w, int h,
                    const lv_font_t* font, bool right_align, bool center_align) {
    lv_obj_t* label = lv_label_create(parent);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, lv_color_white(), 0);
    lv_obj_set_pos(label, x, y);
    if (w > 0) {
        lv_obj_set_size(label, w, h);
        lv_label_set_long_mode(label, LV_LABEL_LONG_CLIP);
    }
    if (right_align) {
        lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_RIGHT, 0);
    } else if (center_align) {
        lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    }
    lv_label_set_text(label, " ");
    return label;
}

lv_obj_t* MakeIcon(lv_obj_t* parent, int x, int y) {
    lv_obj_t* img = lv_image_create(parent);
    lv_obj_set_pos(img, x, y);
    return img;
}

}  // namespace

void WeatherPage::Build(lv_obj_t* parent) {
    root_ = lv_obj_create(parent);
    lv_obj_set_size(root_, 400, 300);
    lv_obj_set_pos(root_, 0, 0);
    lv_obj_set_style_bg_opa(root_, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(root_, lv_color_black(), 0);
    lv_obj_set_style_border_width(root_, 0, 0);
    lv_obj_set_style_pad_all(root_, 0, 0);
    lv_obj_remove_flag(root_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(root_, LV_OBJ_FLAG_HIDDEN);

    // ---- ① 反色状态栏区下半：白底实况行（与 chrome 白栏 y0..23 视觉一体）----
    now_block_ = lv_obj_create(root_);
    lv_obj_set_size(now_block_, 400, kNowBlockH);
    lv_obj_set_pos(now_block_, 0, kNowBlockY);
    lv_obj_set_style_bg_opa(now_block_, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(now_block_, lv_color_white(), 0);
    lv_obj_set_style_border_width(now_block_, 0, 0);
    lv_obj_set_style_radius(now_block_, 0, 0);
    lv_obj_set_style_pad_all(now_block_, 0, 0);
    lv_obj_remove_flag(now_block_, LV_OBJ_FLAG_SCROLLABLE);

    now_icon_img_ = MakeIcon(now_block_, kNowIconX, kNowIconY);
    lv_image_set_src(now_icon_img_, IconImage(WeatherIcon::kOvercast, true));
    temp_label_ = MakeBlackLabel(now_block_, kTempX, kTempY, 112, 52, &alibaba_puhui_48, false);
    status_label_ = MakeBlackLabel(now_block_, kStampX, kStampY, kStampW, 20,
                                   &font_uni16_global, true);
    text_label_ = MakeBlackLabel(now_block_, kTextX, kTextY, kTextW, 20,
                                 &font_uni16_global, false);
    feels_label_ = MakeBlackLabel(now_block_, kFeelsX, kFeelsY, kFeelsW, 20,
                                  &font_uni16_global, false);

    // 工单 48 R2 终选：图标化指标格（湿度/UV/风/日出/日落；逐项缺数据逐项
    // 隐藏；顺序 = met_* 数组下标契约；label = icon + (+14,-3)）
    {
        const lv_image_dsc_t* met_assets[5] = {
            &ui_img_met_humidity_inv, &ui_img_met_uv_inv, &ui_img_met_wind_inv,
            &ui_img_sunrise_inv, &ui_img_sunset_inv,
        };
        for (int i = 0; i < 5; ++i) {
            met_icons_[i] = lv_image_create(now_block_);
            lv_image_set_src(met_icons_[i], met_assets[i]);
            lv_obj_set_pos(met_icons_[i], kMetX[i], kMetY[i]);
            lv_obj_add_flag(met_icons_[i], LV_OBJ_FLAG_HIDDEN);
            met_labels_[i] = MakeBlackLabel(now_block_, kMetX[i] + 14, kMetY[i] - 3,
                                            kMetW[i], 16, &font_uni16_global, false);
            lv_obj_add_flag(met_labels_[i], LV_OBJ_FLAG_HIDDEN);
        }
    }

    // ---- ② 5 列预报（星期/图标/高低温合并行/现象文案）----
    for (int i = 0; i < kCols; ++i) {
        const int x0 = i * kColW;
        day_labels_[i] = MakeLabel(root_, x0, kDayY, kColW, 16, &font_uni16_global, false, true);
        col_icon_imgs_[i] = MakeIcon(root_, x0 + (kColW - kIconSize) / 2, kColIconY);
        lv_image_set_src(col_icon_imgs_[i], IconImage(WeatherIcon::kOvercast, false));
        temps_labels_[i] =
            MakeLabel(root_, x0, kTempsY, kColW, 17, &font_uni16_global, false, true);
        ft_labels_[i] = MakeLabel(root_, x0, kFtY, kColW, 17, &font_uni16_global, false, true);
    }

    // ---- ③ 24h 折线图区（HourChart 组件；无数据自动隐藏；绘图区 52px）----
    chart_.Build(root_, kChartX, kChartY, kChartW, kChartH);

    // ---- 引导/降级模式（居中四行）----
    guide_title_ = MakeLabel(root_, 0, 110, 400, 26, &font_uni16_global, false, true);
    guide_l1_ = MakeLabel(root_, 0, 150, 400, 20, &font_uni16_global, false, true);
    guide_l2_ = MakeLabel(root_, 0, 174, 400, 20, &font_uni16_global, false, true);
    guide_l3_ = MakeLabel(root_, 0, 198, 400, 20, &font_uni16_global, false, true);

    SetMode(true);  // 初始引导态，OnEnter 首次刷新后按状态切换

    // 工单 46：反色状态栏（中区=城市 kCustom，工单 44 ①）+ 5×7 提示行（最后构建盖内容上）
    chrome_.SetCenterMode(PageChrome::Center::kCustom);
    chrome_.Build(root_, kPageId, kSem);
}

void WeatherPage::OnEnter() {
    if (root_ == nullptr) {
        return;
    }
    lv_obj_remove_flag(root_, LV_OBJ_FLAG_HIDDEN);
    RefreshAll();
    // 进页即触发一次后台拉取（无数据且已配置时；有数据走 30 分钟周期）
    if (ctx_.weather != nullptr && status_ == WeatherStatus::kNoData) {
        ctx_.weather->RequestRefresh();
    }
}

void WeatherPage::OnLeave() {
    if (root_ != nullptr) {
        lv_obj_add_flag(root_, LV_OBJ_FLAG_HIDDEN);
    }
}

// 工单 23 常驻内存预算：销毁整棵对象树（实况行/分隔线/图标随树级联释放，点阵
// 资产是静态常量不占堆）。全部"文本不变不写"缓存必须清空——否则重建后 SetLabel
// 全部跳过，页面留白；guide_visible_ 复位为 Build 初始引导态，保证 SetMode
// 的"状态相同即跳过"判定与全新页面一致（渲染测试 14.3 抓该回归）。
bool WeatherPage::Destroy() {
    if (root_ != nullptr) {
        lv_obj_delete(root_);
        root_ = nullptr;
    }
    now_block_ = nullptr;
    now_icon_img_ = nullptr;
    temp_label_ = nullptr;
    status_label_ = nullptr;
    text_label_ = nullptr;
    feels_label_ = nullptr;
    for (int i = 0; i < 5; ++i) {
        met_icons_[i] = nullptr;
        met_labels_[i] = nullptr;
    }
    for (int i = 0; i < kCols; ++i) {
        day_labels_[i] = nullptr;
        col_icon_imgs_[i] = nullptr;
        temps_labels_[i] = nullptr;
        ft_labels_[i] = nullptr;
    }
    guide_title_ = nullptr;
    guide_l1_ = nullptr;
    guide_l2_ = nullptr;
    guide_l3_ = nullptr;
    chart_.Destroy();

    city_cache_.clear();
    status_cache_.clear();
    temp_cache_.clear();
    feels_cache_.clear();
    text_cache_.clear();
    for (int i = 0; i < 5; ++i) {
        met_cache_[i].clear();
    }
    metrics_cache_ = WeatherMetricCells{};
    for (int i = 0; i < kCols; ++i) {
        day_cache_[i].clear();
        temps_cache_[i].clear();
        ft_cache_[i].clear();
    }
    guide_t_cache_.clear();
    guide_1_cache_.clear();
    guide_2_cache_.clear();
    guide_3_cache_.clear();
    guide_visible_ = true;  // 与全新 Build 的初始引导态一致
    chrome_.Destroy();
    return true;
}

bool WeatherPage::OnKey(const KeyEvent& key) {
    // KEY 长按 = 手动刷新（spec 用户故事 19 屏上等价入口；提示行 "Hold K refresh"）
    if (key.key == Key::kUser && key.action == KeyAction::kLongPress) {
        if (ctx_.weather != nullptr) {
            ctx_.weather->RequestRefresh();
        }
        return true;
    }
    return false;  // BOOT 长按=兜底返回、BOOT 双击=AI 对话
}

void WeatherPage::OnRedraw() {
    chrome_.Refresh();  // 工单 46：状态栏三区刷新
    RefreshAll();       // 1Hz：文本不变不写 label（局部失效；折线图标记分钟级移动）
}

void WeatherPage::SetMode(bool guide) {
    if (guide_visible_ == guide) {
        return;
    }
    guide_visible_ = guide;
    lv_obj_t* data_widgets[] = {now_block_};  // 指标格随 now_block_ 级联显隐
    for (lv_obj_t* w : data_widgets) {
        if (w == nullptr) continue;
        if (guide) lv_obj_add_flag(w, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_remove_flag(w, LV_OBJ_FLAG_HIDDEN);
    }
    for (int i = 0; i < kCols; ++i) {
        lv_obj_t* w[] = {day_labels_[i], col_icon_imgs_[i], temps_labels_[i], ft_labels_[i]};
        for (lv_obj_t* c : w) {
            if (c == nullptr) continue;
            if (guide) lv_obj_add_flag(c, LV_OBJ_FLAG_HIDDEN);
            else lv_obj_remove_flag(c, LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (guide) {
        chart_.SetVisible(false);  // 引导态不显示折线图（数据模式由 Update 决定）
    }
    lv_obj_t* guide_widgets[] = {guide_title_, guide_l1_, guide_l2_, guide_l3_};
    for (lv_obj_t* w : guide_widgets) {
        if (w == nullptr) continue;
        if (guide) lv_obj_remove_flag(w, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(w, LV_OBJ_FLAG_HIDDEN);
    }
}

void WeatherPage::SetLabel(lv_obj_t* label, const std::string& text, std::string* cache) {
    if (label == nullptr) return;
    if (*cache == text) return;  // 文本不变不写 label：避免无谓脏区/整屏推送
    *cache = text;
    lv_label_set_text(label, text.empty() ? " " : text.c_str());
}

void WeatherPage::RefreshAll() {
    WeatherNow now;
    std::vector<WeatherForecastDay> forecast;
    std::vector<WeatherHour> hourly;
    bool configured = true;
    bool refreshing = false;
    if (ctx_.weather != nullptr) {
        now = ctx_.weather->GetNow();
        forecast = ctx_.weather->GetForecast();
        hourly = ctx_.weather->GetHourly();  // 工单 44：空 = 24h 不可用 → 折线图隐藏
        configured = ctx_.weather->IsConfigured();
        refreshing = ctx_.weather->IsRefreshing();
    }

    // 墙钟快照（工单 40：一次读取，更新戳/age/预报列偏移/折线图当前标记共用）。
    // 时区偏移由本地挂钟字段与 UnixSeconds 的差值反推（取整到分钟，容忍两次读秒
    // 间 1s 漂移）；不依赖非标准 tm_gmtoff——MSVC struct tm 无此字段，三端源码同一。
    int64_t now_unix = -1;  // <0 = 墙钟未同步（更新戳走 HH:MM 兜底、age=-1）
    int tz_offset = 0;
    int ty = 0, tm = 0, td = 0;
    int now_hour = -1, now_minute = -1;  // 折线图当前时刻标记（未同步 → 隐藏）
    bool have_today = false;
    if (ctx_.clock != nullptr && ctx_.clock->IsTimeSynced()) {
        now_unix = ctx_.clock->UnixSeconds();
        struct tm lt {};
        if (ctx_.clock->GetLocalTime(&lt)) {
            ty = lt.tm_year + 1900;
            tm = lt.tm_mon + 1;
            td = lt.tm_mday;
            now_hour = lt.tm_hour;
            now_minute = lt.tm_min;
            have_today = true;
            const int64_t local_as_utc =
                static_cast<int64_t>(EpochDaysFromDate(ty, tm, td)) * 86400 +
                lt.tm_hour * 3600 + lt.tm_min * 60 + lt.tm_sec;
            const int64_t diff = local_as_utc - now_unix;
            tz_offset = static_cast<int>((diff >= 0 ? (diff + 30) / 60 : (diff - 30) / 60) * 60);
        }
    }

    // 数据年龄：fetched_unix 与墙钟差；墙钟未同步/未知 → -1
    int64_t age = -1;
    if (now.fetched_unix > 0 && now_unix >= 0) {
        age = now_unix - now.fetched_unix;
        if (age < 0) age = -1;
    }
    status_ = ClassifyWeatherStatus(now.valid, configured, age);

    // 归属行门控（工单 59 R4，chrome hint 带右端）：数据态（kLive/kStale——缓存
    // 数据照常显示则归因照常伴随）&& attributions 非空（AI 覆盖写入无归因 →
    // 隐藏，不 false attribution）；引导/kNoData 态 false。逻辑态未变短路，
    // 1Hz 调用零脏区（分钟跳字 flush 基线不回退）。
    chrome_.SetAttributionVisible((status_ == WeatherStatus::kLive ||
                                   status_ == WeatherStatus::kStale) &&
                                  !now.attribution.empty());

    // 城市（chrome 中区 kCustom；引导态回退配置城市）
    const std::string city = now.city.empty()
                                 ? (ctx_.settings != nullptr
                                        ? WeatherCityOr(ctx_.settings)
                                        : std::string(kWeatherDefaultCity))
                                 : now.city;
    if (city_cache_ != city) {
        city_cache_ = city;
        chrome_.SetCenterText(city.c_str());  // 工单 44 ①：城市迁入状态栏中区
    }

    if (status_ == WeatherStatus::kUnconfigured) {
        SetMode(true);
        SetLabel(guide_title_, "天气未配置", &guide_t_cache_);
        SetLabel(guide_l1_, "请在 Web 配置页填写和风 Key 与 Host", &guide_1_cache_);
        SetLabel(guide_l2_, "串口输入 webcfg on 后手机扫码进入", &guide_2_cache_);
        SetLabel(guide_l3_, "或让小智调用 self.weather.update 写入", &guide_3_cache_);
        return;
    }
    if (status_ == WeatherStatus::kNoData) {
        SetMode(true);
        SetLabel(guide_title_, refreshing ? "正在获取天气…" : "天气暂不可用", &guide_t_cache_);
        SetLabel(guide_l1_, "城市：" + city, &guide_1_cache_);
        SetLabel(guide_l2_, "KEY 长按手动刷新", &guide_2_cache_);
        SetLabel(guide_l3_, configured ? "网络恢复后 30 分钟自动重试" : "", &guide_3_cache_);
        return;
    }

    // ---- 数据模式（kLive / kStale：缓存照常显示 + 更新标记） ----
    SetMode(false);
    std::string status_text;
    if (refreshing) {
        status_text = "更新中…";
    } else {
        status_text = FormatWeatherStamp(now.fetched_unix, now_unix, tz_offset,
                                         now.update_time.c_str());
    }
    SetLabel(status_label_, status_text, &status_cache_);

    now_icon_ = (now.icon_code >= 0) ? WeatherIconFromCode(now.icon_code)
                                     : WeatherIconFromText(now.text.c_str());
    if (now_icon_img_ != nullptr) {
        lv_image_set_src(now_icon_img_, IconImage(now_icon_, true));  // 白底 → 反色变体
    }
    SetLabel(temp_label_, FormatWeatherTemp(now.temp_c), &temp_cache_);
    SetLabel(text_label_, now.text, &text_cache_);
    SetLabel(feels_label_, "体感 " + FormatWeatherTemp(now.feels_like_c), &feels_cache_);
    // 工单 48 R2 终选：图标化指标格（逐项缺数据逐项隐藏；"--" 占位只用于
    // 湿度/UV/风，日出日落空串即隐藏——布局不跳动纪律保留）
    metrics_cache_ = ComposeWeatherMetrics(now);
    {
        const std::string cells[5] = {metrics_cache_.humidity, metrics_cache_.uv,
                                      metrics_cache_.wind, metrics_cache_.sunrise,
                                      metrics_cache_.sunset};
        for (int i = 0; i < 5; ++i) {
            SetLabel(met_labels_[i], cells[i], &met_cache_[i]);
            const bool vis = !cells[i].empty();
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

    // 今天日期（预报列星期偏移基准）；墙钟未同步 → 偏移按 0 起算仅显示星期
    const int today_days = have_today ? EpochDaysFromDate(ty, tm, td) : 0;

    for (int i = 0; i < kCols; ++i) {
        if (i >= static_cast<int>(forecast.size())) {
            col_icons_[i] = WeatherIcon::kOvercast;
            SetLabel(day_labels_[i], "", &day_cache_[i]);
            SetLabel(temps_labels_[i], "", &temps_cache_[i]);
            SetLabel(ft_labels_[i], "", &ft_cache_[i]);
            continue;
        }
        const WeatherForecastDay& d = forecast[static_cast<size_t>(i)];
        col_icons_[i] = (d.icon_code >= 0) ? WeatherIconFromCode(d.icon_code)
                                           : WeatherIconFromText(d.text_day.c_str());
        if (col_icon_imgs_[i] != nullptr) {
            lv_image_set_src(col_icon_imgs_[i], IconImage(col_icons_[i], false));
        }
        int offset = i;  // 缓存跨零点/数据缺口时按日期实算偏移
        if (have_today && d.year > 0) {
            offset = EpochDaysFromDate(d.year, d.month, d.day) - today_days;
        }
        const int weekday = (d.year > 0) ? WeekdayFromDate(d.year, d.month, d.day) : -1;
        SetLabel(day_labels_[i], FormatForecastWeekday(offset, weekday), &day_cache_[i]);
        // 高低温合并行（工单 44 高度压缩："14°/8°"）
        SetLabel(temps_labels_[i],
                 FormatWeatherTemp(d.temp_max_c) + "/" + FormatWeatherTemp(d.temp_min_c),
                 &temps_cache_[i]);
        SetLabel(ft_labels_[i], d.text_day, &ft_cache_[i]);
    }

    // 24h 折线图（数据为空自动隐藏；标记随分钟 tick，组件内"变化才写"）
    chart_.Update(hourly, now_hour, now_minute);
}

// ---------- 测试观测面 ----------

std::string WeatherPage::day_text(int col) const {
    return (col >= 0 && col < kCols) ? day_cache_[col] : std::string();
}
std::string WeatherPage::temps_text(int col) const {
    return (col >= 0 && col < kCols) ? temps_cache_[col] : std::string();
}
std::string WeatherPage::ftext(int col) const {
    return (col >= 0 && col < kCols) ? ft_cache_[col] : std::string();
}
WeatherIcon WeatherPage::col_icon(int col) const {
    return (col >= 0 && col < kCols) ? col_icons_[col] : WeatherIcon::kOvercast;
}

}  // namespace rlcd_ui
