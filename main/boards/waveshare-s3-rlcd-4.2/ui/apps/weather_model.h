#ifndef RLCD_UI_APPS_WEATHER_MODEL_H
#define RLCD_UI_APPS_WEATHER_MODEL_H

#include <cstdint>
#include <string>

#include "ui/framework/services.h"

namespace rlcd_ui {

// ==================== 天气模型（工单 12，纯逻辑，宿主可测） ====================
//
// 与 weather_page 的关系对位 worldclock_model / worldclock_page：
// 页面只做布局与"文本不变不写 label"的刷新，全部值域判断/文案格式化/
// 图标映射/降级状态机在这里，宿主断言测试见 ui/tests/test_framework.cc。
//
// NVS 契约（工单 08 §2.12 定稿，Web 配置页写同名 key）：
//   ns="ui"，key = weather.api_key / weather.host / weather.city
// 修正记录（工单 12）：08 原契约里 api_host 的 NVS key 为 "weather.api_host"
//（16 字符），超过 NVS 15 字符上限——真机 nvs_set_str 返回 KEY_TOO_LONG，
// Settings::SetString 的 ESP_ERROR_CHECK 会直接 abort。故 Web/REST key 保持
// "weather.api_host" 不变（配置页本体零改动），NVS 落盘 key 修正为
// "weather.host"（映射表 webcfg_model.cc kTextKeys 同步）。
// Key/Host 未设置时设备侧回退编译期 secret_config.h 出厂默认（仅真机层可见，
// 本模型不依赖）；占位值（"your_..."）视为未配置。

// ---------- 6 类点阵天气图标（资产 ui_img_weather_*，生成脚本见 scripts/） ----------
enum class WeatherIcon : uint8_t {
    kClear = 0,   // 晴
    kPartly,      // 多云/少云/晴间多云
    kOvercast,    // 阴（兼作未知现象兜底）
    kRain,        // 雨（含阵雨/雷阵雨/冻雨等全部 3xx）
    kSnow,        // 雪（含雨夹雪/雨雪天气/阵雨夹雪等全部 4xx——混合降水归雪）
    kFog,         // 雾（含霾/扬沙/浮尘/沙尘暴等全部 5xx）
};
constexpr int kWeatherIconCount = 6;

// QWeather condition.code（天气现象代码 100..999，官方"天气现象"表）→ 6 类。
// 归并规则（工单 12 验收项）：
//   100→晴；101/102/103→多云；104→阴；
//   300..318/399→雨（雷阵雨 302/303/304、冻雨 313 归雨）；
//   400..410/499→雪（雨夹雪 404、雨雪天气 405、阵雨夹雪 406 归雪）；
//   500..515→雾（霾 502/511-513、扬沙 503、浮尘 504、沙尘暴 507/508 归雾）；
//   900(热)/901(冷)/999(未知)/越界/负值 → 阴（中性兜底）。
WeatherIcon WeatherIconFromCode(int code);

// 天气文案 → 6 类（AI 覆盖入口 self.weather.update 只有 text 无 code 时用）。
// 关键词优先级：雪 > 雨 > 雾/霾/沙/尘 > 晴 > 多云/少云 > 阴；未知归阴。
WeatherIcon WeatherIconFromText(const char* text);

// ---------- 降级状态机（工单 12 交付物 6） ----------
enum class WeatherStatus : uint8_t {
    kLive,          // 有数据且新鲜（age <= kWeatherFreshSeconds）
    kStale,         // 有数据但过期（断网/超时降级：照常显示 + "缓存"更新标记）
    kNoData,        // 已配置但尚无数据（获取中/失败，不白屏）
    kUnconfigured,  // 未配置 Key 且无数据（引导页）
};

// 新鲜窗口：30 分钟刷新周期 + 5 分钟抖动余量
constexpr int64_t kWeatherFreshSeconds = 35 * 60;

// age_seconds < 0 = 数据时刻未知（墙钟未同步）→ 按 kLive 处理（不误报缓存）。
WeatherStatus ClassifyWeatherStatus(bool has_data, bool configured, int64_t age_seconds);

// ---------- 文案格式化（缺字段=负值/空 → "--" 占位；全部纯函数） ----------
std::string FormatWeatherTemp(float temp_c);       // "26°" / "-9°"（四舍五入取整）
std::string FormatWeatherHumidity(int percent);    // "湿度 62%"；<0 → "湿度 --"
std::string FormatWeatherUv(int uv_index);         // "UV 5"；<0 → "UV --"
// "东北风 12km/h"；dir 空且速度缺 → "风 --"；只有其一则显示其一
std::string FormatWeatherWind(const std::string& dir, float speed_kmh);
// 更新时间标记（工单 40，替换旧 FormatWeatherAge；stale 前缀沿用 12 降级语义）：
//   旧实现缺陷根因：CONFIG_LIBC_NEWLIB_NANO_FORMAT 的 nano printf 不支持 64 位整数
//   （长度修饰符只消费 "hlL" 单字符，libc_nano.a 反汇编实证）："%lld分钟前更新" 的
//   第二个 l 被当无效转换符原样打印、d 落入字面量段、age 值从未输出——真机屏显
//   "ld分钟前更新"（16px 小写 l ≈ 数字 1，即用户报告的 "1d分钟前更新"）。宿主
//   glibc/MSVCRT 完整支持 %lld，断言全绿掩盖了该缺陷。新实现只用 %d/%02d。
//   方案：当天 = "更新于 HH:MM"；跨天 = "MM-DD HH:MM 更新"；
//        stale（age > kWeatherFreshSeconds）叠加 "缓存 · " 前缀。
//   兜底（墙钟未同步）：fetched_unix<=0 或 now_unix<0 或 now_unix<fetched_unix
//        （时钟回拨）→ "<update_hhmm> 更新"；hhmm 空/nullptr → ""。
//   tz_offset_seconds = 本地时区-UTC 秒差（CST 为 28800；页面经 GetLocalTime 字段
//        与 UnixSeconds 差值反推，不依赖非标准 tm_gmtoff——MSVC struct tm 无此字段）。
std::string FormatWeatherStamp(int64_t fetched_unix, int64_t now_unix,
                               int tz_offset_seconds, const char* update_hhmm);
// 预报列星期标签："今天" / "明天" / "周三"（days_from_today<0 或 weekday 越界按 weekday）
std::string FormatForecastWeekday(int days_from_today, int weekday);  // weekday 0=周日

// ---------- 头部指标格（工单 48 R2 终选头部形态消费；纯函数） ----------
// 增强信息图标化压缩：每项 = 12×10 小图标 + 短值文案（页面渲染层配对摆放，
// 图标资产 generate_metric_icons.py；日出/日落 = 太阳+地平线+箭头语义重设计）。
// "--" 占位纪律（缺字段不空串，布局不跳动）；
// 日出/日落例外：缺失 = 空串（页面逐项隐藏）。
struct WeatherMetricCells {
    std::string humidity;  // "62%"；<0 → "--"
    std::string uv;        // "UV5"；<0 → "UV--"
    std::string wind;      // "东北风33"（v7 windDir 自带"风"字）；仅风向 → 原样；
                           // 仅风速 → "33km/h"；均缺 → "--"
    std::string sunrise;   // "06:32"；缺 → ""
    std::string sunset;    // "16:51"；缺 → ""
};
WeatherMetricCells ComposeWeatherMetrics(const WeatherNow& now);

// 公历日期 → 星期（0=周日..6=周六）；civil 算法，与世界时钟 PosixTz 同源
int WeekdayFromDate(int year, int month, int day);
// 公历日期 → epoch 天数（1970-01-01 = 0）；预报列"今天偏移"计算用
int EpochDaysFromDate(int year, int month, int day);
// epoch 天数 → 公历日期（EpochDaysFromDate 的逆，Hinnant civil_from_days，与
// worldclock_model CivilFromDays 同源；工单 40 跨日更新戳引入）
void CivilFromEpochDays(int epoch_days, int* year, int* month, int* day);

// secret_config.h 出厂默认占位值判定（"your_qweather_api_key_here" 等）
bool IsWeatherPlaceholder(const std::string& value);

// ---------- 城市配置（NVS 契约见文件头） ----------
constexpr const char* kWeatherSettingsNs = "ui";
constexpr const char* kWeatherCityKey = "weather.city";
constexpr const char* kWeatherDefaultCity = "苏州";  // 与 fork 旧默认定位一致

// NVS weather.city；未设置/空白回退默认城市。store 可 nullptr（回默认）。
std::string WeatherCityOr(SettingsStore* store);

// ==================== QWeather 响应解析（纯函数，宿主可测，交付物 1） ====================
//
// 手写最小 JSON 解析器（weather_model.cc 内部；零外部依赖，宿主/模拟器/设备
// 同一份源码，不引 cJSON）。对应和风 WebAPI **v7**（选型理由见工单 12 Comments：
// v7 字段与 services.h 契约 1:1，无需单位换算；官方标注 v7"即将弃用"但当前仍
// 可用，且 API Host + X-QW-Api-Key 鉴权对 v7/v1 一致）：
//   GET /v7/weather/now      → ParseWeatherNow
//   GET /v7/weather/7d       → ParseWeather7d
//   GET /geo/v2/city/lookup  → ParseCityLookup
// 约定：顶层 code!="200" 或结构缺失/JSON 非法 → 返回 false，out 参数不修改。

// 实况：填 text/temp_c/feels_like_c/humidity_percent/wind_dir/wind_speed_kmh/
// icon_code/update_time("HH:MM")/valid=true。city 由调用方填（配置城市）；
// uv_index/sunrise/sunset 不在 now 响应，由 ParseWeather7d 从今天条目补。
bool ParseWeatherNow(const std::string& json, WeatherNow* out);

// 7 日预报：取前 max_days 天填 out_days（fxDate→y/m/d、tempMax/tempMin、
// iconDay→icon_code、textDay→text_day）；today_supplement 非空时回填今天
// （首条）的 uvIndex→uv_index、sunrise/sunset→"HH:MM"。
bool ParseWeather7d(const std::string& json, int max_days,
                    std::vector<WeatherForecastDay>* out_days,
                    WeatherNow* today_supplement);

// 24h 逐小时预报（工单 44）：GET /v7/weather/24h → hourly[]。
// 每条取 fxTime 的本地小时→hour、temp→temp_c（缺失该条跳过，温度是折线图
// 必要字段）、pop→pop（缺失按 0，夹取 0..100）、icon→icon_code、text→text。
// 取前 max_hours 条；hourly 缺失/空数组/code!="200"/JSON 非法 → false，out 不修改
//（免费订阅档不含 24h 时的 402/403 走该分支，页面折线图区优雅降级隐藏）。
bool ParseWeather24h(const std::string& json, int max_hours,
                     std::vector<WeatherHour>* out_hours);

// 城市搜索：location 数组首个匹配 → lat/lon（度）、name（规范名）、id（LocationID）。
// 任一 out 可为 nullptr（跳过该字段）。
bool ParseCityLookup(const std::string& json, double* out_lat, double* out_lon,
                     std::string* out_name, std::string* out_id);

}  // namespace rlcd_ui

#endif  // RLCD_UI_APPS_WEATHER_MODEL_H
