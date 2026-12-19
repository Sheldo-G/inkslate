#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""GNU Unifont 16.0.04 子集 → LVGL 1bpp 点阵字体生成器（工单 45 R3）。

用户批注（round2）：世界时钟底部信息区"空间挤、字体显示不全"——根因是
font_puhui_16_4 为 4bpp 抗锯齿轮廓字体，在本机 1-bit 阈值管线（RGB565 <0x7FFF
→黑）下灰阶笔画被阈值侵蚀（冒号/加号/数字细边缺笔画）；Unifont 16 为原生
1bpp 位图字体，像素级精确复现，半角 8×16 / 全角 16×16。

输入：main/boards/waveshare-s3-rlcd-4.2/assets/unifont/unifont-16.0.04-subset.hex
（ASCII 0x20..0x7E 95 行原样抽取；来源/许可/校验见该目录 README.md——
GPLv2+ 字体嵌入例外 / OFL-1.1 双许可，署名 GNU Unifont 16.0.04 (c) Roman
Czyborra et al.）。

输出：main/boards/waveshare-s3-rlcd-4.2/assets/fonts/font_wc_uni16.c
（lv_font_fmt_txt 结构，与 lv_font_conv / font_hint_5x7 同打包规则：1bpp、
行内 MSB 在前、字形间字节对齐；8×16 半角位图 = hex 行 16 字节原样；
adv 8px、line_height 16、base_line 0 → 字形盒顶与 label y 精确对齐）。

抽取范围最小化（flash 纪律）：ASCII 95 字形（bitmap 94×16=1504B，
全资产 ~2.6KB）+ 工单 48 R2 增补 ↑/↓ 两字形（自绘 8×16，+32B bitmap；
上游 subset.hex 无箭头码点且 GNU ftp/国内镜像本环境不可达，增补位图在
EXTRA_GLYPHS 显式声明，不混入上游署名范围）；扩码点 = 增抽 subset.hex 行
+ 本脚本 CODEPOINTS 增项重跑。

用法：python scripts/generate_unifont_glyphs.py [--gallery out.png] [--quiet]
纯标准库，确定性可复现。
"""
import argparse
import os
import struct
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
BOARD = os.path.join(HERE, "..", "main", "boards", "waveshare-s3-rlcd-4.2")
HEX = os.path.join(BOARD, "assets", "unifont", "unifont-16.0.04-subset.hex")
OUT = os.path.join(BOARD, "assets", "fonts", "font_wc_uni16.c")

# 本票抽取码点：ASCII 可打印 95（底部信息区数字/英文/符号全集）。
CODEPOINTS = list(range(0x20, 0x7F))

# 工单 48 R2 增补码点：↑/↓（主页时钟带日出日落文字行 "↑06:32 ↓17:45"）。
# 工单 52 R1 增补码点：°（横幅多指标格温度/温度范围符号 "24°"/"8/15°"）。
# 上游 subset.hex 仅 ASCII 95 行（无这些码点），GNU ftp 及国内镜像在本环境不可达
# （2026-12 实测 SSL 超时/404）——增补字形按 Unifont 视觉语言（2px 竖杆 + 经典
# 三角箭头 / 4px 圆环、16px 盒内顶部对齐）项目自绘，与 ASCII 子集同打包规则；
# 来源署名仅限 ASCII 部分（assets/unifont/README.md），自绘增补不引入上游许可义务。
# 注意（工单 48 R3 教训）：增补码点彼此**不连续**（00B0/2191/2193），cmap 必须
# 一码点一 range（单码点 range），严禁写连续区间。
EXTRA_GLYPHS = {
    0x00B0: bytes([0x00, 0x00, 0x3C, 0x66, 0x66, 0x3C, 0x00, 0x00,
                   0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00]),  # °
    0x2191: bytes([0x18, 0x3C, 0x7E, 0x5A, 0x18, 0x18, 0x18, 0x18,
                   0x18, 0x18, 0x18, 0x18, 0x18, 0x18, 0x18, 0x00]),  # ↑
    0x2193: bytes([0x18, 0x18, 0x18, 0x18, 0x18, 0x18, 0x18, 0x18,
                   0x18, 0x18, 0x18, 0x5A, 0x7E, 0x3C, 0x18, 0x00]),  # ↓
}
CODEPOINTS += [0x00B0, 0x2191, 0x2193]

ADV = 8           # 半角前进宽（px）
ADV_W = ADV * 16  # lv_font_fmt_txt：adv 以 1/16 px 存储
BOX_W, BOX_H = 8, 16
LINE_HEIGHT = 16
BASE_LINE = 0


def load_hex(path):
    """返回 {codepoint: bytes(16 或 32)}；校验行格式与宽度。"""
    out = {}
    with open(path, "r", encoding="utf-8") as f:
        for ln, line in enumerate(f, 1):
            line = line.strip()
            if not line:
                continue
            cp_s, hex_s = line.split(":")
            cp = int(cp_s, 16)
            raw = bytes.fromhex(hex_s)
            if len(raw) not in (16, 32):
                raise ValueError("line %d: 非 8x16/16x16 字形" % ln)
            out[cp] = raw
    return out


def build(glyphs):
    bitmap = bytearray()
    dsc = ["    {.bitmap_index = 0, .adv_w = 0, .box_w = 0, .box_h = 0, "
           ".ofs_x = 0, .ofs_y = 0} /* id = 0 reserved */,"]
    for cp in CODEPOINTS:
        ch = chr(cp)
        if ch == ' ':
            dsc.append("    {.bitmap_index = 0, .adv_w = %d, .box_w = 0, "
                       ".box_h = 0, .ofs_x = 0, .ofs_y = 0}," % ADV_W)
            continue
        raw = glyphs[cp]
        if len(raw) != 16:
            raise ValueError("U+%04X 非半角 8x16，本字体仅支持半角子集" % cp)
        idx = len(bitmap)
        bitmap += raw  # hex 行字节 = 行优先 MSB 在前 1bpp，原样入库
        dsc.append("    {.bitmap_index = %d, .adv_w = %d, .box_w = %d, "
                   ".box_h = %d, .ofs_x = 0, .ofs_y = 0},"
                   % (idx, ADV_W, BOX_W, BOX_H))

    lines = [
        "/* GNU Unifont 16.0.04 ASCII 子集 1bpp 点阵字体（工单 45 R3，勿手改）。",
        " * 来源：assets/unifont/unifont-16.0.04-subset.hex（GNU Unifont 16.0.04,",
        " * (c) Roman Czyborra et al.；GPLv2+ 字体嵌入例外 / OFL-1.1 双许可，",
        " * 评估与校验见 assets/unifont/README.md）。",
        " * 重新生成：python scripts/generate_unifont_glyphs.py",
        " * 1bpp / 无压缩 / 无 kerning；ASCII 32..126 + ↑(U+2191)/↓(U+2193) 增补",
        " * （工单 48 R2，自绘）；adv 8px；line_height 16；",
        " * 位打包规则与 lv_font_conv 一致（行内 MSB 在前、字形间字节对齐）。 */",
        '#include "lvgl.h"',
        "",
        "#ifndef FONT_WC_UNI16",
        "#define FONT_WC_UNI16 1",
        "#endif",
        "",
        "#if FONT_WC_UNI16",
        "",
        "/*-----------------",
        " *    BITMAPS",
        " *----------------*/",
        "",
        "static LV_ATTRIBUTE_LARGE_CONST const uint8_t glyph_bitmap[] = {",
    ]
    for i in range(0, len(bitmap), 16):
        lines.append("    " + ", ".join("0x%02x" % b for b in bitmap[i:i + 16]) + ",")
    lines += [
        "};",
        "",
        "/*-----------------",
        " *   GLYPH DESCRIPTORS",
        " *----------------*/",
        "",
        "static const lv_font_fmt_txt_glyph_dsc_t glyph_dsc[] = {",
    ]
    lines += dsc
    lines += [
        "};",
        "",
        "/*-----------------",
        " *   CHARACTER MAPPING",
        " *----------------*/",
        "",
        "static const lv_font_fmt_txt_cmap_t cmaps[] =",
        "{",
        "    {",
        "        .range_start = 32, .range_length = 95, .glyph_id_start = 1,",
        "        .unicode_list = NULL, .glyph_id_ofs_list = NULL, .list_length = 0,",
        "        .type = LV_FONT_FMT_TXT_CMAP_FORMAT0_TINY",
        "    },",
        "    {",
        "        /* 工单 52 R1：° 单码点 range（glyph id 96；48 R3 教训：增补码点",
        "         * 不连续，一码点一 range） */",
        "        .range_start = 176, .range_length = 1, .glyph_id_start = 96,",
        "        .unicode_list = NULL, .glyph_id_ofs_list = NULL, .list_length = 0,",
        "        .type = LV_FONT_FMT_TXT_CMAP_FORMAT0_TINY",
        "    },",
        "    {",
        "        /* 工单 48 R2：↑ 增补（glyph id 97）。R3 修复：↑/↓ 码点不连续",
        "         * （2191/2193，隔 2192），R2 误写连续 range_length=2 使 →(2193-1)",
        "         * 映射落到 ↓ 位图、↓(2193) 查表落空渲染 tofu 白框——拆为两个",
        "         * 单码点 range（48 R3 用户终审批注 2 根因）。 */",
        "        .range_start = 8593, .range_length = 1, .glyph_id_start = 97,",
        "        .unicode_list = NULL, .glyph_id_ofs_list = NULL, .list_length = 0,",
        "        .type = LV_FONT_FMT_TXT_CMAP_FORMAT0_TINY",
        "    },",
        "    {",
        "        /* 工单 48 R3：↓ 单码点 range（glyph id 98） */",
        "        .range_start = 8595, .range_length = 1, .glyph_id_start = 98,",
        "        .unicode_list = NULL, .glyph_id_ofs_list = NULL, .list_length = 0,",
        "        .type = LV_FONT_FMT_TXT_CMAP_FORMAT0_TINY",
        "    },",
        "};",
        "",
        "/*--------------------",
        " *  ALL CUSTOM DATA",
        " *--------------------*/",
        "",
        "static const lv_font_fmt_txt_dsc_t font_dsc = {",
        "    .glyph_bitmap = glyph_bitmap,",
        "    .glyph_dsc = glyph_dsc,",
        "    .cmaps = cmaps,",
        "    .kern_dsc = NULL,",
        "    .kern_scale = 0,",
        "    .cmap_num = 4,",
        "    .bpp = 1,",
        "    .kern_classes = 0,",
        "    .bitmap_format = 0,",
        "};",
        "",
        "/*-----------------",
        " *  PUBLIC FONT",
        " *----------------*/",
        "",
        "const lv_font_t font_wc_uni16 = {",
        "    .get_glyph_dsc = lv_font_get_glyph_dsc_fmt_txt,",
        "    .get_glyph_bitmap = lv_font_get_bitmap_fmt_txt,",
        "    .line_height = %d," % LINE_HEIGHT,
        "    .base_line = %d," % BASE_LINE,
        "    .subpx = LV_FONT_SUBPX_NONE,",
        "    .underline_position = -1,",
        "    .underline_thickness = 1,",
        "    .dsc = &font_dsc,",
        "    .fallback = NULL,",
        "    .user_data = NULL,",
        "};",
        "",
        "#endif /*#if FONT_WC_UNI16*/",
        "",
    ]
    return "\n".join(lines), len(bitmap)


def write_gallery(path, glyphs, zoom=4):
    """全字符集画廊 PNG（白字黑底，与屏同极性）。"""
    per_row = 16
    cell_w, cell_h = BOX_W + 2, BOX_H + 2
    chars = [cp for cp in CODEPOINTS]
    rows_n = (len(chars) + per_row - 1) // per_row
    w = per_row * cell_w
    h = rows_n * cell_h
    sheet = [[0] * w for _ in range(h)]
    for i, cp in enumerate(chars):
        r, c = divmod(i, per_row)
        ox, oy = c * cell_w, r * cell_h
        raw = glyphs[cp]
        for y in range(BOX_H):
            byte = raw[y]
            for x in range(BOX_W):
                if byte & (0x80 >> x):
                    sheet[oy + y][ox + x] = 1
    rawpng = bytearray()
    for y in range(h):
        line = bytearray()
        for x in range(w):
            line.extend(bytes([255 if sheet[y][x] else 0]) * zoom)
        for _ in range(zoom):
            rawpng.append(0)
            rawpng.extend(line)

    def chunk(tag, payload):
        c = tag + payload
        return struct.pack(">I", len(payload)) + c + \
            struct.pack(">I", zlib.crc32(c) & 0xFFFFFFFF)

    png = b"\x89PNG\r\n\x1a\n"
    png += chunk(b"IHDR", struct.pack(">IIBBBBB", w * zoom, h * zoom, 8, 0, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(bytes(rawpng), 9))
    png += chunk(b"IEND", b"")
    with open(path, "wb") as f:
        f.write(png)
    return path


def main():
    ap = argparse.ArgumentParser(description="Unifont 子集 → LVGL 字体")
    ap.add_argument("--gallery", default=None, help="字符集画廊 PNG 路径")
    ap.add_argument("--quiet", action="store_true")
    args = ap.parse_args()

    glyphs = load_hex(HEX)
    glyphs.update(EXTRA_GLYPHS)  # 工单 48 R2：↑/↓ 自绘增补（上游 subset 无此码点）
    missing = [cp for cp in CODEPOINTS if cp not in glyphs]
    if missing:
        raise SystemExit("subset.hex 缺码点: %r" % missing)
    src, nbytes = build(glyphs)
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    with open(OUT, "w", encoding="utf-8", newline="\n") as f:
        f.write(src)
    if not args.quiet:
        print("written %s（%d 字形，bitmap %d B）"
              % (os.path.normpath(OUT), len(CODEPOINTS), nbytes))
    if args.gallery:
        write_gallery(args.gallery, glyphs)
        if not args.quiet:
            print("gallery written %s" % args.gallery)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
