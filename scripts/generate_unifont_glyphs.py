#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""GNU Unifont 16.0.04 → LVGL 1bpp 点阵字体通用生成器（工单 45 R3 建，47 R0 通用化）。

背景（45 R3 根因）：font_puhui_16_4 等 4bpp 抗锯齿轮廓字体经本机 1-bit 阈值管线
（RGB565 <0x7FFF→黑）灰阶笔画被侵蚀；Unifont 16 原生 1bpp 逐像素精确
（半角 8×16 / 全角 16×16）。

能力（47 R0 通用化）：
- 任意码点集 → lv_font_fmt_txt C 数组：半角（<0x100，连续段 FORMAT0_TINY cmap）
  + 全角 CJK（16×16，SPARSE_TINY cmap 二分查表；工单 48 R3 教训：不连续码点
  严禁写连续 range——半角增补码点自动按极大连续段拆 range）；
- --fallback <symbol>：缺字回退链（lv_font_t.fallback，lv_font.c 逐层回退已源码核实）；
- --scale K：整数倍最近邻放大变体（大字号场景，1-bit 锐利无灰边；LVGL 运行时
  transform scale 走 ARGB 层插值放大=灰边侵蚀，源码核实弃用，见票 47 Comments）；
- --scale-sheet PNG：多倍放大样张（决策佐证）；--gallery PNG：字符集画廊；
- 确定性可复现；来源/许可/校验和入库纪律沿 45（assets/unifont/README.md）。

默认调用（无参数）= 工单 47 R1 起的全局资产 font_uni16_global.c（ASCII+增补+
GB2312 一级∪UI 补字 3763 全角，fallback=font_puhui_16_4）。历史：45 的
font_wc_uni16（ASCII 闭集）与 47R0 的 font_uni16_set（设置页闭集）已退役合并，
旧默认调用的字节级复现见 git 历史。

用法：
  python scripts/generate_unifont_glyphs.py                     # font_uni16_global.c
  python scripts/generate_unifont_glyphs.py --cjk-chars "设置" \
         --name font_uni16_x --guard FONT_UNI16_X --out <path.c>  # 小闭集
  python scripts/generate_unifont_glyphs.py --scale 4 --scale-chars 0123456789: \
         --name font_uni_d64 --guard FONT_UNI_D64 --out <path.c> # 4× 大字号变体
  python scripts/generate_unifont_glyphs.py --scale-sheet out.png
纯标准库。
"""
import argparse
import os
import struct
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
BOARD = os.path.join(HERE, "..", "main", "boards", "waveshare-s3-rlcd-4.2")
HEX = os.path.join(BOARD, "assets", "unifont", "unifont-16.0.04-subset.hex")
# 工单 47 R1 起默认产出 = 全局资产 font_uni16_global（ASCII+增补+GB2312 一级∪UI
# 补字全角 3763）；45 的 font_wc_uni16 与 47R0 的 font_uni16_set 闭集资产已退役
# 合并入本资产（默认调用不再复现 wc_uni16，历史版本见 git）。
OUT = os.path.join(BOARD, "assets", "fonts", "font_uni16_global.c")

# 默认码点：ASCII 可打印 95（45 R3）+ 48/52 增补（°/↑/↓，自绘，见 EXTRA_GLYPHS）。
CODEPOINTS = list(range(0x20, 0x7F))

# 自绘增补（上游 subset 无这些码点；按 Unifont 视觉语言项目自绘，不混入上游署名）。
EXTRA_GLYPHS = {
    0x00B0: bytes([0x00, 0x00, 0x3C, 0x66, 0x66, 0x3C, 0x00, 0x00,
                   0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00]),  # °
    0x2191: bytes([0x18, 0x3C, 0x7E, 0x5A, 0x18, 0x18, 0x18, 0x18,
                   0x18, 0x18, 0x18, 0x18, 0x18, 0x18, 0x18, 0x00]),  # ↑
    0x2193: bytes([0x18, 0x18, 0x18, 0x18, 0x18, 0x18, 0x18, 0x18,
                   0x18, 0x18, 0x18, 0x5A, 0x7E, 0x3C, 0x18, 0x00]),  # ↓
}
CODEPOINTS += [0x00B0, 0x2191, 0x2193, 0x2026, 0x00B7]  # 47 R2: + …（chat 状态省略号，上游字形）
# 47 R3 B6：fallback=NULL 后补半角存储符号（弯引号/千分比/ Prime/参照符/竖线破折）
CODEPOINTS += [0x2015, 0x2016, 0x2018, 0x2019, 0x201C, 0x201D, 0x2030, 0x2032, 0x2033, 0x203B]

CJK_RANGE_START = 0x4E00
CJK_RANGE_END = 0x9FFF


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


def scale_bytes(raw, w, h, k):
    """最近邻整数倍放大（MSB 在前位流）：每比特→k 比特宽、每行→k 行。"""
    out = bytearray()
    for y in range(h):
        row_bits = []
        for x in range(w):
            bit = (raw[y * ((w + 7) // 8) + x // 8] >> (7 - x % 8)) & 1
            row_bits += [bit] * k
        row_bytes = bytearray()
        for i in range(0, len(row_bits), 8):
            byte = 0
            for b in row_bits[i:i + 8]:
                byte = (byte << 1) | b
            row_bytes.append(byte)
        for _ in range(k):
            out += row_bytes
    return bytes(out)


def runs_of(cps):
    """码点序列按值连续拆极大段（保持序列顺序）→ [(start, [cps...]), ...]。"""
    out = []
    for cp in cps:
        if out and cp == out[-1][0] + len(out[-1][1]):
            out[-1][1].append(cp)
        else:
            out.append((cp, [cp]))
    return out


def build_font(glyphs, cps_half, cps_full, name, guard, fallback, scale,
               note_lines):
    k = scale
    bw, bh = 8 * k, 16 * k
    adv = 8 * k
    adv_w = adv * 16
    line_height = 16 * k
    bitmap = bytearray()
    dsc = ["    {.bitmap_index = 0, .adv_w = 0, .box_w = 0, .box_h = 0, "
           ".ofs_x = 0, .ofs_y = 0} /* id = 0 reserved */,"]
    gid = 1
    cmap_entries = []
    for start, run in runs_of(cps_half):
        gid_start = gid
        for cp in run:
            if chr(cp) == ' ':
                dsc.append("    {.bitmap_index = 0, .adv_w = %d, .box_w = 0, "
                           ".box_h = 0, .ofs_x = 0, .ofs_y = 0}," % adv_w)
                gid += 1
                continue
            raw = glyphs[cp]
            if len(raw) != 16:
                raise ValueError("U+%04X 非半角 8x16" % cp)
            b = scale_bytes(raw, 8, 16, k) if k > 1 else raw
            dsc.append("    {.bitmap_index = %d, .adv_w = %d, .box_w = %d, "
                       ".box_h = %d, .ofs_x = 0, .ofs_y = 0},"
                       % (len(bitmap), adv_w, bw, bh))
            bitmap += b
            gid += 1
        cmap_entries.append(
            "    {\n"
            "        .range_start = %d, .range_length = %d, .glyph_id_start = %d,\n"
            "        .unicode_list = NULL, .glyph_id_ofs_list = NULL, .list_length = 0,\n"
            "        .type = LV_FONT_FMT_TXT_CMAP_FORMAT0_TINY\n"
            "    }," % (start, len(run), gid_start))
    # 47 R3 B6：全角集拆两路 cmap——<0x4E00 的标点/符号（GB2312 行1-5 全角段）
    # 走连续 FORMAT0_TINY（全角度量）；>=0x4E00 汉字走 SPARSE_TINY（rcp 基 0x4E00，
    # 负偏移会毁表——B6 首版教训）。
    cps_punct = [cp for cp in cps_full if cp < CJK_RANGE_START]
    cps_cjk = [cp for cp in cps_full if cp >= CJK_RANGE_START]
    fw = 16 * k
    for start, run in runs_of(cps_punct):
        gid_start = gid
        for cp in run:
            raw = glyphs[cp]
            if len(raw) != 32:
                raise ValueError("U+%04X 非全角 16x16" % cp)
            b = scale_bytes(raw, 16, 16, k) if k > 1 else raw
            dsc.append("    {.bitmap_index = %d, .adv_w = %d, .box_w = %d, "
                       ".box_h = %d, .ofs_x = 0, .ofs_y = 0},"
                       % (len(bitmap), fw * 16, fw, fw))
            bitmap += b
            gid += 1
        cmap_entries.append(
            "    {\n"
            "        .range_start = %d, .range_length = %d, .glyph_id_start = %d,\n"
            "        .unicode_list = NULL, .glyph_id_ofs_list = NULL, .list_length = 0,\n"
            "        .type = LV_FONT_FMT_TXT_CMAP_FORMAT0_TINY\n"
            "    }," % (start, len(run), gid_start))
    cjk_list = None
    if cps_cjk:
        # 47 R3 B6：sparse 范围上界取实际最大码点（全角标点 0xFF0C 等 > 0x9FFF，
        # 硬编码 0x9FFF 会把 FF00 段挡在 range 外变 tofu）
        cjk_end = max(cps_cjk)
        gid_start = gid
        rcp_list = []
        for cp in cps_cjk:
            raw = glyphs[cp]
            if len(raw) != 32:
                raise ValueError("U+%04X 非全角 16x16" % cp)
            b = scale_bytes(raw, 16, 16, k) if k > 1 else raw
            dsc.append("    {.bitmap_index = %d, .adv_w = %d, .box_w = %d, "
                       ".box_h = %d, .ofs_x = 0, .ofs_y = 0},"
                       % (len(bitmap), (16 * k) * 16, 16 * k, 16 * k))
            bitmap += b
            rcp_list.append(cp - CJK_RANGE_START)
            gid += 1
        cjk_list = rcp_list
        cmap_entries.append(
            "    {\n"
            "        /* CJK 子集：SPARSE_TINY（unicode_list = 相对 0x4E00 的升序\n"
            "         * rcp 表，lv_font_fmt_txt.c bsearch；不连续码点禁连续 range，\n"
            "         * 工单 48 R3 教训） */\n"
            "        .range_start = %d, .range_length = %d, .glyph_id_start = %d,\n"
            "        .unicode_list = cjk_unicode_list,\n"
            "        .glyph_id_ofs_list = NULL, .list_length = %d,\n"
            "        .type = LV_FONT_FMT_TXT_CMAP_SPARSE_TINY\n"
            "    }," % (CJK_RANGE_START, cjk_end - CJK_RANGE_START + 1,
                        gid_start, len(rcp_list)))

    lines = ["/* GNU Unifont 16.0.04 子集 1bpp 点阵字体（自动生成，勿手改）。"]
    lines += [" * " + n for n in note_lines]
    lines += [
        " * 重新生成见 scripts/generate_unifont_glyphs.py（确定性可复现）。",
        " * 1bpp / 无压缩 / 无 kerning；位打包与 lv_font_conv 一致（行内 MSB 在前、",
        " * 字形间字节对齐）；line_height %d / base_line 0 → 字盒顶与 label y 对齐。 */"
        % line_height,
        '#include "lvgl.h"',
        "",
    ]
    if fallback:
        lines += ["LV_FONT_DECLARE(%s);  /* 缺字回退链（lv_font.c 逐层回退） */"
                  % fallback, ""]
    lines += [
        "#ifndef %s" % guard,
        "#define %s 1" % guard,
        "#endif",
        "",
        "#if %s" % guard,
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
    ]
    if cjk_list is not None:
        lines += ["static const uint16_t cjk_unicode_list[] = {"]
        for i in range(0, len(cjk_list), 12):
            lines.append("    " + ", ".join("%d" % v for v in cjk_list[i:i + 12]) + ",")
        lines += ["};", ""]
    lines += ["static const lv_font_fmt_txt_cmap_t cmaps[] =", "{"]
    lines += cmap_entries
    lines += [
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
        "    .cmap_num = %d," % len(cmap_entries),
        "    .bpp = 1,",
        "    .kern_classes = 0,",
        "    .bitmap_format = 0,",
        "};",
        "",
        "/*-----------------",
        " *  PUBLIC FONT",
        " *----------------*/",
        "",
        "const lv_font_t %s = {" % name,
        "    .get_glyph_dsc = lv_font_get_glyph_dsc_fmt_txt,",
        "    .get_glyph_bitmap = lv_font_get_bitmap_fmt_txt,",
        "    .line_height = %d," % line_height,
        "    .base_line = 0,",
        "    .subpx = LV_FONT_SUBPX_NONE,",
        "    .underline_position = -1,",
        "    .underline_thickness = 1,",
        "    .dsc = &font_dsc,",
        "    .fallback = %s," % ("&" + fallback if fallback else "NULL"),
        "    .user_data = NULL,",
        "};",
        "",
        "#endif /*#if %s*/" % guard,
        "",
    ]
    return "\n".join(lines), len(bitmap)


def write_png(path, sheet, zoom):
    h, w = len(sheet), len(sheet[0])
    raw = bytearray()
    for y in range(h):
        line = bytearray()
        for x in range(w):
            line.extend(bytes([255 if sheet[y][x] else 0]) * zoom)
        for _ in range(zoom):
            raw.append(0)
            raw.extend(line)

    def chunk(tag, payload):
        c = tag + payload
        return struct.pack(">I", len(payload)) + c + \
            struct.pack(">I", zlib.crc32(c) & 0xFFFFFFFF)

    png = b"\x89PNG\r\n\x1a\n"
    png += chunk(b"IHDR", struct.pack(">IIBBBBB", w * zoom, h * zoom, 8, 0, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(bytes(raw), 9))
    png += chunk(b"IEND", b"")
    with open(path, "wb") as f:
        f.write(png)
    return path


def write_gallery(path, glyphs, cps_half, cps_full, zoom=4, step=1):
    """字符集画廊（白字黑底同屏极性）：半角 8×16 与全角 16×16 混排网格；step>1 抽样。"""
    per_row = 16
    chars = (list(cps_half) + list(cps_full))[::step]
    cell_w, cell_h = 18, 18
    rows_n = (len(chars) + per_row - 1) // per_row
    sheet = [[0] * (per_row * cell_w) for _ in range(rows_n * cell_h)]
    for i, cp in enumerate(chars):
        r, c = divmod(i, per_row)
        ox, oy = c * cell_w, r * cell_h
        raw = glyphs[cp]
        w = 8 if len(raw) == 16 else 16
        for y in range(16):
            for x in range(w):
                if raw[y * (w // 8) + x // 8] & (0x80 >> (x % 8)):
                    sheet[oy + y][ox + x] = 1
    return write_png(path, sheet, zoom)


def write_scale_sheet(path, glyphs, chars, zoom=2):
    """大字号样张：1×/2×/3×/4× 最近邻放大对照（决策 a 佐证）。"""
    ks = (1, 2, 3, 4)
    band_h = 16 * max(ks) + 6
    sheet = [[0] * 400 for _ in range(band_h * len(ks))]
    for ki, k in enumerate(ks):
        y0 = ki * band_h + 2
        x = 4
        for ch in chars:
            raw = glyphs[ord(ch)]
            b = scale_bytes(raw, 8, 16, k)
            for yy in range(16 * k):
                for xx in range(8 * k):
                    if b[yy * k + xx // 8] & (0x80 >> (xx % 8)):
                        sheet[y0 + yy][x + xx] = 1
            x += 8 * k + 4
    return write_png(path, sheet, zoom)


def main():
    ap = argparse.ArgumentParser(description="Unifont 子集 → LVGL 字体（通用）")
    ap.add_argument("--hex", default=HEX, help="半角源 hex（默认入库 subset）")
    ap.add_argument("--cjk-hex", default=os.path.join(
        BOARD, "assets", "unifont", "unifont-16.0.04-subset-cjk3500.hex"),
        help="全角 CJK 源 hex（subset 抽取件；默认=全局 3763 字集）")
    ap.add_argument("--cjk-chars", default="", help="全角字符集（字符串；默认=cjk-hex 全集）")
    ap.add_argument("--name", default="font_uni16_global")
    ap.add_argument("--guard", default="FONT_UNI16_GLOBAL")
    ap.add_argument("--out", default=OUT)
    ap.add_argument("--fallback", default="none",
                    help="缺字回退字体符号（决策 c；47 R3 B6 起默认 none 链终）")
    ap.add_argument("--scale", type=int, default=1, help="整数倍放大变体（2/3/4）")
    ap.add_argument("--scale-chars", default=None,
                    help="放大变体字符集（默认数字/冒号/符号闭集）")
    ap.add_argument("--scale-sheet", default=None, help="输出 1-4× 放大样张 PNG")
    ap.add_argument("--gallery", default=None, help="字符集画廊 PNG")
    ap.add_argument("--gallery-step", type=int, default=1,
                    help="画廊抽样步长（大字符集用，如 16）")
    ap.add_argument("--quiet", action="store_true")
    args = ap.parse_args()

    glyphs = load_hex(args.hex)
    glyphs.update(EXTRA_GLYPHS)
    cps_half = [cp for cp in CODEPOINTS]
    cps_full = []
    if args.cjk_hex and args.cjk_hex.lower() not in ("none", ""):
        cjk_src = load_hex(args.cjk_hex)
        glyphs.update(cjk_src)
        chars = args.cjk_chars or "".join(chr(cp) for cp in sorted(cjk_src))
        cps_full = sorted({ord(c) for c in chars})
    missing = [cp for cp in cps_half + cps_full if cp not in glyphs]
    if missing:
        raise SystemExit("源 hex 缺码点: %r" % missing[:8])

    if args.scale_sheet:
        chars = args.scale_chars or "0123456789:"
        write_scale_sheet(args.scale_sheet, glyphs, chars)
        if not args.quiet:
            print("scale sheet written %s" % args.scale_sheet)
        return 0

    if args.scale_chars and not args.scale_sheet:
        cps_half = [ord(c) for c in args.scale_chars]
    note = ["来源：assets/unifont/（GNU Unifont 16.0.04, (c) Roman Czyborra et al.；",
            " * GPLv2+ 字体嵌入例外 / OFL-1.1 双许可；校验和见 assets/unifont/README.md）。",
            " * 码点集：半角 %d + 全角 %d；scale=%d×（最近邻）。"
            % (len(cps_half), len(cps_full), args.scale)]
    fb = None if args.fallback in ("none", "NULL", "") else args.fallback
    src, nbytes = build_font(glyphs, cps_half, cps_full, args.name, args.guard,
                             fb, args.scale, note)
    os.makedirs(os.path.dirname(args.out), exist_ok=True)
    with open(args.out, "w", encoding="utf-8", newline="\n") as f:
        f.write(src)
    if not args.quiet:
        print("written %s（半角 %d + 全角 %d 字形，bitmap %d B，scale %d×）"
              % (os.path.normpath(args.out), len(cps_half), len(cps_full),
                 nbytes, args.scale))
    if args.gallery:
        write_gallery(args.gallery, glyphs, cps_half, cps_full,
                      step=max(1, args.gallery_step))
        if not args.quiet:
            print("gallery written %s" % args.gallery)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
