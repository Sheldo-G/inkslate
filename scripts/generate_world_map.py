#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""世界时钟 App 点阵地图资产生成器（工单 11）。

从 Natural Earth 公有领域 shapefile（assets/mapdata/，来源与许可见其 README.md）
离线栅格化 1-bit 抖动世界地图，输出 LVGL 9 C 数组资产：

    main/boards/waveshare-s3-rlcd-4.2/assets/map/ui_img_world_map.c

投影：等距圆柱（equirectangular），与 ui/apps/worldclock_model.h 的
ProjectLatLon 完全同参——
    画布 400x160 px；经度 -180..180 → x 0..400；纬度 +85..-59 → y 0..160；
    均匀比例 10/9 px/度（真等距圆柱，无纬向拉伸）。
抖动：4x4 超采样覆盖率 + Bayer 4x4 有序抖动（海岸线呈点阵渐变，内陆实心）。
陆地下色：白（0xFFFF）；海洋：黑（0x0000）——真机 flush 阈值管线
（RGB565 < 0x7FFF → 黑）下即为 1-bit 白/黑。资产格式取 RGB565（与板级
icons/*.c 同款）：SW 渲染器原生支持、零解码 RAM（I1 索引格式在 RGB565
管线下会被 bin decoder 整幅转 ARGB8888，瞬时 ~256KB，故弃用）。

纯标准库（zipfile/struct/zlib），无需 pip 依赖；确定性输出，可复现。

用法：
    python scripts/generate_world_map.py [--preview out.png] [--quiet]
"""
import argparse
import os
import struct
import sys
import zipfile
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
BOARD = os.path.join(HERE, "..", "main", "boards", "waveshare-s3-rlcd-4.2")
LAND_ZIP = os.path.join(BOARD, "assets", "mapdata", "ne_110m_land.zip")
LAKES_ZIP = os.path.join(BOARD, "assets", "mapdata", "ne_110m_lakes.zip")
OUT_C = os.path.join(BOARD, "assets", "map", "ui_img_world_map.c")

# ---- 投影参数（与 worldclock_model.h 严格一致，改动须两侧同步） ----
W, H = 400, 160
LAT_TOP, LAT_BOTTOM = 85.0, -59.0
PX_PER_DEG = W / 360.0  # 10/9

SS = 4  # 超采样倍数（每目标像素 4x4 子采样）
SW, SH = W * SS, H * SS

BAYER4 = (
    (0, 8, 2, 10),
    (12, 4, 14, 6),
    (3, 11, 1, 9),
    (15, 7, 13, 5),
)


def project_x(lon):
    return (lon + 180.0) * PX_PER_DEG


def project_y(lat):
    return (LAT_TOP - lat) * PX_PER_DEG


# ==================== shapefile 解析（最小实现，多边形类 shape type 5/15/25） ====================

def read_polygons_from_zip(zip_path, member_suffix=".shp"):
    """返回 [poly]，poly = [ring]，ring = [(lon, lat), ...]（首尾同点）。"""
    with zipfile.ZipFile(zip_path) as zf:
        name = next(n for n in zf.namelist() if n.endswith(member_suffix))
        data = zf.read(name)
    if struct.unpack(">i", data[0:4])[0] != 9994:
        raise ValueError(f"{zip_path}: 不是 shapefile")
    polys = []
    off = 100
    n = len(data)
    while off + 8 <= n:
        _rec, content_words = struct.unpack(">ii", data[off:off + 8])
        off += 8
        content = data[off:off + content_words * 2]
        off += content_words * 2
        if len(content) < 44:
            continue
        st = struct.unpack("<i", content[0:4])[0]
        if st == 0:  # null shape
            continue
        if st not in (5, 15, 25):
            raise ValueError(f"shape type {st} 非多边形")
        num_parts, num_points = struct.unpack("<ii", content[36:44])
        parts = struct.unpack("<%di" % num_parts, content[44:44 + 4 * num_parts])
        p0 = 44 + 4 * num_parts
        pts = [struct.unpack("<dd", content[p0 + 16 * i:p0 + 16 * i + 16])
               for i in range(num_points)]
        for p in range(num_parts):
            s = parts[p]
            e = parts[p + 1] if p + 1 < num_parts else num_points
            polys.append([pts[s:e]])
    return polys


# ==================== 栅格化（扫描线 + 非零环绕填充，超采样覆盖率） ====================

def rasterize_coverage(polys):
    """返回 coverage[H*W]（float 0..1），超采样扫描线栅格化。"""
    # 投影到超采样像素坐标，同时记录每个多边形的 y 包围盒
    proj = []
    for rings in polys:
        prings = []
        ymin, ymax = 1e9, -1e9
        for ring in rings:
            pts = [(project_x(x) * SS, project_y(y) * SS) for x, y in ring]
            prings.append(pts)
            for _x, y in pts:
                ymin = min(ymin, y)
                ymax = max(ymax, y)
        proj.append((prings, ymin, ymax))

    sub = [0.0] * (SH * SW)
    for sy in range(SH):
        y = sy + 0.5
        # 收集本扫描线的边穿越（x, 方向）
        crossings = []
        for prings, ymin, ymax in proj:
            if y < ymin or y > ymax:
                continue
            for pts in prings:
                for i in range(len(pts) - 1):
                    x0, y0 = pts[i]
                    x1, y1 = pts[i + 1]
                    if (y0 <= y < y1) or (y1 <= y < y0):
                        t = (y - y0) / (y1 - y0)
                        crossings.append((x0 + t * (x1 - x0), 1 if y1 > y0 else -1))
        if not crossings:
            continue
        crossings.sort()
        # 差分数组 → 非零环绕填充
        diff = [0] * (SW + 1)
        for x, d in crossings:
            xi = int(x)
            if xi < 0:
                xi = 0
            elif xi > SW:
                xi = SW
            diff[xi] += d
        wind = 0
        row = sy * SW
        for sx in range(SW):
            wind += diff[sx]
            if wind != 0:
                sub[row + sx] = 1.0

    cov = [0.0] * (H * W)
    for py in range(H):
        for px in range(W):
            total = 0.0
            for dy in range(SS):
                base = (py * SS + dy) * SW + px * SS
                for dx in range(SS):
                    total += sub[base + dx]
            cov[py * W + px] = total / (SS * SS)
    return cov


def main():
    ap = argparse.ArgumentParser(description="生成世界时钟点阵地图资产")
    ap.add_argument("--preview", default=None, help="额外输出放大 2x 的 PNG 预览路径")
    ap.add_argument("--quiet", action="store_true")
    args = ap.parse_args()

    for p in (LAND_ZIP, LAKES_ZIP):
        if not os.path.exists(p):
            print(f"缺少源数据: {p}（来源与下载见 assets/mapdata/README.md）", file=sys.stderr)
            return 1

    if not args.quiet:
        print("读取 shapefile ...")
    land = read_polygons_from_zip(LAND_ZIP)
    lakes = read_polygons_from_zip(LAKES_ZIP)
    if not args.quiet:
        print(f"  陆地多边形 {len(land)} 个，湖泊多边形 {len(lakes)} 个")
        print("栅格化（4x4 超采样）...")

    cov_land = rasterize_coverage(land)
    cov_lakes = rasterize_coverage(lakes)
    cov = [max(0.0, min(1.0, a - b)) for a, b in zip(cov_land, cov_lakes)]

    # Bayer 4x4 有序抖动 → 1-bit（白=陆地）
    bits = [0] * (H * W)
    for py in range(H):
        for px in range(W):
            threshold = (BAYER4[py % 4][px % 4] + 0.5) / 16.0
            bits[py * W + px] = 1 if cov[py * W + px] > threshold else 0
    white = sum(bits)
    if not args.quiet:
        print(f"  白像素 {white}/{H*W} ({white*100.0/(H*W):.1f}%)")

    os.makedirs(os.path.dirname(OUT_C), exist_ok=True)
    write_c_array(bits)
    if not args.quiet:
        size = os.path.getsize(OUT_C)
        print(f"已写出 {os.path.normpath(OUT_C)}（{size/1024:.0f} KB 源码，"
              f"资产 {W*H*2} 字节 RGB565）")
    if args.preview:
        write_preview_png(args.preview, bits)
        print(f"预览已写出 {args.preview}")
    return 0


def write_c_array(bits):
    lines = []
    lines.append("/* 自动生成，请勿手改：点阵世界地图（世界时钟 App，工单 11）")
    lines.append(" * 源数据：Natural Earth 110m land 4.1.0 / lakes 5.0.0（公有领域，")
    lines.append(" * 见 assets/mapdata/README.md）。重新生成：")
    lines.append(" *   python scripts/generate_world_map.py")
    lines.append(" * 投影：等距圆柱 400x160，纬度 +85..-59，10/9 px/度；")
    lines.append(" * 抖动：4x4 超采样 + Bayer 4x4。白=陆地(0xFFFF) 黑=海洋(0x0000)。")
    lines.append(" */")
    lines.append('#include "lvgl.h"')
    lines.append("")
    lines.append("#ifndef LV_ATTRIBUTE_MEM_ALIGN")
    lines.append("#define LV_ATTRIBUTE_MEM_ALIGN")
    lines.append("#endif")
    lines.append("")
    lines.append("const LV_ATTRIBUTE_MEM_ALIGN uint8_t ui_img_world_map_map[] = {")
    row_bytes = []
    for py in range(H):
        row = []
        for px in range(W):
            v = 0xFF if bits[py * W + px] else 0x00
            row.append("0x%02x,0x%02x" % (v, v))  # RGB565 LE：纯黑/白，字节序无关
        row_bytes.append("  " + ",".join(row))
    lines.append(",\n".join(row_bytes))
    lines.append("};")
    lines.append("")
    lines.append("const lv_image_dsc_t ui_img_world_map = {")
    lines.append("  .header.magic = LV_IMAGE_HEADER_MAGIC,")
    lines.append("  .header.cf = LV_COLOR_FORMAT_RGB565,")
    lines.append("  .header.w = %d," % W)
    lines.append("  .header.h = %d," % H)
    lines.append("  .header.stride = %d," % (W * 2))
    lines.append("  .data_size = %d," % (W * H * 2))
    lines.append("  .data = ui_img_world_map_map,")
    lines.append("};")
    with open(OUT_C, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(lines) + "\n")


def write_preview_png(path, bits, zoom=2):
    """最小 PNG 写出（8-bit 灰度，2x 放大便于人工辨识度验收）。"""
    w, h = W * zoom, H * zoom
    raw = bytearray()
    for py in range(H):
        row = bytes(b for px in range(W) for _ in range(zoom)
                    for b in (255 if bits[py * W + px] else 0,))
        for _ in range(zoom):
            raw.append(0)  # filter: none
            raw.extend(row)

    def chunk(tag, data):
        c = tag + data
        return struct.pack(">I", len(data)) + c + struct.pack(">I", zlib.crc32(c))

    png = b"\x89PNG\r\n\x1a\n"
    png += chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 0, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(bytes(raw), 9))
    png += chunk(b"IEND", b"")
    with open(path, "wb") as f:
        f.write(png)


if __name__ == "__main__":
    sys.exit(main())
