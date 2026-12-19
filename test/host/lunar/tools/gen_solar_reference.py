#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""工单 45：太阳位置/日出日落断言参考值生成器（机械转录，勿手改测试字面量）。

参考源 = astral 3.2（NOAA 太阳公式的独立成熟实现，精度 ~1 分钟；与本仓库
lunar/tools/gen_data.py 用公开天文算法生成参考值的惯例一致）。生成 C++ 字面量
块供 solar_position_test.cc 内嵌（值全部对应固定日期/坐标，稳定可复现）。

用法：python tools/gen_solar_reference.py
"""
import datetime as dt

from astral import LocationInfo
from astral.sun import (eq_of_time, julianday, julianday_to_juliancentury,
                        noon, sun_apparent_long, sun_declination, sunrise,
                        sunset)

CITIES = [
    # (名, 纬度, 经度, 时区偏移小时, 日期, 说明)
    ("北京夏至", 39.90, 116.41, 8, (2026, 6, 21), "夏至日，无 DST"),
    ("伦敦冬至", 51.51, -0.13, 0, (2026, 12, 21), "冬至日，GMT"),
    ("纽约春分", 40.71, -74.01, -4, (2026, 3, 20), "春分日，EDT(-4)"),
    ("悉尼冬至", -33.87, 151.21, 10, (2026, 6, 21), "南半球冬至，AEST"),
    ("德里7月1日", 28.61, 77.21, 5.5, (2026, 7, 1), "半小时时区"),
    ("柏林7月1日", 52.52, 13.40, 2, (2026, 7, 1), "CEST(+2)"),
    ("赤道春分", 0.0, 0.0, 0, (2026, 3, 20), "赤道春分：昼长≈12h07m"),
    ("斯瓦尔巴夏至", 78.22, 15.63, 2, (2026, 6, 21), "极昼"),
    ("斯瓦尔巴冬至", 78.22, 15.63, 1, (2026, 12, 21), "极夜"),
]

# 太阳黄经/赤纬/均时差交叉验证采样时刻（UTC）
LON_SAMPLES = [
    (2026, 1, 1, 0, 0), (2026, 3, 20, 14, 46), (2026, 6, 21, 8, 25),
    (2026, 7, 1, 12, 0), (2026, 9, 23, 0, 5), (2026, 12, 21, 20, 50),
    (2027, 5, 15, 6, 30), (2025, 11, 3, 12, 0), (2026, 2, 11, 12, 0),
]

# 太阳正午（subsolar lon == 观测点经度 的 UTC 时刻）采样城市
NOON_CITIES = [
    ("北京", 116.41), ("伦敦", -0.13), ("纽约", -74.01), ("悉尼", 151.21),
    ("檀香山", -157.86), ("新德里", 77.21),
]


def main():
    print("// ---- 日出日落参考（astral 3.2，NOAA 公式；polar 0=正常 1=极昼 2=极夜） ----")
    print("// 分钟数 = 当地日 0 点起（sr_min/ss_min 可 >1440 或 <0：跨日边界）")
    for name, lat, lon, tzoff, (y, mo, d), _note in CITIES:
        tz = dt.timezone(dt.timedelta(hours=tzoff))
        loc = LocationInfo(name, "", tz, lat, lon)
        date = dt.date(y, mo, d)
        try:
            sr = sunrise(loc.observer, date, tz)
            ss = sunset(loc.observer, date, tz)
            local_sr = sr.astimezone(tz)
            local_ss = ss.astimezone(tz)
            day0 = dt.datetime(y, mo, d, tzinfo=tz)
            sr_min = int((local_sr - day0).total_seconds() // 60)
            ss_min = int((local_ss - day0).total_seconds() // 60)
            len_min = int((ss - sr).total_seconds() // 60)
            polar = 0
            print('    {"%s", %.2f, %.2f, %d, %d, %d, %d, %d, %d, %d, %d},  // %s'
                  % (name, lat, lon, int(tzoff * 60), y, mo, d,
                     sr_min, ss_min, len_min, polar, _note))
        except ValueError:
            polar = 1 if mo in (4, 5, 6, 7, 8) else 2
            print('    {"%s", %.2f, %.2f, %d, %d, %d, %d, %d, %d, %d, %d},  // %s'
                  % (name, lat, lon, int(tzoff * 60), y, mo, d,
                     -1, -1, -1, polar, _note))

    print()
    print("// ---- 太阳视黄经/赤纬/均时差交叉验证采样（astral） ----")
    for (y, mo, d, h, mi) in LON_SAMPLES:
        t = dt.datetime(y, mo, d, h, mi, tzinfo=dt.timezone.utc)
        jc = julianday_to_juliancentury(julianday(t))
        lon = sun_apparent_long(jc)
        dec = sun_declination(jc)
        eot = eq_of_time(jc)  # 分钟（apparent - mean）
        print("    {%d, %.6f, %.6f, %.4f},  // %s UTC"
              % (int(t.timestamp()), lon, dec, eot,
                 t.strftime("%Y-%m-%d %H:%M")))

    print()
    print("// ---- 太阳正午 UTC 时刻（subsolar lon == 城市经度 断言） ----")
    for name, lon in NOON_CITIES:
        date = dt.date(2026, 7, 1)
        tz = dt.timezone.utc
        obs = LocationInfo(name, '', 'UTC', 0, lon).observer
        noon_t = noon(obs, date, tz)
        print('    {"%s", %.2f, %d},  // %s UTC'
              % (name, lon, int(noon_t.timestamp()),
                 noon_t.strftime("%H:%M:%S")))


if __name__ == "__main__":
    main()
