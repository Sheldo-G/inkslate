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
// 归并规则（工单 12 验收项；工单 58 三查② 确认 v1 condition.code 与 v7 icon
// 为同一码表——逐码一致，本映射表平移零修改）：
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
    std::string wind;      // "东北风33"（中文风向自带"风"字；v1 起解析层经
                           // WindDirCnFromCompass 映射保持该形态）；仅风向 → 原样；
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

// ---------- 和风 API host 白名单（工单 60 S-06：断"自签 TLS 域名外带 Key"链） ----------
// 后缀集来源（2026-12-27 核实当期官方文档，中英双版一致；原文存档
// evidence/t60/round1/qw_api_host_zh.txt / qw_api_host_en.txt）：
//   https://dev.qweather.com/docs/configuration/api-host/
//     · 专用 API Host：系统随机分配、帐号唯一，形如 h2a9cf3mhs.xy.qweatherapi.com
//       → 注册域 qweatherapi.com（二级标签随机，故按后缀放行而非全名枚举）
//     · 传统公共地址：api.qweather.com / devapi.qweather.com / geoapi.qweather.com
//       （官方明示 2026 起逐步停服，仍属官方域，存量设备可用）→ 注册域 qweather.com
//   官方另明示"API Host 本身是身份认证的一部分"——故 host 属半敏感：仅对持会话
//   token 的请求原值可见（工单 60 GET 掩码口径），且必须是官方域。
// 双闸消费点：① 配置面写入闸 = WebConfigModel::SetTextValue（Web/串口/MCP 三通道
// 同一函数，非官方域直接拒写）；② 客户端执行闸 = QWeatherClient::LoadConfig
//（NVS 若被其它路径/旧固件写进非官方 host，一律视同未配置——绝不把
// X-QW-Api-Key 发往非官方域）。
constexpr const char* kQWeatherHostDedicated = "qweatherapi.com";  // 专用 API Host
constexpr const char* kQWeatherHostLegacy = "qweather.com";        // 传统公共地址
// 与 webcfg_model.cc kTextKeys 中 weather.api_host 的 max_len 同值（镜像契约）
constexpr size_t kWeatherHostMaxLen = 128;

// 归一化：去首尾空白 + ASCII 小写 + 剥 scheme（http:// / https:// / //）+ 自
// '/' '?' '#' 截断（路径/查询/锚点不属于 host）+ 去尾点。**不**剥端口与
// userinfo——留给 IsOfficialWeatherHost 拒绝（静默改写会掩盖用户输错的事实）。
std::string NormalizeWeatherHost(const std::string& raw);

// 白名单判定（内部先 NormalizeWeatherHost）：字符集 [a-z0-9.-] + 标签 1..63 +
// 无空标签/尾点/端口/userinfo/空白 + 总长 ≤ kWeatherHostMaxLen + 官方后缀按
// **点边界**匹配（拒 evilqweatherapi.com / qweatherapi.com.evil.net / 裸 IP /
// 自签域名）。空串 = false（"未配置"由调用方另行处理，不与"合法"混同）。
bool IsOfficialWeatherHost(const std::string& host);

// 拒绝态错误文案的后缀清单片段（配置页提示与 REST 报错同源，防口径漂移）
std::string WeatherHostAllowedHint();

// ---------- 城市配置（NVS 契约见文件头） ----------
constexpr const char* kWeatherSettingsNs = "ui";
constexpr const char* kWeatherCityKey = "weather.city";
constexpr const char* kWeatherDefaultCity = "苏州";  // 与 fork 旧默认定位一致

// NVS weather.city；未设置/空白回退默认城市。store 可 nullptr（回默认）。
std::string WeatherCityOr(SettingsStore* store);

// ==================== QWeather 响应解析（纯函数，宿主可测，交付物 1） ====================
//
// 手写最小 JSON 解析器（weather_model.cc 内部；零外部依赖，宿主/模拟器/设备
// 同一份源码，不引 cJSON）。对应和风**天气 API v1**（工单 58 自 WebAPI v7 迁移，
// v7 于 2027-08-31 停服、2026-12-20 起新用户不可用；三查结论/字段映射决策见
// 工单 58 票面 Comments 与 ui/README §2.13）：
//   GET /weather/v1/current/{lat}/{lon}  → ParseWeatherCurrent
//   GET /weather/v1/daily/{lat}/{lon}    → ParseWeatherDaily
//   GET /weather/v1/hourly/{lat}/{lon}   → ParseWeatherHourly
//   GET /geo/v2/city/lookup              → ParseCityLookup（不在停服清单，不动）
// v1 契约要点（与 v7 的三大差异，官方文档 2026-12-26 核对）：
//   1. **无 code 信封**——成功 = HTTP 200 + 数据结构就绪；错误走 HTTP 状态码 +
//      problem+json body（无 current/days/hours 结构 → 自然拒绝）。约定：结构
//      缺失/关键字段缺失/JSON 非法 → 返回 false，out 参数不修改（v7 同款纪律）。
//   2. **嵌套 .value/.unit + 单位换算入解析层**——v1 仅公制：风速 m/s（×3.6 →
//      km/h，按 .unit 校验）、能见度 m（→ km）、湿度/云量/pop 为 [0,1] 比率
//      （→ %）、温度 °C 两位小数浮点、气压为海平面 hPa（v1 无站点气压字段）。
//   3. **风向为 16 方位代码**（compass "ne"/"nne"/…）——WindDirCnFromCompass
//      映射回中文八向，保持 services.h wind_dir 中文契约（消费端零改动）。
// 请求侧配套纪律（qweather_client.cc）：localTime=true（本地时间形态——
// update_time/日期/日出日落语义依赖）+ lang=zh（condition.text 本地化）。

// 16 方位代码 → 中文八向风向（"东北风"；services.h wind_dir 契约）。
// 半向归邻近主向（nne→东北风、ene→东风、sse→南风、wsw→西风、nnw→北风，
// 与 wind.direction.degree 45° 扇区四舍五入等价）；none/vrb/未知/空 → ""
// （无风向：FormatWeatherWind 退化为仅风速，v7 "无风向"语义同款）。
std::string WindDirCnFromCompass(const char* compass);

// 实况：/weather/v1/current → 填 text(condition.text)/temp_c(temperature.value)/
// feels_like_c/humidity_percent([0,1]→%)/wind_dir(compass→中文八向)/
// wind_speed_kmh(m/s→km/h)/icon_code(condition.code)/uv_index(**current 直填**，
// 工单 58 撤销 v7"借 7d 回填"路径)/pressure_hpa(pressure.value 海平面)/
// visibility_km(visibility 米→km)/cloud_percent(cloudCover [0,1]→%)/
// attribution(metadata.attributions 数组按空格拼接——工单 59 归因透传)/
// update_time(validTime 的 HH:MM)/valid=true。city 由调用方填（配置城市）；
// sunrise/sunset 不在 current 响应，由 ParseWeatherDaily 从今天条目补。
// 关键字段 = temperature.value + condition.text，缺失整体判失败。
bool ParseWeatherCurrent(const std::string& json, WeatherNow* out);

// 归因透传字段消费口径（工单 59 R4，用户二次批注裁决）：屏上文案 = PageChrome
// 静态 "By QWeather"（kAttributionText），attribution 字段仅作**显示门控**
// （非空 && 数据态 → 显示；空 → 隐藏，AI 覆盖写入等非和风数据不 false
// attribution）——字段内容仍全量透传（现网 URL 形态入日志留证，qweather_client
// "天气归因" 打点）。合规偏差落档（票 59 Comments，用户 2026-12-27 裁决接受）：
// 屏上品牌名 ≠ 数组内容；"与和风协商特殊设备例外"列可选待办不阻塞关单。
// （R1/R2 的 ComposeWeatherAttribution 渲染函数已随 R4 静态文案裁决退役。）

// 每日预报：/weather/v1/daily → days[] 取前 max_days 天填 out_days
// （forecastStartTime 首 10 字符→y/m/d【localTime=true 本地日期】、
// temperatureMax/Min.value 全全天极值【票 58 决策：白天/夜间分段不采用——
// v7 tempMax/Min 即全全天语义，daytime [07:00,19:00) 分段会丢早晚极值】、
// daytime.condition.code→icon_code、daytime.condition.text→text_day）；
// today_supplement 非空时回填今天（首条）astro.sunrise/sunset→"HH:MM"
// （UV 已由 ParseWeatherCurrent 直填，不再经本函数——工单 58）。
bool ParseWeatherDaily(const std::string& json, int max_days,
                       std::vector<WeatherForecastDay>* out_days,
                       WeatherNow* today_supplement);

// 逐小时预报（工单 44 折线图数据源）：/weather/v1/hourly → hours[]。
// 每条取 forecastTime 的本地小时→hour、temperature.value→temp_c（缺失该条
// 跳过，温度是折线图必要字段）、precipitation.probability([0,1]→%，缺失按 0，
// 夹取 0..100)、condition.code→icon_code、condition.text→text。取前 max_hours
// 条；hours 缺失/空数组/JSON 非法 → false，out 不修改（HTTP 层 402/403/4xx 由
// HttpGet 拒绝不到达本函数——折线图区降级隐藏语义与 v7 时代一致，票 44/53 契约）。
bool ParseWeatherHourly(const std::string& json, int max_hours,
                        std::vector<WeatherHour>* out_hours);

// 城市搜索：location 数组首个匹配 → lat/lon（度）、name（规范名）、id（LocationID）。
// 任一 out 可为 nullptr（跳过该字段）。（GeoAPI v2 不在 v7 停服清单——票 58 不动；
// v1 天气端点消费其 lat/lon 两位小数，LocationID 退役为 NVS 缓存参照不再进 URL。）
bool ParseCityLookup(const std::string& json, double* out_lat, double* out_lon,
                     std::string* out_name, std::string* out_id);

// 面向 AI / MCP self.weather.get 的当前配置城市与缓存天气摘要（v1.5 缺陷 #2）：
// 始终显式声明设备已配置城市（避免 AI 默认猜测或回退到历史城市），若缓存为空或
// 仍为切换前的旧城市则明确提示正在刷新、请以配置城市为准。
std::string FormatWeatherForAi(const std::string& configured_city,
                               const WeatherNow& now,
                               const std::vector<WeatherForecastDay>& forecast);

// 端点独立提交时的日出/日落合并（v1.5 缺陷修复）：
// - now_ok && days_ok：fresh_now 吸收 daily_sun 的日出/日落（空则同城保留旧值）；
// - now_ok && !days_ok：同城（或首次缓存无城市）保留 cached_now 已有日出/日落，
//   不因单次 daily 失败把缓存日出/日落清零；
// - !now_ok && days_ok：重试轮仅 daily 成功时把 daily_sun 回填进 cached_now
//   （无论 cached_now.valid 是否已就绪——daily 先到、current 后到亦自动衔接）。
void CommitWeatherSun(WeatherNow* cached_now, WeatherNow* fresh_now, bool now_ok,
                      const WeatherNow& daily_sun, bool days_ok);

}  // namespace rlcd_ui

#endif  // RLCD_UI_APPS_WEATHER_MODEL_H
