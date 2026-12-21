// 主页仪表盘纯逻辑实现（工单 43）。契约见 home_model.h 头注释。
#include "ui/apps/home_model.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "ui/apps/weather_model.h"  // FormatWeatherTemp（温度文案单一实现）

namespace rlcd_ui {
namespace {

// ==================== 表情映射表（24 命名情绪 → FaceSpec） ====================
//
// 设计纪律（工单 43 表情体系定稿）：
// - 默认无嘴（kNone）；嘴仅出现在必要情绪（开心系/惊讶系/负面系）；
// - 情绪主要靠眼形 + 眼大小 + 视线偏移 + 倾斜区分（Grok bot 极简拟人）；
// - 相近情绪用"眼形 × 嘴形 × 点缀"三维拉开差异（画廊截图肉眼可辨 + 渲染
//   断言像素互异）；
// - 表驱动：情绪名（与 ChatViewModel::EmotionText 的键一致）→ 静态 FaceSpec。

struct FaceEntry {
    const char* emotion;
    FaceSpec spec;
};

// 21 种 xiaozhi 基础情绪 + fear/disgusted/microchip_ai（本仓库 EmotionText 扩展）。
// 顺序 = kFaceEmotions 清单顺序（画廊/断言遍历同源）。
const FaceEntry kFaceTable[] = {
    // neutral 待命：标准胶囊眼、无嘴（体系基准脸）
    {"neutral", {}},
    // happy 开心：胶囊眼微收 + 微笑弧
    {"happy", {.eye_scale = 92, .mouth = MouthStyle::kSmile}},
    // laughing 大笑：∩ 闭眼 + 大张嘴
    {"laughing",
     {.eye = EyeStyle::kArcDown, .eye_scale = 110, .mouth = MouthStyle::kOpen,
      .mouth_scale = 130}},
    // funny 搞笑：∩ 闭眼 + 吐舌 + 笑出泪
    {"funny",
     {.eye = EyeStyle::kArcDown, .mouth = MouthStyle::kTongue,
      .extra = FaceExtra::kTear}},
    // sad 难过：胶囊眼下垂（倒 V 倾斜 + 视线下移）+ 倒弧嘴
    {"sad",
     {.eye_scale = 95, .eye_tilt = -10, .eye_dy = 5, .mouth = MouthStyle::kFrown}},
    // angry 生气：胶囊眼放大 + V 形倾斜 + 大倒弧嘴
    {"angry",
     {.eye_scale = 105, .eye_tilt = 16, .mouth = MouthStyle::kFrown,
      .mouth_scale = 110}},
    // crying 哭泣：∪ 委屈闭眼 + 倒弧嘴 + 泪滴
    {"crying",
     {.eye = EyeStyle::kArcUp, .eye_scale = 110, .mouth = MouthStyle::kFrown,
      .extra = FaceExtra::kTear}},
    // loving 喜爱：∩ 温柔闭眼 + 微笑 + 心心
    {"loving",
     {.eye = EyeStyle::kArcDown, .mouth = MouthStyle::kSmile,
      .extra = FaceExtra::kHeart}},
    // embarrassed 害羞：小胶囊眼视线躲闪 + 短平嘴 + 汗滴
    {"embarrassed",
     {.eye_scale = 75, .eye_dx = 7, .mouth = MouthStyle::kFlat, .mouth_scale = 80,
      .extra = FaceExtra::kSweat}},
    // surprised 惊讶：大圆点眼 + 小圆口
    {"surprised",
     {.eye = EyeStyle::kDot, .eye_scale = 150, .mouth = MouthStyle::kSmallO}},
    // shocked 震惊：特大圆点眼 + 张嘴
    {"shocked",
     {.eye = EyeStyle::kDot, .eye_scale = 180, .mouth = MouthStyle::kOpen,
      .mouth_scale = 120}},
    // thinking 思考：胶囊眼视线朝上偏右、无嘴（默认纪律的留白表情）
    {"thinking", {.eye_scale = 90, .eye_dx = 5, .eye_dy = -8}},
    // winking 眨眼：左眼胶囊 + 右眼 ∩ 闭眼 + 微笑
    {"winking", {.eye_scale = 95, .wink = true, .mouth = MouthStyle::kSmile}},
    // cool 耍酷：横条眼（墨镜意象）+ 平直嘴
    {"cool", {.eye = EyeStyle::kBar, .mouth = MouthStyle::kFlat}},
    // relaxed 放松：∩ 轻闭眼 + 小微笑
    {"relaxed",
     {.eye = EyeStyle::kArcDown, .eye_scale = 90, .mouth = MouthStyle::kSmile,
      .mouth_scale = 85}},
    // delicious 好吃：∩ 满足闭眼 + 吐舌
    {"delicious",
     {.eye = EyeStyle::kArcDown, .mouth = MouthStyle::kTongue}},
    // kissy 亲亲：小胶囊眼嘟近（瞳距收窄）+ 小圆口 + 心心
    {"kissy",
     {.eye_scale = 60, .eye_gap_scale = 70, .mouth = MouthStyle::kSmallO,
      .mouth_scale = 80, .extra = FaceExtra::kHeart}},
    // confident 自信：胶囊眼微抬（视线上移 + 反 V 倾斜）+ 微笑
    {"confident",
     {.eye_tilt = -5, .eye_dy = -3, .mouth = MouthStyle::kSmile,
      .mouth_scale = 105}},
    // sleepy 犯困：下垂横条眼（睡眼）+ 无嘴 + z 睡符
    {"sleepy", {.eye = EyeStyle::kBar, .eye_dy = 10, .extra = FaceExtra::kZzz}},
    // silly 调皮：大小眼（右眼圆点）+ 吐舌 + 微倾斜
    {"silly",
     {.eye_scale = 110, .eye_tilt = 6, .asym_eyes = true,
      .mouth = MouthStyle::kTongue}},
    // confused 困惑：大小眼 + 短平嘴 + 反向倾斜（歪头意象）
    {"confused",
     {.eye_scale = 95, .eye_tilt = -8, .asym_eyes = true, .mouth = MouthStyle::kFlat,
      .mouth_scale = 70}},
    // fear 害怕：小胶囊眼瞪远（瞳距拉大）+ 小倒弧嘴 + 汗滴
    {"fear",
     {.eye_scale = 70, .eye_gap_scale = 125, .mouth = MouthStyle::kFrown,
      .mouth_scale = 70, .extra = FaceExtra::kSweat}},
    // disgusted 嫌弃：斜横条眼（撇嘴眯眼）+ 小倒弧嘴
    {"disgusted",
     {.eye = EyeStyle::kBar, .eye_tilt = 10, .eye_dy = 3, .mouth = MouthStyle::kFrown,
      .mouth_scale = 85}},
    // microchip_ai 就绪：宽瞳距横条眼（机器人意象）+ 长平嘴
    {"microchip_ai",
     {.eye = EyeStyle::kBar, .eye_gap_scale = 120, .mouth = MouthStyle::kFlat,
      .mouth_scale = 120}},
};

constexpr size_t kFaceTableCount = sizeof(kFaceTable) / sizeof(kFaceTable[0]);
static_assert(kFaceTableCount == kFaceEmotionCount, "映射表与情绪清单长度一致");

// 百分比缩放（四舍五入整数；box 尺寸的百分比部件换算）
int Pct(int percent, int box) {
    return (percent * box + 50) / 100;
}

int Clamp(int v, int lo, int hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

// ==================== 状态行注册表（b2 可扩展注册机制） ====================
//
// 新图标即插即用三步（文档见 ui/README §2.18）：
// 1. StatusIconId 加枚举值；2. 本表追加一行（probe = 是否显示；fill = 变体/
//    文本提取）；3. home_page.cc 图标资产映射加一个 case。框架逻辑零改动。

struct StatusIconDef {
    StatusIconId id;
    bool (*probe)(const StatusRowInputs&);  // true = 显示（常驻图标恒 true）
    void (*fill)(const StatusRowInputs&, StatusRowItem*);  // 变体/文本提取
};

bool Always(const StatusRowInputs&) { return true; }

void FillWifi(const StatusRowInputs& in, StatusRowItem* item) {
    switch (in.wifi) {
        case WifiLevel::kOff: item->variant = 0; break;
        case WifiLevel::kLow: item->variant = 1; break;
        case WifiLevel::kGood:
        default: item->variant = 2; break;
    }
}

void FillBattery(const StatusRowInputs& in, StatusRowItem* item) {
    // 充电优先（电池内闪电，PageChrome 同款档位纪律）；未知电量 → 满档外形 + 空文本
    if (in.charging) {
        item->variant = 3;
    } else if (in.battery_percent < 0) {
        item->variant = 2;
    } else if (in.battery_percent >= 70) {
        item->variant = 2;
    } else if (in.battery_percent >= 40) {
        item->variant = 1;
    } else {
        item->variant = 0;
    }
    char buf[16];  // 设备 gcc -Werror=format-truncation：%d 最坏 11 字节 + '%' + NUL
    if (in.battery_percent >= 0) {
        std::snprintf(buf, sizeof(buf), "%d%%", in.battery_percent);
        item->text = buf;
    }
}

bool RecActive(const StatusRowInputs& in) { return in.recorder_active; }
void FillPlain(const StatusRowInputs&, StatusRowItem*) {}

bool WebcfgRunning(const StatusRowInputs& in) { return in.webcfg_running; }
bool PomoActive(const StatusRowInputs& in) { return in.pomodoro_active; }

// 固定顺序 = 常驻在前（wifi/battery），条件在后（rec/webcfg/pomo）
const StatusIconDef kStatusIconTable[] = {
    {StatusIconId::kWifi, Always, FillWifi},
    {StatusIconId::kBattery, Always, FillBattery},
    {StatusIconId::kRecorder, RecActive, FillPlain},
    {StatusIconId::kWebcfg, WebcfgRunning, FillPlain},
    {StatusIconId::kPomodoro, PomoActive, FillPlain},
};

// 电池 % 文本的布局宽度（16px 字体数字 ~9px/字符："100%" = 4 字符 ≈ 36px）
constexpr int kBatteryTextWidth = 36;

}  // namespace

// 星期缩写（全仓唯一星期表，声明见 home_model.h；主页时钟带/PageChrome/
// 主菜单/世界时钟 UTC 行同款消费，pre-v1.2 清理轮去重）
const char* WeekAbbr(int tm_wday) {
    static const char* kWeek[7] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    return (tm_wday >= 0 && tm_wday < 7) ? kWeek[tm_wday] : "---";
}

// ==================== 表情体系 ====================

const char* const kFaceEmotions[] = {
    "neutral", "happy",       "laughing", "funny",     "sad",      "angry",
    "crying",  "loving",      "embarrassed", "surprised", "shocked", "thinking",
    "winking", "cool",        "relaxed",  "delicious", "kissy",    "confident",
    "sleepy",  "silly",       "confused", "fear",      "disgusted", "microchip_ai",
};

const FaceSpec& FaceSpecFor(const char* emotion) {
    if (emotion != nullptr) {
        for (size_t i = 0; i < kFaceTableCount; ++i) {
            if (std::strcmp(kFaceTable[i].emotion, emotion) == 0) {
                return kFaceTable[i].spec;
            }
        }
    }
    return kFaceTable[0].spec;  // 未知/空 → neutral（EmotionText"待命"回退同语义）
}

FaceGeometry FaceGeometryFor(const FaceSpec& spec, int box_size) {
    FaceGeometry g;
    const int box = box_size > 0 ? box_size : 1;

    // 脸板：占满 box，圆角 24%（圆润主体，Grok bot 造型语言）
    g.plate_x = 0;
    g.plate_y = 0;
    g.plate_w = box;
    g.plate_h = box;
    g.plate_radius = Pct(24, box);

    // 眼睛默认几何（百分比设计空间）：
    //   capsule 宽 13% 高 30%；dot 16%×16%；bar 宽 26% 高 8%；arc 宽 24% 高 14%
    //   默认瞳心：x = 32%/68%，y = 42%
    int eye_w = Pct(13, box), eye_h = Pct(30, box);
    switch (spec.eye) {
        case EyeStyle::kDot: eye_w = Pct(16, box); eye_h = eye_w; break;
        case EyeStyle::kBar: eye_w = Pct(26, box); eye_h = Pct(8, box); break;
        case EyeStyle::kArcDown:
        case EyeStyle::kArcUp: eye_w = Pct(24, box); eye_h = Pct(14, box); break;
        case EyeStyle::kCapsule:
        default: break;
    }
    // eye_scale 缩放（围绕瞳心）
    const int sw = std::max(1, Pct(spec.eye_scale, eye_w));
    const int sh = std::max(1, Pct(spec.eye_scale, eye_h));
    // 瞳心（默认 32%/68% → gap_scale 围绕 50% 收放 → 视线偏移 dx/dy）
    const int base_l = Pct(32, box);
    const int base_r = Pct(68, box);
    const int half = box / 2;
    int cl = half + ((base_l - half) * spec.eye_gap_scale) / 100 + Pct(spec.eye_dx, box);
    int cr = half + ((base_r - half) * spec.eye_gap_scale) / 100 + Pct(spec.eye_dx, box);
    int cy = Pct(42, box) + Pct(spec.eye_dy, box);
    cl = Clamp(cl, sw / 2 + 1, box - sw / 2 - 1);
    cr = Clamp(cr, sw / 2 + 1, box - sw / 2 - 1);
    cy = Clamp(cy, sh / 2 + 1, box - sh / 2 - 1);

    g.eye_lw = sw;
    g.eye_lh = sh;
    g.eye_lx = cl - sw / 2;
    g.eye_ly = cy - sh / 2;
    // 右眼默认与左眼同尺寸；asym（大小眼）时右眼 = 圆点 60% 尺寸
    g.eye_rw = sw;
    g.eye_rh = sh;
    if (spec.asym_eyes) {
        g.eye_rw = std::max(2, Pct(60, sw));
        g.eye_rh = g.eye_rw;
    }
    g.eye_rx = cr - g.eye_rw / 2;
    g.eye_ry = cy - g.eye_rh / 2;
    g.eye_tilt = spec.eye_tilt;
    g.eye_wink = spec.wink;
    g.eye_asym = spec.asym_eyes;

    // 嘴（默认无 → w=0）：位置 y = 72% 中心，宽度按嘴形
    if (spec.mouth != MouthStyle::kNone) {
        int mw = Pct(30, box);
        int mh = Pct(14, box);
        switch (spec.mouth) {
            case MouthStyle::kSmile:
            case MouthStyle::kFrown: mh = Pct(12, box); break;
            case MouthStyle::kOpen: mw = Pct(26, box); mh = Pct(20, box); break;
            case MouthStyle::kFlat: mw = Pct(22, box); mh = std::max(2, Pct(4, box)); break;
            case MouthStyle::kSmallO: mw = Pct(12, box); mh = mw; break;
            case MouthStyle::kTongue: mw = Pct(26, box); mh = Pct(14, box); break;
            case MouthStyle::kNone:
            default: break;
        }
        mw = std::max(2, Pct(spec.mouth_scale, mw));
        mh = std::max(2, Pct(spec.mouth_scale, mh));
        g.mouth_w = mw;
        g.mouth_h = mh;
        g.mouth_x = Clamp(box / 2 - mw / 2, 1, box - mw - 1);
        g.mouth_y = Clamp(Pct(72, box) - mh / 2, 1, box - mh - 1);
        if (spec.mouth == MouthStyle::kTongue) {
            // 舌头：嘴下方中央的小胶囊（探出嘴底 40%）
            g.mouth_tongue = true;
            g.tongue_w = std::max(2, mw / 2);
            g.tongue_h = std::max(2, Pct(40, mh));
            g.tongue_x = g.mouth_x + (mw - g.tongue_w) / 2;
            g.tongue_y = Clamp(g.mouth_y + mh - g.tongue_h / 3, 1, box - g.tongue_h - 1);
        }
    }

    // 点缀：泪滴 = 左眼下外角；汗滴 = 右上额角；z/心 = 右上角
    if (spec.extra != FaceExtra::kNone) {
        int size = Pct(10, box);
        int ex = 0, ey = 0;
        switch (spec.extra) {
            case FaceExtra::kTear:
                size = std::max(2, Pct(9, box));
                ex = g.eye_lx - size / 2;
                ey = g.eye_ly + g.eye_lh + Pct(2, box);
                break;
            case FaceExtra::kSweat:
                size = std::max(2, Pct(9, box));
                ex = box - Pct(18, box);
                ey = Pct(10, box);
                break;
            case FaceExtra::kZzz:
            case FaceExtra::kHeart:
            default:
                size = std::max(3, Pct(14, box));
                ex = box - size - Pct(4, box);
                ey = Pct(6, box);
                break;
        }
        g.extra_size = size;
        g.extra_x = Clamp(ex, 0, box - size);
        g.extra_y = Clamp(ey, 0, box - size);
    }
    return g;
}

// ==================== 布局几何 ====================

int Combo1Geometry::CenterTop(bool chat_mode) {
    return chat_mode ? HomeGeometry::kChatBandH + 1 : HomeGeometry::kIdleBandH + 1;
}

int Combo1Geometry::ScheduleHeaderY(bool chat_mode) {
    return CenterTop(chat_mode) + (chat_mode ? 2 : 1);
}

int Combo1Geometry::ScheduleRowY(bool chat_mode, size_t row) {
    return ScheduleHeaderY(chat_mode) + kHeaderH + static_cast<int>(row) * kRowH;
}

int Combo1Geometry::MemoHeaderY(bool chat_mode) {
    return ScheduleRowY(chat_mode, kScheduleRows) + 2;
}

int Combo1Geometry::MemoRowY(bool chat_mode, size_t row) {
    return MemoHeaderY(chat_mode) + kHeaderH + static_cast<int>(row) * kRowH;
}

int Combo1Geometry::MemoOverflowY(bool chat_mode) {
    const size_t rows = chat_mode ? kMemoRowsChat : kMemoRowsIdle;
    return MemoRowY(chat_mode, rows);
}

int Combo1Geometry::FaceY(bool chat_mode) {
    if (chat_mode) {
        return CenterTop(true) + 4;  // 对话态：96px 头像顶置
    }
    // 空闲态：64px 头像在中央区垂直居中
    const int area_h = HomeGeometry::kCenterBottom - CenterTop(false);
    return CenterTop(false) + (area_h - HomeGeometry::kFaceSmall) / 2;
}

int Combo1Geometry::FaceX(bool chat_mode) {
    if (chat_mode) {
        return 8;
    }
    return (HomeGeometry::kSplitX - HomeGeometry::kFaceSmall) / 2;
}

int Combo1Geometry::StatusTextX() { return 112; }

int Combo1Geometry::StatusTextY(bool chat_mode) {
    return chat_mode ? CenterTop(true) + 18 : 0;
}

int Combo1Geometry::EmotionTextY(bool chat_mode) {
    return chat_mode ? CenterTop(true) + 46 : 0;  // 47 R2 行高栅格 +2（Unifont 墨迹守恒）
}

int Combo1Geometry::TranscriptY(bool chat_mode) {
    return chat_mode ? CenterTop(true) + 110 : 0;  // 47 R2 行高栅格 +2
}

// ==================== 时钟带文案 ====================

HomeClockTexts ComposeClockTexts(const struct tm& t, bool time_synced,
                                 const WeatherNow& weather) {
    HomeClockTexts out;
    out.time_synced = time_synced;

    // 天气部件（两态共用）：现象 + 温度 / 日出日落
    if (weather.valid) {
        std::string chip;
        if (!weather.text.empty()) {
            chip = weather.text + " ";
        }
        chip += FormatWeatherTemp(weather.temp_c);
        out.weather_chip = chip;
        out.temp_chip = FormatWeatherTemp(weather.temp_c);  // 工单 52 纯温度 chip
        // 工单 48 R2 终选：Unifont 箭头文字行（↑/↓ = font_wc_uni16 增补字形）
        if (!weather.sunrise.empty()) {
            out.sun_line += "↑" + weather.sunrise;
        }
        if (!weather.sunset.empty()) {
            if (!out.sun_line.empty()) {
                out.sun_line += " ";
            }
            out.sun_line += "↓" + weather.sunset;
        }
    }

    char buf[64];
    if (time_synced) {
        std::snprintf(buf, sizeof(buf), "%02d:%02d", t.tm_hour, t.tm_min);
        out.big_time = buf;
        std::snprintf(buf, sizeof(buf), "%s %04d-%02d-%02d", WeekAbbr(t.tm_wday),
                      t.tm_year + 1900, t.tm_mon + 1, t.tm_mday);
        out.date_line = buf;
        // 对话态单行："14:30 Sun 12-13 晴 25°"
        std::snprintf(buf, sizeof(buf), "%02d:%02d %s %02d-%02d", t.tm_hour, t.tm_min,
                      WeekAbbr(t.tm_wday), t.tm_mon + 1, t.tm_mday);
        out.small_line = buf;
        if (!out.weather_chip.empty()) {
            out.small_line += " " + out.weather_chip;
        }
    } else {
        out.big_time = "--:--";
        out.date_line = "----/--/--";
        out.small_line = "--:-- --- --/--";
        if (!out.weather_chip.empty()) {
            out.small_line += " " + out.weather_chip;
        }
    }
    return out;
}

HomeClockTexts ComposeClockTextsUnsynced(const WeatherNow& weather) {
    struct tm t {};
    return ComposeClockTexts(t, false, weather);
}

// ==================== 横幅多指标格（工单 52） ====================

std::string WindDirCompass(const std::string& dir_cn) {
    // QWeather windDir 中文八向 + "无风向"；最长匹配优先（"东南风" 含 "南风" 子串，
    // 故双字向在前）。未知/空 → ""（页面退化为仅风速或隐藏格）。
    static const struct {
        const char* cn;
        const char* compass;
    } kMap[] = {
        {"东南", "SE"}, {"东北", "NE"}, {"西南", "SW"}, {"西北", "NW"},
        {"北", "N"}, {"南", "S"}, {"东", "E"}, {"西", "W"},
    };
    for (const auto& e : kMap) {
        if (dir_cn.find(e.cn) != std::string::npos) {
            return e.compass;
        }
    }
    return "";
}

int MaxPopToday(const std::vector<WeatherHour>& hours) {
    int max_pop = -1;
    for (const WeatherHour& h : hours) {
        if (h.pop > max_pop) {
            max_pop = h.pop;
        }
    }
    return max_pop;
}

HomeBandCells ComposeHomeBandCells(const WeatherNow& now,
                                   const WeatherForecastDay* today, int pop_today) {
    HomeBandCells c;
    char buf[24];
    if (now.valid) {
        std::snprintf(buf, sizeof(buf), "%s", FormatWeatherTemp(now.feels_like_c).c_str());
        c.feels = buf;  // "24°"（体感与实况同格式化；图标承载语义）
        if (now.humidity_percent >= 0) {
            std::snprintf(buf, sizeof(buf), "%d%%", now.humidity_percent);
            c.humidity = buf;
        }
        if (now.uv_index >= 0) {
            std::snprintf(buf, sizeof(buf), "UV%d", now.uv_index);
            c.uv = buf;
        }
        const std::string compass = WindDirCompass(now.wind_dir);
        const bool has_speed = now.wind_speed_kmh >= 0.0f;
        if (!compass.empty() && has_speed) {
            std::snprintf(buf, sizeof(buf), "%s%d", compass.c_str(),
                          static_cast<int>(std::lroundf(now.wind_speed_kmh)));
            c.wind = buf;
        } else if (!compass.empty()) {
            c.wind = compass;
        } else if (has_speed) {
            const int spd = static_cast<int>(std::lroundf(now.wind_speed_kmh));
            std::snprintf(buf, sizeof(buf), "%d", spd);
            c.wind = buf;  // 无风向：仅风速（风图标承载语义）
        }
        // 工单 53：气压/能见度/云量（单位标注 hPa/km/%；无中文标签纪律；
        // 缺字段 → 空串，页面逐项隐藏——52 降级先例同款）
        if (now.pressure_hpa >= 0) {
            std::snprintf(buf, sizeof(buf), "%dhPa", now.pressure_hpa);
            c.pressure = buf;
        }
        if (now.visibility_km >= 0) {
            std::snprintf(buf, sizeof(buf), "%dkm", now.visibility_km);
            c.visibility = buf;
        }
        if (now.cloud_percent >= 0) {
            std::snprintf(buf, sizeof(buf), "%d%%", now.cloud_percent);
            c.cloud = buf;
        }
    }
    if (pop_today >= 0) {
        std::snprintf(buf, sizeof(buf), "%d%%", pop_today);
        c.pop = buf;
    }
    if (today != nullptr && today->year > 0) {
        c.range = FormatWeatherTemp(today->temp_min_c) + "/" +
                  FormatWeatherTemp(today->temp_max_c);  // "8/15°"（° 仅尾缀）
    }
    return c;
}

// ==================== b2 图标状态行 ====================

std::vector<StatusRowItem> ComposeStatusRow(const StatusRowInputs& inputs) {
    std::vector<StatusRowItem> row;
    for (const StatusIconDef& def : kStatusIconTable) {
        if (!def.probe(inputs)) {
            continue;  // 条件图标：仅运行时出现
        }
        StatusRowItem item;
        item.icon = def.id;
        def.fill(inputs, &item);
        row.push_back(item);
    }
    return row;
}

int StatusRowWidth(const std::vector<StatusRowItem>& items) {
    int w = 0;
    for (const StatusRowItem& item : items) {
        if (w > 0) {
            w += HomeGeometry::kStatusIconGap;
        }
        w += HomeGeometry::kStatusIconSize;
        if (!item.text.empty()) {
            w += 2 + kBatteryTextWidth;  // 图标 + 间隙 + % 文本
        }
    }
    return w;
}

// ==================== 组合规则引擎 ====================

HomeRuleDecision HomeRuleSelect(const HomeRuleInputs& inputs, const HomeRuleParams& params) {
    HomeRuleDecision decision;
    decision.combination_id = params.default_combination != nullptr
                                  ? params.default_combination
                                  : kHomeComboDashboard;
    // 优先级层（工单 43）：对话进行中 > imminent 日程 > 默认组合
    if (params.chat_layer_enabled && inputs.chat_active) {
        decision.mode = HomeCenterMode::kChat;
        return decision;
    }
    if (params.imminent_layer_enabled && inputs.has_imminent) {
        decision.mode = HomeCenterMode::kImminent;
        return decision;
    }
    decision.mode = HomeCenterMode::kDefault;
    return decision;
}

bool HasImminentSchedule(const std::vector<CalendarEvent>& events, const CalendarNow& now) {
    // 复用月历时间窗契约：接下来 3 条（升序滤过期）内有 IsImminent 命中即真
    const std::vector<size_t> upcoming =
        CalendarModel::UpcomingIndices(events, now, CalendarModel::kUpcomingCount);
    for (size_t idx : upcoming) {
        if (idx < events.size() && CalendarModel::IsImminent(events[idx], now)) {
            return true;
        }
    }
    return false;
}

}  // namespace rlcd_ui
