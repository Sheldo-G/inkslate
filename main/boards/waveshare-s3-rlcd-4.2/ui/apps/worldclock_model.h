#ifndef RLCD_UI_APPS_WORLDCLOCK_MODEL_H
#define RLCD_UI_APPS_WORLDCLOCK_MODEL_H

#include <cstddef>
#include <cstdint>
#include <string>

#include "ui/framework/services.h"

namespace rlcd_ui {

// ==================== POSIX TZ 解析与换算（工单 11） ====================
//
// 背景：世界时钟需要三城市**并存**换算各自本地时间（含 DST）。进程级 TZ 环境
// 变量只有一个槽位，且 setenv+tzset 非线程安全（data_update_task / MCP 线程都在
// 调 localtime_r，工单 07 已记录该坑），故不能靠 setenv 逐城市切换。这里自实现
// POSIX TZ 解析 + civil 历法算法（纯函数、零 C 库时区依赖），每城市独立换算，
// 宿主可断言测试（柏林/德里半小时区/南半球/日期变更线用例见 test_framework.cc）。
//
// 文法（POSIX）：std offset [dst [offset] [,start[/time],end[/time]]]
//   - offset = [+|-]hh[:mm[:ss]]，正=格林尼治以西（local = UTC - offset）；
//   - start/end = Jn | n | Mm.n.d（n 为裸数字：含闰日的年积日 0..365）；
//     time 缺省 02:00:00，可为负或超 24 小时；
//   - dst offset 缺省 = std offset - 1h（即快一小时）；
//   - 名字为 >=3 字母或 <...> 引用形式（引用内可含数字/符号）。
class PosixTz {
public:
    struct Rule {
        enum class Kind : uint8_t { kMonthWeekDay, kJulianNoLeap, kDayOfYear };
        Kind kind = Kind::kMonthWeekDay;
        int month = 1, week = 1, weekday = 0;  // Mm.n.d（weekday 0=周日；week 5=last）
        int day_of_year = 0;                   // Jn: 1..365（不计闰日）；n: 0..365
        int time_seconds = 2 * 3600;           // 切换时刻（当地墙上时间）
    };
    struct LocalTime {
        int year = 1970, month = 1, day = 1;
        int hour = 0, minute = 0, second = 0;
        int weekday = 0;  // 0=周日
        bool dst = false;
    };

    // 解析失败返回 false（out 不修改）；空串按 UTC0 处理。
    static bool Parse(const char* tz_string, PosixTz* out);
    // UTC epoch 秒 → 本地墙上时间（纯函数，不读进程 TZ 环境变量）。
    LocalTime ToLocal(int64_t unix_seconds) const;

    int std_offset_seconds = 0;  // POSIX 语义：local = UTC - offset
    int dst_offset_seconds = 0;
    bool has_dst = false;
    Rule dst_start;  // DST 开始（按当地标准时间解释）
    Rule dst_end;    // DST 结束（按当地夏令时间解释）
};

// ==================== 内置城市表 + 等距圆柱投影 ====================

struct WorldCity {
    const char* zh;        // 中文名（规范名 = NVS 持久化值）
    const char* en;        // 英文名
    const char* aliases;   // 逗号分隔别名（中英混排），可为 ""
    float lat;             // 纬度（北正）
    float lon;             // 经度（东正）
    const char* posix_tz;  // POSIX TZ 串（语法见 PosixTz）
};

extern const WorldCity kWorldCities[];
extern const size_t kWorldCityCount;

// 名称匹配：中文精确；英文/别名大小写不敏感且忽略空格/连字符/点。无匹配 nullptr。
const WorldCity* FindCity(const std::string& name);
// 未知城市名的候选清单：zh/en 含 query 的城市名；无包含关系时给全表名。
std::string CityCandidates(const std::string& query);

// 点阵地图画布参数（与 scripts/generate_world_map.py 严格一致，改动须同步两侧）
constexpr int kMapWidth = 400;
constexpr int kMapHeight = 160;
constexpr float kMapLatTop = 85.0f;    // 画布上沿纬度（裁掉北冰洋空带）
constexpr float kMapLatBottom = -59.0f;  // 画布下沿纬度（裁掉南极洲）

struct MapPoint {
    int x = 0;
    int y = 0;
};
// 等距圆柱：10/9 px/度（经纬同比例，无纬向拉伸）；越界钳到画布内。
MapPoint ProjectLatLon(float lat, float lon);

// ==================== 昼夜晨昏线与城市日出日落（工单 45） ====================
//
// 昼夜地图纯函数：太阳位置来自 lunar/solar_position（VSOP 截断算法，宿主
// 断言精度见 test/host/lunar/solar_position_test.cc：赤纬/黄经 ±0.01°、
// 直射点经度对 astral 太阳正午 ±0.05°、日出日落 ±3 分钟）。本段只做
// "太阳位置 → 地图像素/城市文案"的映射，全部纯函数、宿主可测。
//
// 昼夜分级（太阳天顶角 z）：
//   0 = 白天    z ≤ 90.833°（90° + 大气折射 34' + 太阳视半径 16'，与日出
//               日落定义同参，Meeus 第 28 章 / NOAA 同值）
//   1 = 民用晨昏 90.833° < z ≤ 96°（晨昏过渡带，使晨昏线在地图上清晰）
//   2 = 夜      z > 96°
struct DayNightState {
    double declination_deg = 0;   // 太阳赤纬 δ
    double subsolar_lon_deg = 0;  // 直射点经度（东正 [-180,180)）
};
DayNightState ComputeDayNight(int64_t unix_seconds);

// 昼夜分级 0/1/2（定义见上）。
int NightLevelAtLatLon(float lat, float lon, const DayNightState& state);
// 地图画布像素坐标的分级（与 ProjectLatLon 同一投影；像素中心经纬度：
// lon = (x+0.5)×0.9 − 180，lat = 85 − (y+0.5)×0.9）。越界坐标钳到画布内。
int NightLevelAtPixel(int x, int y, const DayNightState& state);

// 1-bit 昼夜合成（纯函数、确定性——同输入逐字节同输出，渲染测试断言）：
// 基础地图像素（资产原值 0x0000 海洋 / 0xFFFF 陆地）→ 输出像素（仅两值）。
// 抖动 = Bayer 4×4 阈值矩阵（与 scripts/generate_world_map.py 同款数组，
// 海岸线视觉风格一致）。夜半球点状抖动密度契约（每 4×4=16 像素白点数）：
//   级别 0 白天：   陆地 16/16（原样）    海洋 0/16（原样）
//   级别 1 晨昏：   陆地 10/16 点状       海洋 1/16 稀疏点
//   级别 2 夜：     陆地  4/16 稀疏点     海洋 1/16 稀疏点
// 夜半球 = "陆地点阵化 + 海洋加稀疏点"：地图轮廓保持可读，海洋区昼夜亦可
// 分辨（纯黑 vs 稀疏点），晨昏线在任何经度带都清晰。
uint16_t ComposeNightPixel(int x, int y, uint16_t base_pixel,
                           const DayNightState& state);

// 全图昼夜合成（worldclock_page 的分钟 tick 复用；行主序 RGB565 LE 字节缓冲，
// base = 地图资产原始字节 stride kMapWidth*2，out_stride_bytes 容纳 LVGL canvas
// stride 对齐）。城市标点静区：markers 中心 quiet_radius 像素内 out=base（白天
// 语义），保证标点/周边点阵不被夜半球填充吞没（工单 45 验收项）；quiet_radius≤0
// 或 markers=nullptr 关闭。内部按行预计算 sin/cos（64k 像素 ~720 次三角调用，
// 分钟级重算设备实测 <2ms）。
void ComposeNightMap(const DayNightState& state, const uint8_t* base_rgb565,
                     uint8_t* out_rgb565, int out_stride_bytes,
                     const MapPoint* markers, int marker_count,
                     int quiet_radius);

// 城市日出日落/昼长（本地天文计算，零 API；"日" = unix_seconds 时该城市
// 所在的当地民用日）。sunrise/sunset 为当地墙钟（PosixTz 换算，含 DST）。
struct CitySunInfo {
    bool valid = false;
    bool polar_day = false;    // 极昼（太阳整日不落）
    bool polar_night = false;  // 极夜（太阳整日不出）
    int sunrise_minute = -1;   // 当地墙钟日出（hour*60+minute）
    int sunset_minute = -1;    // 当地墙钟日落
    int day_length_minute = -1;  // 昼长分钟（极昼 1440 / 极夜 0）
};

// ==================== 世界时钟模型（纯逻辑，宿主可测） ====================
//
// NVS 契约（工单 08 Web 页写同名 key）：ns="ui"（与工单 07 设置同 ns），
// key = clock.city1 / clock.city2 / clock.city3，值 = 城市规范中文名。
// 缺省三城市：北京 / 新德里 / 柏林（spec 用户故事 22）。
class WorldClockModel {
public:
    static constexpr const char* kSettingsNs = "ui";
    static const char* const kCityKeys[3];       // "clock.city1".."clock.city3"
    static const char* const kDefaultCities[3];  // 北京/新德里/柏林

    explicit WorldClockModel(SettingsStore* store);  // store 可 nullptr（纯内存）
    void Reload();                    // 读存储；未知/缺失名回退缺省城市
    const WorldCity* city(size_t slot) const;  // 0..2；永不 nullptr

    // 校验三个名字并持久化（写规范中文名）；任一失败整体不写、返回 false，
    // error 收屏显/回执文案（含候选城市清单）。
    bool SetCities(const std::string& c1, const std::string& c2, const std::string& c3,
                   std::string* error);

    // 串口参数解析：空格分词 + 贪心最长匹配（兼容 "new york" 多词英文名），
    // 必须恰好三个城市；失败 error 说明。
    static bool ParseCityArgs(const std::string& args, std::string out[3],
                              std::string* error);

    // UTC epoch 秒 → 城市本地时间（含 DST 标志）。TZ 串解析失败按 UTC。
    static PosixTz::LocalTime CityLocalTime(const WorldCity& city, int64_t unix_seconds);
    static std::string FormatTime(const PosixTz::LocalTime& t);  // "20:00"
    static std::string FormatDate(const PosixTz::LocalTime& t);  // "07-01 Wed"（R2 英文星期）
    static std::string FormatUtcOffset(const WorldCity& city,
                                       int64_t unix_seconds);  // "UTC+8" / "UTC+5:30"

    // ---- 工单 45：城市日出日落/昼长 + UTC 行 ----
    // 城市当地民用日的日出日落/昼长（本地天文计算）。TZ 解析失败按 UTC 时区。
    static CitySunInfo CitySunInfoFor(const WorldCity& city, int64_t unix_seconds);
    // 工单 45 R2（用户验收批注）：底部信息区除城市名外全英文化/图标化——
    // 星期用英文缩写（Sun..Sat）；出/落/昼汉字由视图层 12×10 图标承载
    // （assets/icons/ui_img_wc_sunrise/sunset/daylen.c，scripts/
    // generate_wc_sun_icons.py 生成），模型只出纯数字/英文降级文案。
    static std::string FormatSunrise(const CitySunInfo& info);  // "04:46" / ""（极区/无效）
    static std::string FormatSunset(const CitySunInfo& info);   // "19:46" / ""
    // 极区/无效整行兜底文案："POLAR DAY" / "POLAR NIGHT" / "--" / ""（正常态空）
    static std::string FormatSunSpan(const CitySunInfo& info);
    static std::string FormatDayLength(const CitySunInfo& info);  // "14:59"/"24:00"/"00:00"/"--"
    // 底部 UTC 行："12:00 07-01 Wed"（星期英文缩写，R2）
    static std::string FormatUtcLine(int64_t unix_seconds);

private:
    SettingsStore* store_;
    const WorldCity* cities_[3];
};

}  // namespace rlcd_ui

#endif  // RLCD_UI_APPS_WORLDCLOCK_MODEL_H
