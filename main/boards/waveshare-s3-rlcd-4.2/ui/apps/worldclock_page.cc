// 世界时钟页渲染（工单 11；工单 45 v2：昼夜晨昏线地图 + 三城市列 + UTC 行）。
// 布局/键位/刷新策略契约见 worldclock_page.h 头注释。
// 字体复用固件已链接的 font_uni16_global（体积零增长，与 hello/listdemo/menu/settings 同款）。
// 昼夜合成 = worldclock_model 纯函数（ComposeNightMap，宿主已断言）+ lv_canvas
// 运行时缓冲（pics 页同模式：stride 运行时计算、改缓冲后 invalidate；真机大块
// 自动落 PSRAM，内存红线不占内部 SRAM）。
#include "ui/apps/worldclock_page.h"

#include <cstdio>
#include <cstring>

LV_FONT_DECLARE(font_uni16_global);  // 工单 47 R2：全局 Unifont
LV_FONT_DECLARE(font_uni16_global);  // 工单 47 B1：统一全局 Unifont 资产
// 工单 45 R3：GNU Unifont 16 子集 1bpp（底部信息区）
LV_IMAGE_DECLARE(ui_img_world_map);
// 工单 45 R2：出/落/昼长 12×10 白-on-黑小图标（scripts/generate_wc_sun_icons.py）
LV_IMAGE_DECLARE(ui_img_wc_sunrise);
LV_IMAGE_DECLARE(ui_img_wc_sunset);
LV_IMAGE_DECLARE(ui_img_wc_daylen);

namespace rlcd_ui {
namespace {

constexpr int kSepY = kMapHeight;      // 分隔线 y（地图下沿）
constexpr int kMarkerSize = 7;         // 城市标点直径（反白圆点+黑描边）
constexpr int kIconDY = 3;             // 10px 图标在 16px 行内垂直居中偏移
// 底部三城市列几何（工单 45 R3：删日期行、出/落分行、行距 22px 放宽）
constexpr int kColX[3] = {4, 136, 268};
constexpr int kColW = 128;
constexpr int kRowName = 162;   // h20（PuHui 城市名）
constexpr int kRowTime = 186;   // h16（Unifont）
constexpr int kRowSr = 208;     // h16
constexpr int kRowSs = 230;     // h16
constexpr int kRowLen = 252;    // h16
constexpr int kUtcY = 272;      // h16

lv_obj_t* MakeCellLabel(lv_obj_t* parent, int x, int y, int w, int h,
                        const lv_font_t* font, lv_text_align_t align) {
    lv_obj_t* label = lv_label_create(parent);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, lv_color_white(), 0);
    lv_obj_set_size(label, w, h);
    lv_obj_set_pos(label, x, y);
    lv_obj_set_style_text_align(label, align, 0);
    lv_label_set_long_mode(label, LV_LABEL_LONG_CLIP);
    lv_label_set_text(label, " ");  // 清 LVGL 默认 "Text"（空文案靠缓存跳过）
    return label;
}

lv_obj_t* MakeIcon(lv_obj_t* parent, const lv_image_dsc_t* src, int x, int y) {
    lv_obj_t* img = lv_image_create(parent);
    lv_image_set_src(img, src);
    lv_obj_set_pos(img, x, y);
    return img;
}

}  // namespace

void WorldClockPage::Build(lv_obj_t* parent) {
    root_ = lv_obj_create(parent);
    lv_obj_set_size(root_, 400, 300);
    lv_obj_set_pos(root_, 0, 0);
    lv_obj_set_style_bg_opa(root_, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(root_, lv_color_black(), 0);
    lv_obj_set_style_border_width(root_, 0, 0);
    lv_obj_set_style_pad_all(root_, 0, 0);
    lv_obj_remove_flag(root_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(root_, LV_OBJ_FLAG_HIDDEN);

    // 昼夜合成画布（工单 45）：底图资产 + 夜半球点状抖动 → RGB565 运行时缓冲。
    // stride 运行时计算（pics 页 canvas 同模式），真机大块自动落 PSRAM。
    map_stride_ = static_cast<int>(
        lv_draw_buf_width_to_stride(kMapWidth, LV_COLOR_FORMAT_RGB565));
    map_buf_.assign(static_cast<size_t>(map_stride_) * kMapHeight, 0);
    map_canvas_ = lv_canvas_create(root_);
    lv_canvas_set_buffer(map_canvas_, map_buf_.data(), kMapWidth, kMapHeight,
                         LV_COLOR_FORMAT_RGB565);
    lv_obj_set_pos(map_canvas_, 0, 0);

    // 三城市标点：反白圆点 + 黑描边（昼夜两区都可读：白盘在黑海洋/夜点阵上
    // 醒目，黑描边把它从白陆地上分离；标点下另有底图静区，见 kQuietRadius）。
    for (int i = 0; i < 3; ++i) {
        lv_obj_t* m = lv_obj_create(root_);
        lv_obj_set_size(m, kMarkerSize, kMarkerSize);
        lv_obj_set_style_radius(m, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(m, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(m, lv_color_white(), 0);
        lv_obj_set_style_border_width(m, 1, 0);
        lv_obj_set_style_border_color(m, lv_color_black(), 0);
        lv_obj_set_style_pad_all(m, 0, 0);
        lv_obj_remove_flag(m, LV_OBJ_FLAG_SCROLLABLE);
        markers_[i] = m;
    }

    // 地图/底部信息区分隔线
    lv_obj_t* sep = lv_obj_create(root_);
    lv_obj_set_size(sep, 400, 1);
    lv_obj_set_pos(sep, 0, kSepY);
    lv_obj_set_style_bg_opa(sep, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(sep, lv_color_white(), 0);
    lv_obj_set_style_border_width(sep, 0, 0);
    lv_obj_set_style_pad_all(sep, 0, 0);
    lv_obj_remove_flag(sep, LV_OBJ_FLAG_SCROLLABLE);

    // 三城市列（工单 45 R3：删日期行、出/落各占一行、行距 22px；除城市名外
    // 全 Unifont 1bpp）：
    //   行1 城市名（PuHui，用户配置保留中文）/ 行2 HH:MM + DST /
    //   行3 [出图标]HH:MM（极区/无效整行 POLAR DAY/POLAR NIGHT/--）/
    //   行4 [落图标]HH:MM / 行5 [昼长图标]HH:MM + UTC 偏移
    for (int i = 0; i < 3; ++i) {
        const int x = kColX[i];
        name_labels_[i] = MakeCellLabel(root_, x, kRowName, kColW, 20,
                                        &font_uni16_global, LV_TEXT_ALIGN_LEFT);
        time_labels_[i] = MakeCellLabel(root_, x, kRowTime, 44, 16,
                                        &font_uni16_global, LV_TEXT_ALIGN_LEFT);
        dst_labels_[i] = MakeCellLabel(root_, x + 48, kRowTime, 40, 16,
                                       &font_uni16_global, LV_TEXT_ALIGN_LEFT);
        sr_imgs_[i] = MakeIcon(root_, &ui_img_wc_sunrise, x, kRowSr + kIconDY);
        sr_labels_[i] = MakeCellLabel(root_, x + 14, kRowSr, 44, 16,
                                      &font_uni16_global, LV_TEXT_ALIGN_LEFT);
        ss_imgs_[i] = MakeIcon(root_, &ui_img_wc_sunset, x, kRowSs + kIconDY);
        ss_labels_[i] = MakeCellLabel(root_, x + 14, kRowSs, 44, 16,
                                      &font_uni16_global, LV_TEXT_ALIGN_LEFT);
        span_labels_[i] = MakeCellLabel(root_, x, kRowSr, kColW, 16,
                                        &font_uni16_global, LV_TEXT_ALIGN_LEFT);
        lv_obj_add_flag(span_labels_[i], LV_OBJ_FLAG_HIDDEN);  // 正常态隐藏
        dl_imgs_[i] = MakeIcon(root_, &ui_img_wc_daylen, x, kRowLen + kIconDY);
        len_labels_[i] = MakeCellLabel(root_, x + 14, kRowLen, 44, 16,
                                       &font_uni16_global, LV_TEXT_ALIGN_LEFT);
        offset_labels_[i] = MakeCellLabel(root_, x + 58, kRowLen, 70, 16,
                                          &font_uni16_global, LV_TEXT_ALIGN_LEFT);
    }

    // UTC 行（Unifont 居中，y272..287）
    utc_label_ = MakeCellLabel(root_, 0, kUtcY, 400, 16, &font_uni16_global,
                               LV_TEXT_ALIGN_CENTER);

    // 首帧合成：标点位置 + 昼夜叠加（未同步 = 纯底图）
    RefreshMarkers();
    RefreshDayNight(true);

    // 工单 46：反色状态栏（盖在地图顶端北极洋面区）+ 5×7 提示行。最后构建=最上层。
    chrome_.Build(root_, kPageId, kSem);
}

void WorldClockPage::OnEnter() {
    if (root_ == nullptr) {
        return;
    }
    model_.Reload();  // 外部（MCP/串口/Web）可能改过城市，重进即读回
    lv_obj_remove_flag(root_, LV_OBJ_FLAG_HIDDEN);
    RefreshMarkers();
    RefreshTimes(false);
    RefreshDayNight(true);  // 离开期间时刻可能跳变，强制重合成
}

void WorldClockPage::OnLeave() {
    if (root_ != nullptr) {
        lv_obj_add_flag(root_, LV_OBJ_FLAG_HIDDEN);
    }
}

// 工单 23 常驻内存预算：销毁对象树 + 释放昼夜合成缓冲（~125KB，页面存活期
// 持有）。全部"文本不变不写"渲染缓存必须清空——否则重建后 SetLabel 比对旧
// 缓存全部跳过，底部信息区整片空白（渲染测试 14.2 抓该回归）。
bool WorldClockPage::Destroy() {
    if (root_ != nullptr) {
        lv_obj_delete(root_);
        root_ = nullptr;
    }
    map_canvas_ = nullptr;
    map_buf_.clear();
    map_buf_.shrink_to_fit();
    map_stride_ = 0;
    last_daynight_stamp_ = INT64_MIN;
    night_active_ = false;
    for (int i = 0; i < 3; ++i) {
        markers_[i] = nullptr;
        name_labels_[i] = nullptr;
        time_labels_[i] = nullptr;
        dst_labels_[i] = nullptr;
        sr_imgs_[i] = nullptr;
        sr_labels_[i] = nullptr;
        ss_imgs_[i] = nullptr;
        ss_labels_[i] = nullptr;
        span_labels_[i] = nullptr;
        dl_imgs_[i] = nullptr;
        len_labels_[i] = nullptr;
        offset_labels_[i] = nullptr;
        name_cache_[i].clear();
        time_cache_[i].clear();
        dst_cache_[i].clear();
        sr_cache_[i].clear();
        ss_cache_[i].clear();
        span_cache_[i].clear();
        len_cache_[i].clear();
        offset_cache_[i].clear();
        sun_row_normal_[i] = true;  // 视图态复位：重建后按数据重套显隐
    }
    dl_icon_visible_ = true;
    utc_label_ = nullptr;
    utc_cache_.clear();
    chrome_.Destroy();
    return true;
}

bool WorldClockPage::OnKey(const KeyEvent&) {
    return false;  // 全不消费：BOOT 长按=兜底返回、BOOT 双击=AI 对话
}

void WorldClockPage::OnRedraw() {
    chrome_.Refresh();       // 工单 46：状态栏三区刷新
    RefreshTimes(false);     // 1Hz：分钟跳字只写变化的 label（局部失效）
    RefreshDayNight(false);  // 工单 45：分钟戳变化才重合成昼夜地图
}

void WorldClockPage::ReloadCities() {
    model_.Reload();
    RefreshMarkers();
    RefreshTimes(false);
    RefreshDayNight(true);  // 静区随标点移动，强制重合成
}

// ---------- 刷新 ----------

void WorldClockPage::SetLabel(lv_obj_t* label, const std::string& text,
                              std::string* cache) {
    if (label == nullptr) return;
    if (*cache == text) return;  // 文本不变不写 label：避免无谓脏区/整屏推送
    *cache = text;
    lv_label_set_text(label, text.empty() ? " " : text.c_str());
}

void WorldClockPage::RefreshMarkers() {
    for (int i = 0; i < 3; ++i) {
        const WorldCity* c = model_.city(static_cast<size_t>(i));
        marker_points_[i] = ProjectLatLon(c->lat, c->lon);
        if (markers_[i] != nullptr) {
            lv_obj_set_pos(markers_[i], marker_points_[i].x - kMarkerSize / 2,
                           marker_points_[i].y - kMarkerSize / 2);
        }
    }
}

void WorldClockPage::RefreshDayNight(bool force) {
    if (map_canvas_ == nullptr || map_buf_.empty()) return;
    const bool synced = (ctx_.clock != nullptr) && ctx_.clock->IsTimeSynced();
    const int64_t utc = (ctx_.clock != nullptr) ? ctx_.clock->UnixSeconds() : 0;
    // 分钟戳：未同步 = -1（纯底图降级，不叠加昼夜——无可信时刻）
    const int64_t stamp = synced ? (utc / 60) : -1;
    if (!force && stamp == last_daynight_stamp_) return;
    last_daynight_stamp_ = stamp;
    night_active_ = synced;

    const uint8_t* base = ui_img_world_map.data;
    if (synced) {
        const DayNightState st = ComputeDayNight(utc);
        ComposeNightMap(st, base, map_buf_.data(), map_stride_,
                        marker_points_, 3, kQuietRadius);
    } else {
        // 纯底图：逐行拷回（stride 可能不同）
        for (int y = 0; y < kMapHeight; ++y) {
            std::memcpy(map_buf_.data() + static_cast<size_t>(y) * map_stride_,
                        base + static_cast<size_t>(y) * kMapWidth * 2,
                        static_cast<size_t>(kMapWidth) * 2);
        }
    }
    lv_obj_invalidate(map_canvas_);
}

void WorldClockPage::SetSunRowMode(int slot, bool normal) {
    if (slot < 0 || slot > 2 || sun_row_normal_[slot] == normal) return;
    sun_row_normal_[slot] = normal;
    lv_obj_t* combo[4] = {sr_imgs_[slot], sr_labels_[slot], ss_imgs_[slot],
                          ss_labels_[slot]};
    for (lv_obj_t* o : combo) {
        if (o == nullptr) continue;
        if (normal) lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
    }
    if (span_labels_[slot] != nullptr) {
        if (normal) lv_obj_add_flag(span_labels_[slot], LV_OBJ_FLAG_HIDDEN);
        else lv_obj_remove_flag(span_labels_[slot], LV_OBJ_FLAG_HIDDEN);
    }
}

void WorldClockPage::SetDaylenIconVisible(bool visible) {
    if (dl_icon_visible_ == visible) return;
    dl_icon_visible_ = visible;
    for (int i = 0; i < 3; ++i) {
        if (dl_imgs_[i] == nullptr) continue;
        if (visible) lv_obj_remove_flag(dl_imgs_[i], LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(dl_imgs_[i], LV_OBJ_FLAG_HIDDEN);
    }
}

void WorldClockPage::RefreshTimes(bool force) {
    if (force) {
        for (int i = 0; i < 3; ++i) {
            name_cache_[i].clear();
            time_cache_[i].clear();
            dst_cache_[i].clear();
            sr_cache_[i].clear();
            ss_cache_[i].clear();
            span_cache_[i].clear();
            len_cache_[i].clear();
            offset_cache_[i].clear();
        }
        utc_cache_.clear();
    }
    const bool synced = (ctx_.clock != nullptr) && ctx_.clock->IsTimeSynced();
    const int64_t utc = (ctx_.clock != nullptr) ? ctx_.clock->UnixSeconds() : 0;
    for (int i = 0; i < 3; ++i) {
        const WorldCity* c = model_.city(static_cast<size_t>(i));
        SetLabel(name_labels_[i], c->zh, &name_cache_[i]);  // 城市名保留中文（用户配置）
        if (!synced) {
            // 降级语义（工单 11 交付物 7 + 工单 45 R2 全英文）：NTP/RTC 未同步 →
            // 时间列 "Syncing"，天文/UTC 行 "--"
            SetLabel(time_labels_[i], "Syncing", &time_cache_[i]);
            SetLabel(dst_labels_[i], "", &dst_cache_[i]);
            SetLabel(offset_labels_[i], "", &offset_cache_[i]);
            SetLabel(sr_labels_[i], "", &sr_cache_[i]);
            SetLabel(ss_labels_[i], "", &ss_cache_[i]);
            SetLabel(span_labels_[i], "--", &span_cache_[i]);
            SetLabel(len_labels_[i], "--", &len_cache_[i]);
            SetSunRowMode(i, false);
            continue;
        }
        const PosixTz::LocalTime lt = WorldClockModel::CityLocalTime(*c, utc);
        SetLabel(time_labels_[i], WorldClockModel::FormatTime(lt), &time_cache_[i]);
        SetLabel(dst_labels_[i], lt.dst ? "DST" : "", &dst_cache_[i]);
        SetLabel(offset_labels_[i], WorldClockModel::FormatUtcOffset(*c, utc),
                 &offset_cache_[i]);
        // 工单 45 R3：出/落各占一行 = 图标 + 纯数字（本地天文计算，零 API）
        const CitySunInfo sun = WorldClockModel::CitySunInfoFor(*c, utc);
        SetLabel(sr_labels_[i], WorldClockModel::FormatSunrise(sun), &sr_cache_[i]);
        SetLabel(ss_labels_[i], WorldClockModel::FormatSunset(sun), &ss_cache_[i]);
        SetLabel(span_labels_[i], WorldClockModel::FormatSunSpan(sun),
                 &span_cache_[i]);
        SetLabel(len_labels_[i], WorldClockModel::FormatDayLength(sun),
                 &len_cache_[i]);
        SetSunRowMode(i, !sun.polar_day && !sun.polar_night);
    }
    SetDaylenIconVisible(synced);
    if (!synced) {
        SetLabel(utc_label_, "UTC --", &utc_cache_);
    } else {
        SetLabel(utc_label_, "UTC " + WorldClockModel::FormatUtcLine(utc),
                 &utc_cache_);
    }
}

// ---------- 测试观测面 ----------

std::string WorldClockPage::time_text(int slot) const {
    return (slot >= 0 && slot < 3) ? time_cache_[slot] : std::string();
}
std::string WorldClockPage::dst_text(int slot) const {
    return (slot >= 0 && slot < 3) ? dst_cache_[slot] : std::string();
}
std::string WorldClockPage::offset_text(int slot) const {
    return (slot >= 0 && slot < 3) ? offset_cache_[slot] : std::string();
}
std::string WorldClockPage::sun_text(int slot) const {
    if (slot < 0 || slot > 2) return std::string();
    if (!span_cache_[slot].empty()) return span_cache_[slot];  // POLAR DAY/-- 兜底
    return sr_cache_[slot] + " " + ss_cache_[slot];             // "04:46 19:46"
}
std::string WorldClockPage::daylen_text(int slot) const {
    return (slot >= 0 && slot < 3) ? len_cache_[slot] : std::string();
}
std::string WorldClockPage::utc_text() const {
    return utc_cache_;
}
MapPoint WorldClockPage::marker_point(int slot) const {
    return (slot >= 0 && slot < 3) ? marker_points_[slot] : MapPoint();
}

}  // namespace rlcd_ui
