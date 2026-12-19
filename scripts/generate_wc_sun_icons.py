#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""世界时钟 v2 日出/日落/昼长小图标资产生成器（工单 45 Round 2）。

用户验收批注（round1 fig⑨）：底部信息区除城市名外全部英文化/图标化——
"出/落/昼" 三个汉字标签改 1-bit 小图标（地平线+升/降箭头太阳、太阳+双向箭头），
星期改英文缩写，"夏令" 改 DST。

图标纪律（与全局 1-bit 资产一致）：圆润粗笔画（实心穹顶/圆盘 + 2px 箭杆）、
12×10 px（行高 20px 内垂直居中 y+5）、白-on-黑 RGB565（底部黑底信息区直接
融合，零 recolor）。三图标同画布尺寸保证行内对齐。

输出（LVGL 9 C 数组，与 assets/icons/*.c 同格式）：
    main/boards/waveshare-s3-rlcd-4.2/assets/icons/ui_img_wc_sunrise.c
    main/boards/waveshare-s3-rlcd-4.2/assets/icons/ui_img_wc_sunset.c
    main/boards/waveshare-s3-rlcd-4.2/assets/icons/ui_img_wc_daylen.c
设备构建经 main/CMakeLists.txt 的 boards/<type>/assets/*.c GLOB_RECURSE 自动收录；
模拟器经 sim/CMakeLists.txt 显式列表。

用法：
    python scripts/generate_wc_sun_icons.py [--gallery out.png] [--quiet]
确定性输出，可复现。纯标准库。
"""
import argparse
import os
import struct
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
OUT_DIR = os.path.join(HERE, "..", "main", "boards", "waveshare-s3-rlcd-4.2",
                       "assets", "icons")

W, H = 12, 10

# '.' = 黑（背景）, '#' = 白（笔画）
# 设计纪律（1-bit 小尺寸）：箭头与太阳左右分区（1px 黑缝隔离），穹顶/圆盘实心
# 粗笔画；日出=穹顶悬浮地平线上方（上升感）+ 左置上箭头；日落=穹顶坐落地平线
# （下沉感）+ 左置下箭头；昼长=整日圆盘 + 下方水平双向箭头（跨度语义）。
SUNRISE = (  # 左：上箭头；右：地平线上悬浮半日
    ".##.........",
    "####........",
    ".##.........",
    ".##...#####.",
    ".##..#######",
    ".##..#######",
    ".##..#######",
    "............",
    "############",
    "............",
)
SUNSET = (  # 左：下箭头；右：坐落地平线的半日
    ".##.........",
    ".##.........",
    ".##.........",
    ".##...#####.",
    ".##..#######",
    ".##..#######",
    "####.#######",
    ".##.########",
    "............",
    "............",
)
DAYLEN = (  # 整日圆盘 + 水平双向箭头（昼长跨度）
    "..######....",
    ".########...",
    ".########...",
    ".########...",
    "..######....",
    "............",
    "............",
    "#..........#",
    "############",
    "#..........#",
)

ICONS = (
    ("wc_sunrise", SUNRISE),
    ("wc_sunset", SUNSET),
    ("wc_daylen", DAYLEN),
)


def check(rows):
    assert len(rows) == H, "height != %d" % H
    for r in rows:
        assert len(r) == W and set(r) <= {".", "#"}, "bad row: %r" % r


def write_c_array(name, rows):
    lines = ["/* 自动生成，请勿手改：世界时钟日出/日落/昼长小图标（工单 45 R2）。",
             " * 重新生成：python scripts/generate_wc_sun_icons.py",
             " * 12x10 白-on-黑 RGB565（底部黑底信息区直接融合）。",
             " */",
             '#include "lvgl.h"',
             "",
             "#ifndef LV_ATTRIBUTE_MEM_ALIGN",
             "#define LV_ATTRIBUTE_MEM_ALIGN",
             "#endif",
             "",
             "const LV_ATTRIBUTE_MEM_ALIGN uint8_t ui_img_%s_map[] = {" % name]
    row_bytes = []
    for r in rows:
        row = []
        for ch in r:
            v = 0xFF if ch == "#" else 0x00
            row.append("0x%02x,0x%02x" % (v, v))  # RGB565 LE 纯黑/白
        row_bytes.append("  " + ",".join(row))
    lines.append(",\n".join(row_bytes))
    lines.append("};")
    lines.append("")
    lines.append("const lv_image_dsc_t ui_img_%s = {" % name)
    lines += [
        "  .header.magic = LV_IMAGE_HEADER_MAGIC,",
        "  .header.cf = LV_COLOR_FORMAT_RGB565,",
        "  .header.w = %d," % W,
        "  .header.h = %d," % H,
        "  .header.stride = %d," % (W * 2),
        "  .data_size = %d," % (W * H * 2),
        "  .data = ui_img_%s_map," % name,
        "};",
    ]
    path = os.path.join(OUT_DIR, "ui_img_%s.c" % name)
    os.makedirs(OUT_DIR, exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(lines) + "\n")
    return path


def write_gallery(path, zoom=8):
    """三图标放大画廊 PNG（灰度 NEAREST 放大），供验收页过目。"""
    gap = 4
    cols = len(ICONS)
    img_w = cols * W + (cols - 1) * gap
    raw = bytearray()
    for y in range(H):
        line = bytearray()
        for ci, (_name, rows) in enumerate(ICONS):
            for x in range(W):
                line.extend(bytes([255 if rows[y][x] == "#" else 0]) * zoom)
            if ci < cols - 1:
                line.extend(b"\x00" * (gap * zoom))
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
    ap = argparse.ArgumentParser(description="生成世界时钟日出/日落/昼长图标")
    ap.add_argument("--gallery", default=None, help="额外输出放大画廊 PNG 路径")
    ap.add_argument("--zoom", type=int, default=8)
    ap.add_argument("--quiet", action="store_true")
    args = ap.parse_args()

    for name, rows in ICONS:
        check(rows)
        p = write_c_array(name, rows)
        if not args.quiet:
            print("written %s (%d B)" % (os.path.normpath(p), os.path.getsize(p)))
    if args.gallery:
        g = write_gallery(args.gallery, args.zoom)
        if not args.quiet:
            print("gallery written %s" % g)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
