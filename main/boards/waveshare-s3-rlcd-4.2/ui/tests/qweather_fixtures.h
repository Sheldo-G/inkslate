#ifndef RLCD_UI_TESTS_QWEATHER_FIXTURES_H
#define RLCD_UI_TESTS_QWEATHER_FIXTURES_H

// QWeather WebAPI v7 固定响应样例（工单 12 宿主测试用）。
// 来源：dev.qweather.com 官方文档响应示例字段形态（/v7/weather/now、
// /v7/weather/7d、/geo/v2/city/lookup），数值为手工构造的测试值。
// v7 特点：数值字段全部是字符串（"12"）、湿度为百分比、风速 km/h、
// windDir 带"风"字、sunrise/sunset 为 "HH:MM"。

// /v7/weather/now 完整样例（2026-12-05 09:30 苏州）
static const char* const kWxNowSample = R"JSON({
  "code": "200",
  "updateTime": "2026-12-05T09:35+08:00",
  "fxLink": "https://www.qweather.com/weather/suzhou-101190401.html",
  "now": {
    "obsTime": "2026-12-05T09:30+08:00",
    "temp": "12",
    "feelsLike": "4",
    "icon": "101",
    "text": "多云",
    "wind360": "45",
    "windDir": "东北风",
    "windScale": "3",
    "windSpeed": "33",
    "humidity": "100",
    "precip": "0.0",
    "pressure": "1018",
    "vis": "25",
    "cloud": "40",
    "dew": "-1"
  },
  "refer": {
    "sources": ["QWeather"],
    "license": ["QWeather Developers License"]
  }
})JSON";

// /v7/weather/now 缺字段样例（无 humidity/windSpeed/feelsLike/icon）
static const char* const kWxNowMinimalSample = R"JSON({
  "code": "200",
  "updateTime": "2026-12-05T09:35+08:00",
  "now": { "obsTime": "2026-12-05T09:30+08:00", "temp": "-9", "text": "晴",
           "windDir": "西北风", "windScale": "2" }
})JSON";

// /v7/weather/now 鉴权失败
static const char* const kWxNowAuthFailSample = R"JSON({
  "code": "401", "updateTime": "2026-12-05T09:35+08:00"
})JSON";

// /v7/weather/7d 样例（取 2 天，含雷阵雨归并 + 极寒 -9°）
static const char* const kWx7dSample = R"JSON({
  "code": "200",
  "updateTime": "2026-12-05T11:00+08:00",
  "daily": [
    {
      "fxDate": "2026-12-05",
      "sunrise": "06:32",
      "sunset": "16:51",
      "moonrise": "17:20",
      "moonSet": "07:42",
      "moonPhase": "满月",
      "tempMax": "14",
      "tempMin": "8",
      "iconDay": "101",
      "textDay": "多云",
      "iconNight": "104",
      "textNight": "阴",
      "wind360Day": "45",
      "windDirDay": "东北风",
      "windScaleDay": "3",
      "windSpeedDay": "33",
      "humidity": "62",
      "precip": "0.0",
      "uvIndex": "5",
      "pressure": "1020"
    },
    {
      "fxDate": "2026-12-06",
      "sunrise": "06:33",
      "sunset": "16:50",
      "tempMax": "13",
      "tempMin": "-9",
      "iconDay": "302",
      "textDay": "雷阵雨",
      "uvIndex": "2",
      "humidity": "80"
    }
  ]
})JSON";

// /v7/weather/7d 零结果（城市无预报数据）
static const char* const kWx7dEmptySample =
    R"JSON({ "code": "204", "updateTime": "", "daily": [] })JSON";

// /geo/v2/city/lookup 样例（苏州）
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

// /v7/weather/24h 样例（工单 44：6 条，含温度极值 -9/40、pop 缺失、icon/text 缺失）。
// fxTime 形态与 now/7d 一致（ISO8601 本地时间 + 时区偏移）。
static const char* const kWx24hSample = R"JSON({
  "code": "200",
  "updateTime": "2026-12-05T09:35+08:00",
  "fxLink": "https://www.qweather.com/weather/suzhou-101190401.html",
  "hourly": [
    { "fxTime": "2026-12-05T10:00+08:00", "temp": "12", "icon": "101", "text": "多云",
      "pop": "0", "humidity": "62", "windDir": "东北风", "windScale": "3", "windSpeed": "33" },
    { "fxTime": "2026-12-05T11:00+08:00", "temp": "13", "icon": "101", "text": "多云", "pop": "10" },
    { "fxTime": "2026-12-05T12:00+08:00", "temp": "14", "icon": "100", "text": "晴", "pop": "20" },
    { "fxTime": "2026-12-05T13:00+08:00", "temp": "-9", "icon": "402", "text": "小雪", "pop": "80" },
    { "fxTime": "2026-12-05T14:00+08:00", "temp": "40" },
    { "fxTime": "2026-12-05T15:00+08:00", "temp": "15", "pop": "150" }
  ],
  "refer": { "sources": ["QWeather"], "license": ["QWeather Developers License"] }
})JSON";

// /v7/weather/24h 空数组（城市无逐小时数据）
static const char* const kWx24hEmptySample =
    R"JSON({ "code": "204", "updateTime": "", "hourly": [] })JSON";

// /v7/weather/24h 订阅档不含（免费订阅不带 24h 时的形态之一；402 超额/403 无权限同走
// ParseOkRoot code!="200" 拒绝分支）
static const char* const kWx24hDeniedSample = R"JSON({
  "code": "402", "updateTime": "2026-12-05T09:35+08:00"
})JSON";

// /v7/weather/24h 全部条目缺 temp（关键字段缺失 → 无有效条目 → 失败）
static const char* const kWx24hNoTempSample = R"JSON({
  "code": "200",
  "hourly": [
    { "fxTime": "2026-12-05T10:00+08:00", "pop": "30" },
    { "fxTime": "2026-12-05T11:00+08:00", "text": "多云" }
  ]
})JSON";

// 非法 JSON
static const char* const kWxBrokenSample = "{ oops not json";

#endif  // RLCD_UI_TESTS_QWEATHER_FIXTURES_H
