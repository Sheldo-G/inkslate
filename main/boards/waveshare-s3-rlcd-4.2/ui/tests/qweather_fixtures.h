#ifndef RLCD_UI_TESTS_QWEATHER_FIXTURES_H
#define RLCD_UI_TESTS_QWEATHER_FIXTURES_H

// QWeather 天气 API v1 固定响应样例（宿主测试用；工单 58 迁移引入，工单 59
// v7 历史样例随 ParseWeather*V7 参照解析器一同退役删除——新旧并行验证结论已
// 归档 evidence/t58/round1/parallel_verification.md）。
//
// ==== v1 样例 ====
// 字段形态事实源：dev.qweather.com 官方 v1 文档响应示例（/weather/v1/current、
// /weather/v1/daily、/weather/v1/hourly，2026-12-26 抓取核对）；错误形态取
// 错误码文档 problem+json 示例（HTTP 400/401/403）。数值为手工构造的测试值，
// 场景锚定苏州 2026-12-05 09:30 多云 12°（v7 时代样例同场景，历史等价断言的
// 期望值经票 59 移植为 v1 单侧绝对断言，见 test_framework §17）。
// 溯源说明（票 58 纪律）：真 Key 仅存于设备 NVS（用户经 Web 配置页录入，
// dev 机无明文），现网 curl 抓样不可行 → 按票面预案回退"按官方文档手工构造"；
// 票 58 Phase D 真机实调已复核现网形态（localTime 本地时间串/daily 本地日界/
// condition.code 值域，evidence/t58/phaseD/SUMMARY.md），与本样例结构一致。
// v1 形态要点：无 code 信封（成功 = HTTP 200 + metadata）；数值为 JSON 数字
// （非 v7 字符串）；嵌套 .value/.unit；湿度/云量/pop 为 [0,1] 比率；风速 m/s；
// 能见度 m；风向为 16 方位 compass 代码；时间为 localTime=true 本地形态
// （"+08:00" 偏移；UTC "Z" 形态兼容样例另列）。

// /weather/v1/current 完整样例（2026-12-05 09:30 苏州，localTime=true）
static const char* const kWxV1CurrentSample = R"JSON({
  "metadata": {
    "tag": "fixture-tag-current",
    "attributions": ["https://developer.qweather.com/attribution.html"]
  },
  "validTime": "2026-12-05T09:30+08:00",
  "condition": { "text": "多云", "code": "101" },
  "temperature": { "value": 12.34, "unit": "°C" },
  "feelsLike": { "value": 4.21, "unit": "°C" },
  "humidity": 1.0,
  "wind": {
    "direction": { "degree": 45, "compass": "ne" },
    "speed": { "value": 9.17, "unit": "m/s" },
    "scale": 3
  },
  "windGust": { "value": 12.5, "unit": "m/s" },
  "precipitation": {
    "amount": { "value": 0, "unit": "mm" },
    "intensity": { "value": 0, "unit": "mm/h" },
    "type": "none"
  },
  "pressure": { "value": 1018.2, "unit": "hPa" },
  "visibility": { "value": 25160, "unit": "m" },
  "dewPoint": { "value": -1.05, "unit": "°C" },
  "cloudCover": 0.4,
  "uvIndex": 5
})JSON";

// /weather/v1/current 缺字段样例（无 humidity/风速/feelsLike/condition.code/
// 气压/能见度/云量/uvIndex；风向保留 → wind_dir 有值、speed -1 哨兵）
static const char* const kWxV1CurrentMinimalSample = R"JSON({
  "metadata": { "tag": "min", "attributions": [] },
  "validTime": "2026-12-05T09:30+08:00",
  "condition": { "text": "晴" },
  "temperature": { "value": -9.2, "unit": "°C" },
  "wind": { "direction": { "degree": 315, "compass": "nw" }, "scale": 2 }
})JSON";

// /weather/v1/current 关键字段缺失（无 temperature → 整体拒绝）
static const char* const kWxV1CurrentNoTempSample = R"JSON({
  "metadata": { "tag": "notemp", "attributions": [] },
  "validTime": "2026-12-05T09:30+08:00",
  "condition": { "text": "多云", "code": "101" },
  "humidity": 0.62
})JSON";

// /weather/v1/current UTC 时间形态（localTime 缺省；ExtractHHMM 兼容 "Z" 后缀）
static const char* const kWxV1CurrentUtcSample = R"JSON({
  "metadata": { "tag": "utc", "attributions": [] },
  "validTime": "2026-12-05T01:30Z",
  "condition": { "text": "多云", "code": "101" },
  "temperature": { "value": 12.34, "unit": "°C" }
})JSON";

// /weather/v1/current .unit 缺失（v1 仅公制——缺 unit 按公制默认接受，
// "不要假设"纪律的落档例外：官方单位页明示新版本 API 仅公制）
static const char* const kWxV1CurrentNoUnitSample = R"JSON({
  "metadata": { "tag": "nounit", "attributions": [] },
  "validTime": "2026-12-05T09:30+08:00",
  "condition": { "text": "晴", "code": "100" },
  "temperature": { "value": 12.0 },
  "wind": { "speed": { "value": 9.17 } }
})JSON";

// /weather/v1/current 多条归因（工单 59 R2：条款要求数组内容全部展示——解析层
// 按 ", " 逗号拼接仍全量；非字符串/空元素跳过不拒绝。天气端点文档实态为单条
// URL，多条形态按 metadata 文档"归因链接、数据提供方名称或其他信息"构造）
static const char* const kWxV1CurrentMultiAttrSample = R"JSON({
  "metadata": {
    "tag": "fixture-tag-multiattr",
    "attributions": ["https://developer.qweather.com/attribution.html", "QWeather Data", 42, ""]
  },
  "validTime": "2026-12-05T09:30+08:00",
  "condition": { "text": "多云", "code": "101" },
  "temperature": { "value": 12.34, "unit": "°C" }
})JSON";

// /weather/v1/current 归因=数据提供方名称形态（metadata 文档：数组内容可为
// "归因链接、数据提供方名称或其他必须展示的信息"）。R4 起屏上文案为 PageChrome
// 静态 "By QWeather"（用户裁决），本字段仅作显示门控——两形态（URL/名称）
// 门控语义一致，透传断言覆盖两形态。
static const char* const kWxV1CurrentNameAttrSample = R"JSON({
  "metadata": { "tag": "fixture-tag-nameattr", "attributions": ["QWeather"] },
  "validTime": "2026-12-05T09:30+08:00",
  "condition": { "text": "多云", "code": "101" },
  "temperature": { "value": 12.34, "unit": "°C" }
})JSON";

// /weather/v1/current 无 metadata（归因缺失 → attribution 空串 → 归属行隐藏；
// 实况主体照常有效——归因是展示增强不是关键字段）
static const char* const kWxV1CurrentNoMetaSample = R"JSON({
  "validTime": "2026-12-05T09:30+08:00",
  "condition": { "text": "晴", "code": "100" },
  "temperature": { "value": 12.0, "unit": "°C" }
})JSON";

// /weather/v1/daily 样例（days=2，同场景：day1 多云 14/8°
// UV5 日出 06:32 日落 16:51；day2 雷阵雨 13/-9°——含白天/夜间分段全形态，
// 解析只取全全天极值 + daytime.condition，票 58 决策）
static const char* const kWxV1DailySample = R"JSON({
  "metadata": {
    "tag": "fixture-tag-daily",
    "attributions": ["https://developer.qweather.com/attribution.html"]
  },
  "days": [
    {
      "forecastStartTime": "2026-12-05T06:00+08:00",
      "forecastEndTime": "2026-12-06T06:00+08:00",
      "astro": {
        "sunrise": "2026-12-05T06:32+08:00",
        "sunset": "2026-12-05T16:51+08:00",
        "moonrise": "2026-12-05T17:20+08:00",
        "moonset": "2026-12-06T07:42+08:00",
        "moonPhase": "full-moon"
      },
      "temperatureMax": { "value": 14.18, "unit": "°C" },
      "temperatureMin": { "value": 8.02, "unit": "°C" },
      "temperatureAvg": { "value": 11.1, "unit": "°C" },
      "uvIndexMax": 5,
      "daytime": {
        "forecastStartTime": "2026-12-05T07:00+08:00",
        "forecastEndTime": "2026-12-05T19:00+08:00",
        "condition": { "text": "多云", "code": "101" },
        "temperatureMax": { "value": 14.18, "unit": "°C" },
        "temperatureMin": { "value": 9.85, "unit": "°C" },
        "wind": {
          "direction": { "degree": 45, "compass": "ne" },
          "speed": { "value": 9.17, "unit": "m/s" },
          "scale": 3
        },
        "precipitation": {
          "amount": { "value": 0, "unit": "mm" },
          "probability": 0,
          "type": "none"
        },
        "cloudCover": 0.4,
        "humidity": 0.62
      },
      "nighttime": {
        "forecastStartTime": "2026-12-05T19:00+08:00",
        "forecastEndTime": "2026-12-06T07:00+08:00",
        "condition": { "text": "阴", "code": "104" },
        "temperatureMax": { "value": 9.9, "unit": "°C" },
        "temperatureMin": { "value": 8.02, "unit": "°C" },
        "wind": {
          "direction": { "degree": 343, "compass": "nnw" },
          "speed": { "value": 2.33, "unit": "m/s" },
          "scale": 2
        },
        "precipitation": {
          "amount": { "value": 0, "unit": "mm" },
          "probability": 0,
          "type": "none"
        },
        "cloudCover": 0.66,
        "humidity": 0.71
      }
    },
    {
      "forecastStartTime": "2026-12-06T06:00+08:00",
      "forecastEndTime": "2026-12-07T06:00+08:00",
      "astro": {
        "sunrise": "2026-12-06T06:33+08:00",
        "sunset": "2026-12-06T16:50+08:00",
        "moonPhase": "waning-gibbous"
      },
      "temperatureMax": { "value": 13.4, "unit": "°C" },
      "temperatureMin": { "value": -9.44, "unit": "°C" },
      "temperatureAvg": { "value": 2.0, "unit": "°C" },
      "uvIndexMax": 2,
      "daytime": {
        "forecastStartTime": "2026-12-06T07:00+08:00",
        "forecastEndTime": "2026-12-06T19:00+08:00",
        "condition": { "text": "雷阵雨", "code": "302" },
        "temperatureMax": { "value": 13.4, "unit": "°C" },
        "temperatureMin": { "value": 6.1, "unit": "°C" },
        "wind": {
          "direction": { "degree": 180, "compass": "s" },
          "speed": { "value": 3.2, "unit": "m/s" },
          "scale": 2
        },
        "precipitation": {
          "amount": { "value": 2.1, "unit": "mm" },
          "probability": 0.8,
          "type": "rain"
        },
        "cloudCover": 0.9,
        "humidity": 0.8
      },
      "nighttime": {
        "forecastStartTime": "2026-12-06T19:00+08:00",
        "forecastEndTime": "2026-12-07T07:00+08:00",
        "condition": { "text": "阴", "code": "104" },
        "temperatureMax": { "value": 5.2, "unit": "°C" },
        "temperatureMin": { "value": -9.44, "unit": "°C" },
        "precipitation": {
          "amount": { "value": 0, "unit": "mm" },
          "probability": 0.1,
          "type": "none"
        },
        "cloudCover": 0.8,
        "humidity": 0.75
      }
    }
  ]
})JSON";

// /weather/v1/daily 空数组（数据暂不可用形态之一；另一形态为 HTTP 400
// problem+json，见 kWxV1ErrNoLocationSample——两者都必须拒绝）
static const char* const kWxV1DailyEmptySample = R"JSON({
  "metadata": { "tag": "empty", "attributions": [] },
  "days": []
})JSON";

// /weather/v1/hourly 样例（hours=6，同场景：10-15 时
// 12/13/14/-9/40/15°，pop 0/10/20/80/缺/越界 1.5——含 temperature 缺失、
// condition 缺失条目，v7 版语义逐项对齐）
static const char* const kWxV1HourlySample = R"JSON({
  "metadata": {
    "tag": "fixture-tag-hourly",
    "attributions": ["https://developer.qweather.com/attribution.html"]
  },
  "hours": [
    {
      "forecastTime": "2026-12-05T10:00+08:00",
      "condition": { "text": "多云", "code": "101" },
      "temperature": { "value": 12.16, "unit": "°C" },
      "humidity": 0.62,
      "wind": {
        "direction": { "degree": 45, "compass": "ne" },
        "speed": { "value": 9.17, "unit": "m/s" },
        "scale": 3
      },
      "precipitation": {
        "amount": { "value": 0, "unit": "mm" },
        "probability": 0,
        "type": "none"
      }
    },
    {
      "forecastTime": "2026-12-05T11:00+08:00",
      "condition": { "text": "多云", "code": "101" },
      "temperature": { "value": 13.0, "unit": "°C" },
      "precipitation": { "probability": 0.1, "type": "none" }
    },
    {
      "forecastTime": "2026-12-05T12:00+08:00",
      "condition": { "text": "晴", "code": "100" },
      "temperature": { "value": 14.4, "unit": "°C" },
      "precipitation": { "probability": 0.2, "type": "none" }
    },
    {
      "forecastTime": "2026-12-05T13:00+08:00",
      "condition": { "text": "小雪", "code": "402" },
      "temperature": { "value": -9.31, "unit": "°C" },
      "precipitation": { "probability": 0.8, "type": "snow" }
    },
    {
      "forecastTime": "2026-12-05T14:00+08:00",
      "temperature": { "value": 40.0, "unit": "°C" }
    },
    {
      "forecastTime": "2026-12-05T15:00+08:00",
      "temperature": { "value": 15.2, "unit": "°C" },
      "precipitation": { "probability": 1.5, "type": "rain" }
    }
  ]
})JSON";

// /weather/v1/hourly 空数组
static const char* const kWxV1HourlyEmptySample = R"JSON({
  "metadata": { "tag": "empty", "attributions": [] },
  "hours": []
})JSON";

// /weather/v1/hourly 全部条目缺 temperature（关键字段缺失 → 无有效条目 → 失败）
static const char* const kWxV1HourlyNoTempSample = R"JSON({
  "metadata": { "tag": "notemp", "attributions": [] },
  "hours": [
    { "forecastTime": "2026-12-05T10:00+08:00",
      "precipitation": { "probability": 0.3 } },
    { "forecastTime": "2026-12-05T11:00+08:00",
      "condition": { "text": "多云", "code": "101" } }
  ]
})JSON";

// ---- v1 错误形态（HTTP 状态码 + problem+json body；实际链路中 HttpGet 已在
// HTTP 层拒绝非 200，解析器不会见到这些 body——样例用于断言"即使透传也拒绝"
// 的纵深防御，v7 时代 401/402/403 拒绝契约不破） ----

// HTTP 401 鉴权失败（错 Key/Token）
static const char* const kWxV1ErrUnauthorizedSample = R"JSON({
  "error": {
    "status": 401,
    "type": "https://dev.qweather.com/docs/resource/error-code/#unauthorized",
    "title": "Unauthorized",
    "detail": "Authentication failed, please check your KEY or Token."
  }
})JSON";

// HTTP 403 额度不足（NO CREDIT；v7 时代 402/403 订阅档拒绝的 v1 对应形态）
static const char* const kWxV1ErrNoCreditSample = R"JSON({
  "error": {
    "status": 403,
    "type": "https://dev.qweather.com/docs/resource/error-code/#no-credit",
    "title": "No Credit",
    "detail": "There is no enough credit in your account."
  }
})JSON";

// HTTP 400 位置无效（NO SUCH LOCATION；v7 时代 204 空数据的 v1 对应形态之一）
static const char* const kWxV1ErrNoLocationSample = R"JSON({
  "error": {
    "status": 400,
    "type": "https://dev.qweather.com/docs/resource/error-code/#no-such-location",
    "title": "No Such Location",
    "detail": "Invalid parameters, please check your request.",
    "invalidParams": ["latitude"]
  }
})JSON";

// /geo/v2/city/lookup 样例（苏州；GeoAPI v2 不在 v7 停服清单——票 58 不动，
// v1 天气端点消费其 lat/lon 两位小数）
static const char* const kWxGeoSample = R"JSON({
  "code": "200",
  "location": [
    {
      "name": "苏州",
      "id": "101190401",
      "lat": "31.29889",
      "lon": "120.58529",
      "adm2": "苏州",
      "adm1": "江苏省",
      "country": "中国",
      "tz": "Asia/Shanghai",
      "utcOffset": "+08:00",
      "isDst": "0",
      "type": "city",
      "rank": "83",
      "fxLink": "https://www.qweather.com/weather/suzhou-101190401.html"
    }
  ],
  "refer": { "sources": ["QWeather"], "license": ["QWeather Developers License"] }
})JSON";

// /geo/v2/city/lookup 无匹配
static const char* const kWxGeoNoMatchSample = R"JSON({ "code": "404", "location": [] })JSON";

// 非法 JSON
static const char* const kWxBrokenSample = "{ oops not json";

#endif  // RLCD_UI_TESTS_QWEATHER_FIXTURES_H
