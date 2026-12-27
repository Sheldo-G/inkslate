#ifndef RLCD_UI_APPS_HOME_MODEL_H
#define RLCD_UI_APPS_HOME_MODEL_H

#include <cstdint>
#include <ctime>
#include <string>
#include <vector>

#include "ui/apps/calendar_model.h"
#include "ui/framework/services.h"

namespace rlcd_ui {

// ==================== 主页仪表盘纯逻辑模型（工单 43） ====================
//
// 主页 = AI 对话页升格的四段式信息仪表盘（启动默认页 / 常驻根页 / 对话页）：
//   a. 顶部时钟带（两态：空闲大钟态 / 对话单行小态）
//   c. 中央左右两区（组合架构，本轮 = 组合 1 "dashboard"：左 AI 头像+对话文字 /
//      右 日程 3 条 + 备忘列表）
//   b2. 图标状态行（常驻 WiFi/电池 + 条件 录音/webcfg/番茄钟；可扩展注册机制）
//   b1. 底部 5×7 英文提示行（PageChrome，工单 46 组件；主页隐藏其反色状态栏）
//
// 本文件收敛全部可宿主断言的纯逻辑：Grok 风表情体系（21+3 情绪映射表 +
// 几何纯函数）、时钟带文案组合、图标状态行组合、组合规则引擎（优先级层 +
// 参数层接口）。渲染在 apps/home_page.cc / apps/face_view.cc /
// apps/home_combination.cc（架构文档见 ui/README §2.18"如何新增组合"）。
//
// 无 LVGL / 硬件依赖（纯标准库），宿主断言见 ui/tests/test_framework.cc。

// ==================== 1. Grok 风表情体系（用户指定参照：圆润主体 + 胶囊眼睛） ====================
//
// 造型语言（工单 43 定稿）：圆角矩形脸 + 胶囊眼睛；**默认无嘴**；绝大多数情绪
// 靠眼形/眼大小/视线偏移区分；嘴仅出现在必要情绪（开心/大笑/惊讶等）。
// 主页弃用旧 emoji 资产管线（twemoji），表情全部由 FaceView 按 FaceSpec 以
// LVGL 图元实时绘制（大小两尺寸同一体系：对话态 96px / 空闲态 64px）。
//
// 情绪覆盖面 = ChatViewModel::EmotionText 的全部 24 个命名情绪（xiaozhi 21 种
// 基础情绪 + fear/disgusted/microchip_ai 三个本仓库扩展）；未知/空情绪回退
// neutral 规格（与 EmotionText 的"待命"回退同语义）。

// 眼形（左右对称绘制；wink/asym 例外见 FaceSpec）
enum class EyeStyle : uint8_t {
    kCapsule = 0,  // 竖直胶囊眼（默认，Grok bot 标志性造型）
    kDot,          // 圆点眼（惊讶/震惊放大用）
    kBar,          // 横条眼（耍酷/犯困/嫌弃/机器人——眯眼或睡眼）
    kArcDown,      // ∩ 形闭眼（大笑/喜爱/放松——开心到眯眼）
    kArcUp,        // ∪ 形闭眼（哭泣——委屈闭眼）
};

// 嘴形（默认无嘴；仅必要情绪出现）
enum class MouthStyle : uint8_t {
    kNone = 0,  // 无嘴（默认纪律）
    kSmile,     // ∪ 微笑弧
    kFrown,     // ∩ 倒弧（难过/生气/害怕）
    kOpen,      // 张嘴（实心圆角矩形：大笑/震惊）
    kFlat,      // 平直短线（耍酷/机器人/嫌弃）
    kSmallO,    // 小圆口（惊讶/亲亲）
    kTongue,    // 张嘴 + 舌头（搞笑/调皮/好吃）
};

// 点缀（少量情绪专用，保持极简）
enum class FaceExtra : uint8_t {
    kNone = 0,
    kTear,   // 眼角泪滴（哭泣/笑出泪）
    kSweat,  // 额角汗滴（害羞/害怕）
    kZzz,    // "z" 睡符（犯困）
    kHeart,  // 小心心（喜爱/亲亲）
};

// 表情规格（纯数据；FaceSpecFor 映射表输出，FaceView/FaceGeometryFor 消费）
struct FaceSpec {
    EyeStyle eye = EyeStyle::kCapsule;
    int eye_scale = 100;      // 眼睛尺寸 %（相对该眼形默认尺寸）
    int eye_tilt = 0;         // 倾斜 deg；左眼 +tilt / 右眼 -tilt 镜像（生气 V / 难过倒 V）
    int eye_dx = 0;           // 双眼视线水平偏移 %（脸宽百分比；害羞/思考看向一侧）
    int eye_dy = 0;           // 双眼视线垂直偏移 %
    int eye_gap_scale = 100;  // 瞳距 %（>100 瞪大Spacing：害怕；<100 嘟眼：亲亲）
    bool wink = false;        // 右眼改画 ∩ 闭眼（眨眼）
    bool asym_eyes = false;   // 右眼改画圆点（困惑/调皮的大小眼）
    MouthStyle mouth = MouthStyle::kNone;
    int mouth_scale = 100;    // 嘴部尺寸 %
    FaceExtra extra = FaceExtra::kNone;
};

// 情绪名 → 表情规格（24 命名情绪映射表 + 未知回退 neutral）。
// 返回静态对象引用，任意线程安全（只读）。
const FaceSpec& FaceSpecFor(const char* emotion);

// 全情绪清单（画廊截图/宿主断言遍历用；与映射表同源，含 microchip_ai）。
extern const char* const kFaceEmotions[];
constexpr size_t kFaceEmotionCount = 24;

// 脸部几何（FaceGeometryFor 输出；FaceView 按此摆放 LVGL 图元，宿主可断言）。
// 全部坐标相对 box 左上角，恒在 [0, box_size] 内（越界钳位，纯整数运算）。
struct FaceGeometry {
    int plate_x = 0, plate_y = 0, plate_w = 0, plate_h = 0;  // 脸板（圆角矩形）
    int plate_radius = 0;
    // 左右眼包围盒（capsule/dot/bar = 实心形状；arc = 弧线绘制区）
    int eye_lx = 0, eye_ly = 0, eye_lw = 0, eye_lh = 0;
    int eye_rx = 0, eye_ry = 0, eye_rw = 0, eye_rh = 0;
    int eye_tilt = 0;         // deg（左眼 +tilt 右眼 -tilt）
    bool eye_wink = false;    // 右眼 = ∩ 闭眼
    bool eye_asym = false;    // 右眼 = 圆点
    // 嘴包围盒（kNone → mouth_w = 0）
    int mouth_x = 0, mouth_y = 0, mouth_w = 0, mouth_h = 0;
    bool mouth_tongue = false;  // kTongue：嘴下方附加舌头小胶囊
    int tongue_x = 0, tongue_y = 0, tongue_w = 0, tongue_h = 0;
    // 点缀（kNone → extra_size = 0）
    int extra_x = 0, extra_y = 0, extra_size = 0;
};

// box_size = 脸所在正方形边长（px；对话态 96 / 空闲态 64，任意正整数）。
// 纯函数、全整数运算（百分比 × box / 100，四舍五入），大小两尺寸同一体系。
FaceGeometry FaceGeometryFor(const FaceSpec& spec, int box_size);

// ==================== 2. 四段式布局几何（400×300；页面/组合/测试共用契约） ====================

struct HomeGeometry {
    static constexpr int kScreenW = 400;
    static constexpr int kScreenH = 300;

    // a. 时钟带两态（含底部分隔线 1px；中区顶 = 带高 + 1）
    static constexpr int kIdleBandH = 137;  // 大钟态：64px 时间 + 信息行 + 天气行
    static constexpr int kChatBandH = 21;   // 对话态：单行 16px
    // 大钟态内部（工单 52 R2 终排 = 候选①时钟左置+右指标格阵；带高预算
    // 64+16+48+16=144 > 138 的几何前提与三候选取舍见工单 48/52 Comments）：
    //   顶部 padding 14 + 时间 64px 左对齐 / 左列 日期+日出落（Unifont 两行）/
    //   右区 x200.. 行1 图标+温度 chip / 行2·行3 指标格 + 现象 label
    static constexpr int kBigTimeX = 12;
    static constexpr int kBigTimeY = 14;
    static constexpr int kBigTimeW = 180;
    static constexpr int kDateX = 12;          // 日期 Unifont 左列第二行
    static constexpr int kDateY = 83;
    static constexpr int kDateW = 120;
    static constexpr int kSunX = 12;           // 日出落 Unifont 左列第三行
    static constexpr int kSunY = 104;
    static constexpr int kSunW = 110;
    static constexpr int kWeatherY = 14;       // 48px 反色图标（右区行1）
    static constexpr int kWeatherIconX = 200;
    static constexpr int kTempX = 255;         // 温度 chip（47 R2 原生 32px 变体，只含温度）
    static constexpr int kTempY = 22;          // 47 R2 行高栅格 +2（旧 ×2 变换墨迹守恒）
    static constexpr int kPhenX = 322;         // 现象中文 label（工单 53 R2 固化：行1 chip
    static constexpr int kPhenY = 28;          // 右侧让位位；内容数据；3×3 格阵腾出行3）
    static constexpr int kPhenW = 70;

    // c. 中央区（组合渲染区；底 = b2 行顶 - 1）
    static constexpr int kCenterBottom = 264;
    static constexpr int kSplitX = 192;        // 左右列分隔竖线 x
    static constexpr int kLeftX = 0;
    static constexpr int kLeftW = 191;         // 左列宽（0..190）
    static constexpr int kRightX = 194;        // 右列起点（193 = 分隔线右侧留白）
    static constexpr int kRightW = 206;        // 右列宽（194..399）

    // 组合 1 左列（相对中央区顶的偏移由 mode 决定，见 CombinationGeometry）
    static constexpr int kFaceBig = 96;        // 对话态头像边长
    static constexpr int kFaceSmall = 64;      // 空闲态头像边长

    // b2. 图标状态行（无闪烁；图标 20×20 A8，与主菜单图标同纪律）
    static constexpr int kStatusRowY = 265;
    static constexpr int kStatusRowH = 24;
    static constexpr int kStatusIconSize = 20;
    static constexpr int kStatusIconGap = 8;   // 图标间距
    static constexpr int kStatusRowX0 = 8;     // 行起点

    // b1. 提示行 = PageChrome（kHintY 289，工单 46 契约）
};

// 组合 1（dashboard）中区几何：两 mode 的行位置表（页面与组合实现共用；
// 渲染断言按此表逐行核对像素带）。右列两态**行数不同**（空闲 2 行备忘 /
// 对话 5 行——时钟带收缩让出的空间），但日程+备忘语义与顺序不变（Q6-A）。
struct Combo1Geometry {
    // 中央区顶（mode 决定）：空闲 = kIdleBandH+1 = 138；对话 = kChatBandH+1 = 22
    static int CenterTop(bool chat_mode);

    // 右列（x = HomeGeometry::kRightX 起，行高 18，表头 16）
    static constexpr int kRowH = 18;
    static constexpr int kHeaderH = 16;
    static constexpr size_t kScheduleRows = 3;                     // 日程最近 3 条
    static constexpr size_t kMemoRowsIdle = 2;                     // 空闲备忘行数
    static constexpr size_t kMemoRowsChat = 5;                     // 对话备忘行数
    // 各段相对中央区顶的 y 偏移（空闲/对话两套，保证对话态利用多出的空间）
    static int ScheduleHeaderY(bool chat_mode);
    static int ScheduleRowY(bool chat_mode, size_t row);   // 0..2
    static int MemoHeaderY(bool chat_mode);
    static int MemoRowY(bool chat_mode, size_t row);       // 0..4（空闲仅 0..1 可见）
    static int MemoOverflowY(bool chat_mode);              // "+N" 汇总行（无则隐藏）

    // 左列
    static int FaceY(bool chat_mode);      // 头像 y（对话 96px 顶置 / 空闲 64px 居中）
    static int FaceX(bool chat_mode);
    static int StatusTextX();              // 对话态：状态大字 x（头像右侧）
    static int StatusTextY(bool chat_mode);
    static int EmotionTextY(bool chat_mode);
    static int TranscriptY(bool chat_mode);  // 对话文字区顶（空闲态隐藏）
    static constexpr int kTranscriptH = 132;
};

// ==================== 3. 时钟带文案组合（a 区两态；纯函数） ====================

// 英文星期缩写（Sun..Sat；越界 "---"）。**全仓唯一星期表**（pre-v1.2 清理轮
// 去重）：主页时钟带 / PageChrome 状态栏 / 主菜单状态栏 / 世界时钟 UTC 行同款消费。
const char* WeekAbbr(int tm_wday);

struct HomeClockTexts {
    bool time_synced = false;
    std::string big_time;    // 大钟态 HH:MM（未同步 "--:--"）
    std::string date_line;   // 大钟态 "Sun 2026-12-13"（未同步 "--- ----/--"）
    std::string weather_chip;  // 大钟态天气图标旁温度文案 "晴 25°"（无数据 ""）
    // 工单 52：纯温度 chip "25°"（候选布局把现象文案拆到独立 label，chip 只留温度）
    std::string temp_chip;
    // 大钟态日出日落行（工单 48 R2 终选：Unifont 箭头文字形态 "↑06:32 ↓17:45"——
    // 用户 R2 批注选定候选①两行分置但日出落改文字；font_wc_uni16 1bpp 逐像素
    // 精确，规避 PuHui 细边侵蚀；缺字段逐项省略，全缺 "" 页面隐藏该行）
    std::string sun_line;
    std::string small_line;  // 对话态单行 "14:30 Sun 12-13 晴 25°"
};

// tm = 本地时间（ClockProvider::GetLocalTime）；weather = WeatherProvider 缓存快照
//（只读缓存，遵守 ui/README §2.2）。星期缩写英文（PageChrome 同款表）。
HomeClockTexts ComposeClockTexts(const struct tm& t, bool time_synced,
                                 const WeatherNow& weather);

// 墙钟未同步时的降级占位（与 PageChrome "--:--" 同纪律）
HomeClockTexts ComposeClockTextsUnsynced(const WeatherNow& weather);

// ==================== 3b. 横幅多指标格（工单 52：当日天气数值上横幅） ====================
//
// 数据源映射（WeatherProvider 现有只读缓存，零新 API 字段/零阻塞调用，§2.2；
// 工单 58 起端点为天气 API v1，字段经解析层换算后契约不变）：
//   feels    = now.feels_like_c          （v1 current feelsLike.value，工单 12 已解析）
//   humidity = now.humidity_percent      （current humidity [0,1]→%，工单 12 已解析）
//   uv       = now.uv_index              （v1 current uvIndex 直填——工单 58 撤销
//                                         v7"借 7d 今日条目回填"路径）
//   wind     = now.wind_dir+wind_speed   （current wind.direction.compass 经解析层
//                                         映射中文八向 + wind.speed m/s→km/h；中文
//                                         风向经 WindDirCompass 转罗盘缩写——指标
//                                         标签无中文纪律，45/48 先例）
//   pop      = 24h 逐小时 pop 的当日峰值 （v1 hourly precipitation.probability
//                                         [0,1]→%，工单 44 已解析；MaxPopToday
//                                         纯函数聚合）
//   range    = forecast[0] temp_min/max  （v1 daily 今日条 temperatureMin/Max.value
//                                         全全天，工单 12 已解析）
//   sun      = now.sunrise/sunset        （daily 今日条 astro.* 回填；↑/↓ Unifont 文字行）
//   pressure = now.pressure_hpa          （v1 current pressure.value 海平面 hPa，
//                                         工单 53 解析）
//   vis      = now.visibility_km         （current visibility 米→km，工单 53）
//   cloud    = now.cloud_percent         （current cloudCover [0,1]→%，工单 53）
//
// 标签形态（无中文：图标 + 英文缩写/符号；数字/符号走 font_wc_uni16）：
//   feels "24°" / humidity "55%" / uv "UV3" / wind "SE12" / pop "40%" /
//   range "8/15°"；缺数据 = 空串（页面逐项隐藏，优雅降级不闪空框）。

// 中文风向 → 罗盘缩写（QWeather windDir 八向 + 无风向；未知/空 → ""）。
// 工单 58：v1 wind.direction.compass 已在解析层经 WindDirCnFromCompass 映射回
// 中文八向（services.h wind_dir 契约不变），本函数消费端零改动。
std::string WindDirCompass(const std::string& dir_cn);

// 24h 逐小时降水概率当日峰值（空/全负 → -1 = 无数据）
int MaxPopToday(const std::vector<WeatherHour>& hours);

struct HomeBandCells {
    std::string feels;     // "24°"
    std::string humidity;  // "55%"
    std::string uv;        // "UV3"
    std::string wind;      // "SE12"（罗盘缩写+取整风速）
    std::string pop;       // "40%"
    std::string range;     // "8/15°"（今日最低/最高）
    // 工单 53 三字段（v1 current 解析增量，工单 58 迁移；单位标注纪律 hPa/km/%；无中文）
    std::string pressure;    // "1018hPa"
    std::string visibility;  // "25km"
    std::string cloud;       // "40%"
};

// today = forecast 首条（今日）指针，可空（无预报 → range 空）；pop_today <0 → 空。
HomeBandCells ComposeHomeBandCells(const WeatherNow& now,
                                   const WeatherForecastDay* today, int pop_today);

// ==================== 4. b2 图标状态行（组合 + 可扩展注册机制） ====================

// 图标 id（注册机制的键；新图标 = 加枚举值 + 状态行表加一行 + 页面资产映射一处）
enum class StatusIconId : uint8_t {
    kWifi = 0,     // 常驻：WiFi 连接态（off/low/good 三态图形）
    kBattery,      // 常驻：电池图标 + 百分比数字（充电中 = 电池内闪电）
    kRecorder,     // 条件：录音机运行中（录音/暂停/回放，state != idle）
    kWebcfg,       // 条件：Web 配置服务运行中
    kPomodoro,     // 条件：番茄钟运行中（倒计时/暂停）
};
constexpr int kStatusIconKindCount = 5;

// 状态行输入（全部来自现有服务的只读缓存快照——工单 43 技术约束：
// WiFi/电池 SystemControl+BatteryProvider；录音 RecorderSource::GetSnapshot；
// webcfg WebConfigControl::IsRunning；番茄钟 PomodoroSource::GetSnapshot）
struct StatusRowInputs {
    WifiLevel wifi = WifiLevel::kGood;
    int battery_percent = -1;  // 负 = 未知（隐藏 % 文本，图标照显满档外形）
    bool charging = false;
    bool recorder_active = false;
    bool webcfg_running = false;
    bool pomodoro_active = false;
};

// 状态行条目（ComposeStatusRow 输出；页面按序摆放，text 非空 = 图标右侧文本）
struct StatusRowItem {
    StatusIconId icon = StatusIconId::kWifi;
    int variant = 0;        // wifi: 0=off 1=low 2=good；battery: 0=low 1=med 2=full 3=charging
    std::string text;       // battery: "85%"（未知空）；其它图标恒空
};

// 组合状态行：固定顺序（常驻在前：wifi → battery；条件在后：rec → webcfg →
// pomo），条件图标仅运行中出现，**无闪烁动画**（工单 43 b2 规格）。
// 实现 = 描述符注册表（probe + 变体/文本提取），新增图标零改框架逻辑。
std::vector<StatusRowItem> ComposeStatusRow(const StatusRowInputs& inputs);

// 状态行像素预算（页面布局/渲染断言用）：条目数 → 行宽（含图标间距与 % 文本宽）
int StatusRowWidth(const std::vector<StatusRowItem>& items);

// ==================== 5. 组合架构：注册表 + 规则引擎骨架 ====================
//
// 中央区 = 可替换"组合（combination）"。本轮交付组合 1（id "dashboard"）；
// 后续新组合实现 HomeCombination 接口注册进 HomeCombinationRegistry 即可，
// 规则引擎按"优先级层"选择组合 + 呈现 mode（如何新增组合见 ui/README §2.18）。

// 组合 1 的注册 id（契约常量；主页/规则引擎/宿主断言同源）
constexpr const char* kHomeComboDashboard = "dashboard";

// 中区呈现 mode（组合内布局档位；也驱动 a 区时钟带两态）
enum class HomeCenterMode : uint8_t {
    kDefault = 0,  // 空闲大钟态（组合 1：小头像 + 日程/备忘）
    kImminent,     // 1 小时内有日程（本轮组合 1 呈现同 kDefault，反白高亮已在
                   // 日程行内表达；mode 保留给未来"日程强调"组合——骨架先行）
    kChat,         // 对话进行中（组合 1：大头像 + 对话文字；时钟带收缩单行）
};

// 规则引擎输入（页面每 tick 组装；全部只读缓存）
struct HomeRuleInputs {
    bool chat_active = false;    // ChatFeed state != idle
    bool has_imminent = false;   // 未来 3 条日程内有 1 小时内开始项（IsImminent 复用）
};

// 规则引擎参数层（工单 43："本轮规则内置，参数化留接口"——默认组合/启用项
// 可配置；未来从 SettingsStore 读取，页面/宿主零改动）
struct HomeRuleParams {
    const char* default_combination = kHomeComboDashboard;
    bool chat_layer_enabled = true;      // 优先级层 1：对话中
    bool imminent_layer_enabled = true;  // 优先级层 2：imminent 日程
};

// 规则引擎输出：组合 id（注册表查找键）+ 呈现 mode
struct HomeRuleDecision {
    const char* combination_id = kHomeComboDashboard;
    HomeCenterMode mode = HomeCenterMode::kDefault;
};

// 优先级层：对话中 > imminent 日程 > 默认组合（工单 43 c 区架构规格）。
// 纯函数、无状态；参数层禁用某级时降级到下一级。
HomeRuleDecision HomeRuleSelect(const HomeRuleInputs& inputs, const HomeRuleParams& params);

// 日程 imminent 判定（组合规则输入；复用 CalendarModel::IsImminent 绝不重写）：
// 接下来 kUpcomingCount(3) 条内是否有 1 小时内开始项。
bool HasImminentSchedule(const std::vector<CalendarEvent>& events, const CalendarNow& now);

}  // namespace rlcd_ui

#endif  // RLCD_UI_APPS_HOME_MODEL_H
