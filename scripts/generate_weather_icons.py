#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""天气 App 点阵图标资产生成器（工单 12）。

自绘 6 类天气图标（晴/多云/阴/雨/雪/雾，QWeather 天气现象代码 → 6 类
归并规则见 ui/apps/weather_model.h WeatherIconFromCode），输出 LVGL 9
C 数组资产（RGB565，白=0xFFFF 图形 / 黑=0x0000 背景，与板级既有 icons/*.c
同款格式；不选 I1 索引格式的原因见 generate_world_map.py 头注释——LVGL
bin decoder 会把 I1 运行时转 ARGB8888 爆 RAM）：

    main/boards/waveshare-s3-rlcd-4.2/assets/weather/ui_img_weather_<name>.c

纯标准库（zlib/struct），无 pip 依赖。重新生成：
    python scripts/generate_weather_icons.py [--preview out_dir]
"""
import argparse
import os
import struct
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
BOARD = os.path.join(HERE, "..", "main", "boards", "waveshare-s3-rlcd-4.2")
OUT_DIR = os.path.join(BOARD, "assets", "weather")

S = 48  # 画布边长（48×48：实况行与预报列共用一档尺寸，6 个资产 ≈ 27KB flash）


def new_canvas():
    return [[0] * S for _ in range(S)]


def px_inside(x, y):
    return 0 <= x < S and 0 <= y < S


def disc(cv, cx, cy, r):
    """实心圆（含边缘，1-bit 无抗锯齿）"""
    for y in range(S):
        for x in range(S):
            dx, dy = x + 0.5 - cx, y + 0.5 - cy
            if dx * dx + dy * dy <= r * r and px_inside(x, y):
                cv[y][x] = 1


def rect(cv, x0, y0, x1, y1):
    for y in range(max(0, y0), min(S, y1 + 1)):
        for x in range(max(0, x0), min(S, x1 + 1)):
            cv[y][x] = 1


def ray(cv, cx, cy, ang_deg, r0, r1, half_w=1.3):
    """沿线段 (cx+r0·u, cy+r1·u) 描粗线（圆头），ang_deg 为角度"""
    import math
    a = math.radians(ang_deg)
    ux, uy = math.cos(a), math.sin(a)
    steps = int((r1 - r0) * 4) + 1
    for i in range(steps + 1):
        r = r0 + (r1 - r0) * i / steps
        disc(cv, cx + ux * r, cy + uy * r, half_w)


def sun(cv, cx, cy, r_disc, r_ray0, r_ray1, rays=8, ray_w=1.3):
    disc(cv, cx, cy, r_disc)
    for k in range(rays):
        ray(cv, cx, cy, k * 360.0 / rays, r_ray0, r_ray1, ray_w)


def cloud(cv, cx, cy, scale=1.0):
    """经典点阵云：三团圆弧 + 平底矩形（cy 为云底基线附近）"""
    disc(cv, cx - 9 * scale, cy - 4 * scale, 8.5 * scale)
    disc(cv, cx + 1 * scale, cy - 8 * scale, 11 * scale)
    disc(cv, cx + 12 * scale, cy - 3 * scale, 7.5 * scale)
    rect(cv,
         int(cx - 17 * scale), int(cy - 4 * scale),
         int(cx + 19 * scale), int(cy + 3 * scale))


def slant_drop(cv, x_top, y_top, length, half_w=1.2):
    """雨丝：45° 左下斜线（圆头）"""
    steps = int(length * 3)
    for i in range(steps + 1):
        t = i / steps
        disc(cv, x_top - length * t * 0.5, y_top + length * t * 0.87, half_w)


def snowflake(cv, cx, cy, r):
    """雪花：三交叉短线（点阵风格），负半径段=过圆心的反方向"""
    for ang in (0, 60, 120):
        ray(cv, cx, cy, ang, -r, r, 0.9)


def hbar(cv, x0, x1, y, h=2):
    """圆头水平条（雾）"""
    rect(cv, x0, y, x1, y + h - 1)
    disc(cv, x0, y + h / 2.0 - 0.5, h / 2.0)
    disc(cv, x1, y + h / 2.0 - 0.5, h / 2.0)


# ---------- 6 类图标绘制 ----------

def draw_clear():
    cv = new_canvas()
    sun(cv, 24, 24, 10, 14, 20, rays=8, ray_w=1.6)
    return cv


def draw_partly():
    cv = new_canvas()
    # 后上：小太阳（半被云遮）；前下：云
    sun(cv, 15, 13, 6.5, 9.5, 13.5, rays=8, ray_w=1.2)
    cloud(cv, 27, 33, 1.0)
    return cv


def draw_overcast():
    cv = new_canvas()
    # 双云叠影（阴）：后云轮廓条 + 前云实心
    cloud(cv, 24, 22, 0.72)
    cloud(cv, 24, 34, 1.0)
    return cv


def draw_rain():
    cv = new_canvas()
    cloud(cv, 24, 24, 1.0)
    slant_drop(cv, 15, 31, 11)
    slant_drop(cv, 25, 31, 11)
    slant_drop(cv, 35, 31, 11)
    return cv


def draw_snow():
    cv = new_canvas()
    cloud(cv, 24, 24, 1.0)
    snowflake(cv, 14, 36, 4)
    snowflake(cv, 25, 41, 4)
    snowflake(cv, 36, 36, 4)
    return cv


def draw_fog():
    cv = new_canvas()
    cloud(cv, 24, 22, 0.95)
    hbar(cv, 10, 36, 31)
    hbar(cv, 14, 41, 37)
    hbar(cv, 8, 33, 43)
    return cv


ICONS = [
    ("clear", draw_clear),
    ("partly", draw_partly),
    ("overcast", draw_overcast),
    ("rain", draw_rain),
    ("snow", draw_snow),
    ("fog", draw_fog),
]


def to_rgb565_bytes(cv, invert=False):
    data = bytearray()
    for y in range(S):
        for x in range(S):
            # 白 0xFFFF / 黑 0x0000，小端字节序（与板级 icons/*.c 一致）
            # invert=True：黑图形/白背景（工单 44 天气页反色状态栏区 / 工单 43
            # 方案 B/C 反色时钟带共用，PageChrome 图标同款配色）
            on = (not cv[y][x]) if invert else cv[y][x]
            v = 0xFFFF if on else 0x0000
            data += struct.pack("<H", v)
    return bytes(data)


def emit_c(name, data, inverted=False, sym=None, w=S, h=S):
    # sym 显式可覆盖（工单 43 合并文件 ui_img_weather_inv.c 用 ui_img_weather_inv_<name>）；
    # 默认：工单 44 的 6 个独立反色资产 ui_img_weather_<name>_inv
    # w/h 可覆盖（工单 48 R2：12×10 日出/日落重设计经本管线 inverted=True 出品）
    sym = sym or (f"ui_img_weather_{name}" + ("_inv" if inverted else ""))
    header = ("/* 自动生成的 LVGL 图片数组：天气 App 点阵图标·反色变体（工单 44，勿手改）。\n"
              " * 黑图形/白背景，用于天气页反色状态栏区（白底）。 */") if inverted else \
             ("/* 自动生成的 LVGL 图片数组：天气 App 点阵图标（工单 12，勿手改）。\n"
              " * 重新生成：python scripts/generate_weather_icons.py\n"
              " * 6 类图标 = QWeather 天气现象归并（映射表 ui/apps/weather_model.h）。 */")
    lines = [
        header,
        '#include "lvgl.h"',
        "",
        "#ifndef LV_ATTRIBUTE_MEM_ALIGN",
        "#define LV_ATTRIBUTE_MEM_ALIGN",
        "#endif",
        "",
        f"const LV_ATTRIBUTE_MEM_ALIGN uint8_t {sym}_map[] = {{",
    ]
    row_bytes = w * 2
    for y in range(h):
        row = data[y * row_bytes:(y + 1) * row_bytes]
        lines.append("  " + ",".join(f"0x{b:02x}" for b in row) + ",")
    lines += [
        "};",
        "",
        f"const lv_image_dsc_t {sym} = {{",
        "  .header.magic = LV_IMAGE_HEADER_MAGIC,",
        "  .header.cf = LV_COLOR_FORMAT_RGB565,",
        f"  .header.w = {w},",
        f"  .header.h = {h},",
        f"  .header.stride = {row_bytes},",
        f"  .data_size = {len(data)},",
        f"  .data = {sym}_map,",
        "};",
        "",
    ]
    return "\n".join(lines)


def write_png(path, cv):
    """极简 PNG 输出（预览用，白=255 黑=0 灰度）"""
    raw = bytearray()
    for y in range(S):
        raw.append(0)  # filter none
        for x in range(S):
            raw.append(255 if cv[y][x] else 0)

    def chunk(tag, payload):
        c = struct.pack(">I", len(payload)) + tag + payload
        return c + struct.pack(">I", zlib.crc32(tag + payload) & 0xFFFFFFFF)

    png = b"\x89PNG\r\n\x1a\n"
    png += chunk(b"IHDR", struct.pack(">IIBBBBB", S, S, 8, 0, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(bytes(raw), 9))
    png += chunk(b"IEND", b"")
    with open(path, "wb") as f:
        f.write(png)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--preview", metavar="DIR", help="输出 6 张预览 PNG 到目录")
    args = ap.parse_args()

    os.makedirs(OUT_DIR, exist_ok=True)
    for name, draw in ICONS:
        cv = draw()
        data = to_rgb565_bytes(cv)
        out_c = os.path.join(OUT_DIR, f"ui_img_weather_{name}.c")
        with open(out_c, "w", encoding="utf-8", newline="\n") as f:
            f.write(emit_c(name, data))
        print(f"written {out_c} ({len(data)} bytes data)")
        # 反色变体（工单 44）：黑图形/白背景，天气页反色状态栏区（白底）用
        data_inv = to_rgb565_bytes(cv, invert=True)
        out_inv = os.path.join(OUT_DIR, f"ui_img_weather_{name}_inv.c")
        with open(out_inv, "w", encoding="utf-8", newline="\n") as f:
            f.write(emit_c(f"{name}", data_inv, inverted=True))
        print(f"written {out_inv} ({len(data_inv)} bytes data)")
        if args.preview:
            os.makedirs(args.preview, exist_ok=True)
            write_png(os.path.join(args.preview, f"weather_{name}.png"), cv)
    # 工单 43 方案 B/C：反色时钟带（白底横幅）用黑形白底变体，6 符号单文件
    inv_path = os.path.join(OUT_DIR, "ui_img_weather_inv.c")
    with open(inv_path, "w", encoding="utf-8", newline="\n") as f:
        first = True
        for name, draw in ICONS:
            cv = draw()
            data = to_rgb565_bytes(cv, invert=True)
            if not first:
                f.write("\n")
            first = False
            f.write(emit_c(name, data, sym=f"ui_img_weather_inv_{name}"))  # 头部沿用工单 12 默认注释（43 已提交资产字节稳定）
    print(f"written {inv_path} (inverted x{len(ICONS)})")
    print(f"OK: {len(ICONS)} icons (+{len(ICONS)} inverted + 1 combined) -> {OUT_DIR}")


if __name__ == "__main__":
    main()
