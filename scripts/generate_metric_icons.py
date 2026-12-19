#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""天气信息头部指标小图标资产生成器（工单 48；R2 重设计日出/日落）。

R1：湿度水滴/UV 太阳/风掠线三符号 + 世界时钟位图简单反色的日出/日落。
R2（用户批注 fig㉕"日出日落图标不好看"）：日出/日落按指标图标风格语言
**重新设计**（太阳穹顶+地平线+箭头语义、圆润实心粗笔画 1-bit 纪律、2px 地平线），
经 generate_weather_icons.py 的 emit_c(inverted=True) 管线出品（44 号票先例，
黑图形/白背景 = 反色头部专用）；世界时钟页自己的 wc 图标不动（该页已验收），
R1 的简单反色资产 ui_img_wc_sunrise_inv/sunset_inv 拆除。

设计语义（12×10，与湿度/UV/风同语言）：
- 日出 = 悬浮穹顶（离地平线 1px 隙 = 上升感）+ 左置上箭头 + 2px 地平线；
- 日落 = 坐落地平线穹顶（下沉感）+ 左置下箭头 + 2px 地平线；
- 成对条件（票面）：黑-on-白位置（反色头部）保留日出落图标 → 出品 _inv；
  白-on-黑位置无新设计消费方（主页改文字行、世界时钟沿用 wc 原图标）→ 不单出。

输出（LVGL 9 C 数组）：
    assets/weather/ui_img_sunrise_inv.c / ui_img_sunset_inv.c   （emit_c 管线）
    assets/icons/ui_img_met_humidity_inv.c / met_uv_inv / met_wind_inv
设备构建经 main/CMakeLists.txt GLOB_RECURSE 自动收录；模拟器经 sim/CMakeLists.txt 显式列表。

用法：
    python scripts/generate_metric_icons.py [--gallery out.png] [--quiet]
确定性输出，可复现。纯标准库。
"""
import argparse
import os
import struct
import sys
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from generate_weather_icons import emit_c  # 工单 44 管线（R2 起 w/h 可覆盖）
from generate_wc_sun_icons import DAYLEN   # 昼长跨度位图单一来源（工单 52 反色变体）

BOARD = os.path.join(HERE, "..", "main", "boards", "waveshare-s3-rlcd-4.2")
OUT_WEATHER = os.path.join(BOARD, "assets", "weather")
OUT_ICONS = os.path.join(BOARD, "assets", "icons")

W, H = 12, 10

# '.' = 白（反色底）, '#' = 黑（笔画）—— _inv 黑-on-白语义
SUNRISE = (  # 悬浮穹顶 + 上箭头 + 2px 地平线（上升感）
    "...##.......",
    "..####......",
    "...##.......",
    "...##.####..",
    "...##.######",
    "...##.######",
    "...##.######",
    "............",
    "############",
    "############",
)
SUNSET = (  # 坐落地平线穹顶 + 下箭头 + 2px 地平线（下沉感）
    "...##.......",
    "...##.......",
    "...##.......",
    "...##.......",
    "...##.####..",
    "..##########",
    "...##.######",
    "......######",
    "############",
    "############",
)
HUMIDITY = (  # 实心水滴（尖端朝上，底部圆弧）
    ".....##.....",
    ".....##.....",
    "....####....",
    "....####....",
    "...######...",
    "..########..",
    ".##########.",
    ".##########.",
    "..########..",
    "...######...",
)
UV = (  # 实心圆盘 + 8 射线（与日出图标的"半日+地平线"明确区分）
    ".....##.....",
    "..#..##..#..",
    ".....##.....",
    "...######...",
    "##.######.##",
    "##.######.##",
    "...######...",
    ".....##.....",
    "..#..##..#..",
    ".....##.....",
)
WIND = (  # 三条 2px 横掠线（长/更长/短，风速语感）
    "............",
    ".#########..",
    ".#########..",
    "............",
    ".###########",
    ".###########",
    "............",
    "..#######...",
    "..#######...",
    "............",
)
FEELS = (  # 体感温度计：2px 竖杆 + 实心圆泡（工单 52）
    "....##......",
    "....##......",
    "....##......",
    "....##......",
    "...####.....",
    "..######....",
    ".########...",
    ".########...",
    "..######....",
    "............",
)
POP = (  # 降水概率伞：实心伞盖 + 2px 伞杆 + 左勾柄（工单 52）
    ".....##.....",
    "..########..",
    ".##########.",
    "############",
    ".....##.....",
    ".....##.....",
    ".....##.....",
    ".....##.....",
    "..####......",
    "............",
)
PRESSURE = (  # 气压表盘：2px 圆环 + 竖-右折针（工单 53；hPa 语义）
    "..########..",
    ".##########.",
    "###......###",
    "##...##...##",
    "##...##...##",
    "##...####.##",
    "###......###",
    ".##########.",
    "..########..",
    "............",
)
VIS = (  # 能见度眼睛：杏仁眼眶 + 实心瞳（工单 53；km 语义）
    "............",
    "..########..",
    ".##......##.",
    "##..####..##",
    "#..######..#",
    "#..######..#",
    "##..####..##",
    ".##......##.",
    "..########..",
    "............",
)
CLOUD = (  # 云量：圆顶实心云（工单 53；% 语义）
    "............",
    "...#####....",
    "..#######...",
    ".##########.",
    "############",
    "############",
    ".##########.",
    "............",
    "............",
    "............",
)

# (符号名, 位图, 输出目录, C 符号名)；DAYLEN 位图单一来源 = generate_wc_sun_icons
# （世界时钟昼长图标，白-on-黑原语义；此处经 invert 管线出黑-on-白反色变体，
# 工单 52 温度范围格消费；世界时钟页原资产不动）
ICONS = (
    ("sunrise", SUNRISE, OUT_WEATHER, "ui_img_sunrise_inv"),
    ("sunset", SUNSET, OUT_WEATHER, "ui_img_sunset_inv"),
    ("humidity", HUMIDITY, OUT_ICONS, "ui_img_met_humidity_inv"),
    ("uv", UV, OUT_ICONS, "ui_img_met_uv_inv"),
    ("wind", WIND, OUT_ICONS, "ui_img_met_wind_inv"),
    ("feels", FEELS, OUT_ICONS, "ui_img_met_feels_inv"),
    ("pop", POP, OUT_ICONS, "ui_img_met_pop_inv"),
    ("daylen", DAYLEN, OUT_ICONS, "ui_img_wc_daylen_inv"),
    # 工单 53：气压/能见度/云量三新图标（黑-on-白 _inv 管线同款）
    ("pressure", PRESSURE, OUT_ICONS, "ui_img_met_pressure_inv"),
    ("vis", VIS, OUT_ICONS, "ui_img_met_vis_inv"),
    ("cloud", CLOUD, OUT_ICONS, "ui_img_met_cloud_inv"),
)


def check(rows):
    assert len(rows) == H, "height != %d" % H
    for r in rows:
        assert len(r) == W and set(r) <= {".", "#"}, "bad row: %r" % r


def to_rgb565(rows, invert=True):
    """12×10 位图 → RGB565 LE 字节；invert=True = 黑图形/白背景（_inv 管线）。"""
    data = bytearray()
    for r in rows:
        for ch in r:
            on = (ch == ".") if invert else (ch == "#")
            v = 0xFFFF if on else 0x0000
            data += struct.pack("<H", v)
    return bytes(data)


def write_gallery(path, zoom=8):
    """五图标放大画廊 PNG（白底黑图形，NEAREST 放大），供验收页像素级检视。"""
    gap = 4
    cols = len(ICONS)
    img_w = cols * W + (cols - 1) * gap
    raw = bytearray()
    for y in range(H):
        line = bytearray()
        for ci, (_n, rows, _d, _s) in enumerate(ICONS):
            for x in range(W):
                line.extend(bytes([0 if rows[y][x] == "#" else 255]) * zoom)
            if ci < cols - 1:
                line.extend(b"\xff" * (gap * zoom))
        for _ in range(zoom):
            raw.append(0)  # filter: none
            raw.extend(line)

    def chunk(tag, data):
        c = tag + data
        return struct.pack(">I", len(data)) + c + struct.pack(">I", zlib.crc32(c))

    w = img_w * zoom
    h = H * zoom
    png = b"\x89PNG\r\n\x1a\n"
    png += chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 0, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(bytes(raw), 9))
    png += chunk(b"IEND", b"")
    with open(path, "wb") as f:
        f.write(png)
    return path


def main():
    ap = argparse.ArgumentParser(description="生成天气信息头部指标小图标（工单 48 R2）")
    ap.add_argument("--gallery", default=None, help="额外输出放大画廊 PNG 路径")
    ap.add_argument("--zoom", type=int, default=8)
    ap.add_argument("--quiet", action="store_true")
    args = ap.parse_args()

    for name, rows, out_dir, sym in ICONS:
        check(rows)
        data = to_rgb565(rows, invert=True)
        src = emit_c(name, data, inverted=True, sym=sym, w=W, h=H)
        os.makedirs(out_dir, exist_ok=True)
        path = os.path.join(out_dir, sym + ".c")
        with open(path, "w", encoding="utf-8", newline="\n") as f:
            f.write(src)
        if not args.quiet:
            print("written %s (%d B data)" % (os.path.normpath(path), len(data)))
    if args.gallery:
        g = write_gallery(args.gallery, args.zoom)
        if not args.quiet:
            print("gallery written %s" % g)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
