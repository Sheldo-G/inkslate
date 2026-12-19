#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""图片浏览模拟器 fixture 生成器（工单 17）。

产出（全部入库，重跑可复现——固定随机种子与 PIL 量化表）：
  main/boards/waveshare-s3-rlcd-4.2/sim/fixtures/*.jpg   # 人检/走查用源 JPEG
  main/boards/waveshare-s3-rlcd-4.2/sim/core/pic_fixtures.h/.cc  # 编译期 C 数组（WASM 无文件系统，Mock 数据源）

5 个 fixture（工单 17 验收：照片类/线稿类/极小图 + 大图 + 损坏文件）：
  photo.jpg  640×480  照片类：平滑渐变+正弦调制+轻噪声+柔和光斑 → 中间调占比高，
                      PicClassify 判 kPhoto（自动抖动 → Floyd-Steinberg）
  lines.jpg  480×360  线稿类：白底黑线几何图形/粗笔画 → 双峰直方图，
                      PicClassify 判 kGraphics（自动抖动 → Bayer 4×4）
  tiny.jpg   24×24    极小图：contain 不放大原尺寸居中 / cover 最近邻放大 ×16.7
  big.jpg    1600×1200 大图：设备端触发 PicPlanDecodeScale8 解码期降采样路径
                      （模拟器 TJpgDec 全尺寸解码，验证共享缩放管线的降采样质量）
  broken.jpg 512B     损坏文件：SOI 头 + 垃圾字节 → 两端解码器都必须优雅报错

用法：python scripts/generate_pic_fixtures.py            # 生成并写盘（入库产物）
      python scripts/generate_pic_fixtures.py --verify   # 只校验：临时目录重生成，
                                                         # 与入库文件逐字节比较（exit 0=一致）
依赖：Pillow（pip install pillow）
"""
import argparse
import os
import random
import shutil
import sys
import tempfile

from PIL import Image, ImageDraw

HERE = os.path.dirname(os.path.abspath(__file__))
BOARD = os.path.join(HERE, "..", "main", "boards", "waveshare-s3-rlcd-4.2")
FIXTURE_DIR = os.path.join(BOARD, "sim", "fixtures")
OUT_H = os.path.join(BOARD, "sim", "core", "pic_fixtures.h")
OUT_CC = os.path.join(BOARD, "sim", "core", "pic_fixtures.cc")


def make_photo(w=640, h=480):
    """照片类：连续调渐变 + 正弦调制 + 轻噪声 + 柔和光斑（中间调占比 ~60%）。"""
    rng = random.Random(17)  # 固定种子：重跑逐字节可复现
    img = Image.new("L", (w, h))
    px = img.load()
    for y in range(h):
        for x in range(w):
            # 双轴渐变（0..180）+ 低频正弦（±40）+ 噪声（±12）
            v = 20 + x * 160 // w + y * 60 // h
            v += int(28 * ((x * 7 // w + y * 5 // h) % 3) - 28)
            v += rng.randint(-12, 12)
            # 两个柔和径向光斑（模拟高光/暗角）
            for cx, cy, r, amp in ((w * 0.3, h * 0.35, w * 0.35, 60),
                                   (w * 0.75, h * 0.7, w * 0.3, -50)):
                d2 = (x - cx) ** 2 + (y - cy) ** 2
                if d2 < r * r:
                    v += int(amp * (1 - (d2 ** 0.5) / r))
            px[x, y] = max(0, min(255, v))
    return img.convert("RGB")


def make_lines(w=480, h=360):
    """线稿类：白底黑线（双峰分布，几乎零中间调）——边框/网格/对角线/粗笔画排。"""
    img = Image.new("RGB", (w, h), (255, 255, 255))
    d = ImageDraw.Draw(img)
    black = (0, 0, 0)
    d.rectangle([8, 8, w - 9, h - 9], outline=black, width=4)       # 外框
    for i in range(1, 6):                                            # 竖网格
        x = w * i // 6
        d.line([x, 30, x, h - 30], fill=black, width=2)
    for i in range(1, 4):                                            # 横网格
        y = h * i // 4
        d.line([30, y, w - 30, y], fill=black, width=2)
    d.line([30, 30, w - 30, h - 30], fill=black, width=6)            # 对角线
    d.ellipse([w // 2 - 70, h // 2 - 70, w // 2 + 70, h // 2 + 70], outline=black, width=5)
    for i in range(8):                                               # 底部粗笔画排（"文字"感）
        x0 = 40 + i * 52
        d.rectangle([x0, h - 60, x0 + 30, h - 34], fill=black)
    return img


def make_tiny(n=24):
    """极小图：3×3 大格棋盘（contain 原尺寸居中 / cover 最近邻放大验收载体）。"""
    img = Image.new("RGB", (n, n))
    px = img.load()
    cell = n // 3
    for y in range(n):
        for x in range(n):
            on = ((x // cell) + (y // cell)) % 2 == 0
            v = (255, 255, 255) if on else (0, 0, 0)
            px[x, y] = v
    return img


def make_big(w=1600, h=1200):
    """大图：平滑渐变 + 大光斑（纯低频内容，JPEG 压缩率高，控制 C 数组体积）。"""
    img = Image.new("L", (w, h))
    px = img.load()
    for y in range(h):
        for x in range(w):
            v = 30 + x * 180 // w + (h - y) * 45 // h
            for cx, cy, r, amp in ((w * 0.25, h * 0.3, w * 0.3, 70),
                                   (w * 0.7, h * 0.65, w * 0.35, -60),
                                   (w * 0.5, h * 0.15, w * 0.2, 40)):
                d2 = (x - cx) ** 2 + (y - cy) ** 2
                if d2 < r * r:
                    v += int(amp * (1 - (d2 ** 0.5) / r))
            px[x, y] = max(0, min(255, v))
    return img.convert("RGB")


def make_broken(n=512):
    """损坏文件：JPEG SOI/APP0 头 + 伪随机垃圾（解码器必须报格式错误而非崩溃）。"""
    rng = random.Random(1717)
    data = bytearray(b"\xff\xd8\xff\xe0\x00\x10JFIF\x00")
    data += bytes(rng.randrange(256) for _ in range(n - len(data)))
    return bytes(data)


def save_jpeg(img, fixtures_dir, name, quality):
    path = os.path.join(fixtures_dir, name)
    img.save(path, "JPEG", quality=quality, optimize=False, subsampling=0)
    with open(path, "rb") as f:
        return f.read()


def emit_array(out, symbol, data):
    out.append(f"const uint8_t {symbol}[] = {{")
    for i in range(0, len(data), 16):
        chunk = ", ".join(f"0x{b:02x}" for b in data[i:i + 16])
        out.append(f"    {chunk},")
    out.append("};")
    out.append(f"const size_t {symbol}_size = {len(data)};")
    out.append("")


def generate_all(fixtures_dir, out_h, out_cc):
    """生成全部产物（JPEG fixture + pic_fixtures.h/.cc）到指定目录。"""
    # 全局固定种子（防御性）：photo/broken 已各自持局部 Random(17)/Random(1717)，
    # 此处再压一次全局 seed，保证未来任何未显式播种的 random 调用也可复现。
    random.seed(20261217)
    os.makedirs(fixtures_dir, exist_ok=True)
    files = []  # (展示名, 符号名, bytes)
    files.append(("photo.jpg", "kPicFxPhoto", save_jpeg(make_photo(), fixtures_dir, "photo.jpg", 72)))
    files.append(("lines.jpg", "kPicFxLines", save_jpeg(make_lines(), fixtures_dir, "lines.jpg", 90)))
    files.append(("tiny.jpg", "kPicFxTiny", save_jpeg(make_tiny(), fixtures_dir, "tiny.jpg", 90)))
    files.append(("big.jpg", "kPicFxBig", save_jpeg(make_big(), fixtures_dir, "big.jpg", 80)))
    broken = make_broken()
    with open(os.path.join(fixtures_dir, "broken.jpg"), "wb") as f:
        f.write(broken)
    files.append(("broken.jpg", "kPicFxBroken", broken))

    for name, _, data in files:
        print(f"  {name}: {len(data)} bytes")

    # ---- pic_fixtures.h ----
    header = [
        "#ifndef RLCD_SIM_CORE_PIC_FIXTURES_H",
        "#define RLCD_SIM_CORE_PIC_FIXTURES_H",
        "",
        "// 图片浏览模拟器内置 JPEG fixture（工单 17，scripts/generate_pic_fixtures.py",
        "// 生成，勿手改；重跑可复现）。WASM 无文件系统 → 编译期 C 数组即",
        "// MockPics 的\u201cSD 卡\u201d内容源。清单：",
        "//   photo.jpg  照片类（渐变+噪声）→ 分类 kPhoto → 自动 Floyd",
        "//   lines.jpg  线稿类（白底黑线）→ 分类 kGraphics → 自动 Bayer",
        "//   tiny.jpg   极小图 24×24（contain 不放大 / cover 最近邻放大）",
        "//   big.jpg    大图 1600×1200（解码降采样/共享缩放管线验收）",
        "//   broken.jpg 损坏文件（解码优雅报错验收）",
        "#include <cstddef>",
        "#include <cstdint>",
        "",
        "namespace rlcd_sim {",
        "",
        "struct PicFixture {",
        "    const char* name;",
        "    const uint8_t* data;",
        "    size_t size;",
        "};",
        "",
        "extern const PicFixture kPicFixtures[];",
        "extern const size_t kPicFixtureCount;",
        "",
        "}  // namespace rlcd_sim",
        "",
        "#endif  // RLCD_SIM_CORE_PIC_FIXTURES_H",
        "",
    ]
    with open(out_h, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(header))

    # ---- pic_fixtures.cc ----
    cc = [
        "// 生成文件（scripts/generate_pic_fixtures.py），勿手改。",
        '#include "sim/core/pic_fixtures.h"',
        "",
        "namespace rlcd_sim {",
        "",
    ]
    for _, symbol, data in files:
        emit_array(cc, symbol, data)
    cc.append("const PicFixture kPicFixtures[] = {")
    for name, symbol, _ in files:
        cc.append(f'    {{"{name}", {symbol}, {symbol}_size}},')
    cc.append("};")
    cc.append(f"const size_t kPicFixtureCount = {len(files)};")
    cc.append("")
    cc.append("}  // namespace rlcd_sim")
    cc.append("")
    with open(out_cc, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(cc))

    total = sum(len(d) for _, _, d in files)
    print(f"OK: {len(files)} fixtures, {total} bytes total")
    print(f"  -> {out_h}")
    print(f"  -> {out_cc}")


def verify():
    """临时目录重生成 → 与入库文件逐字节比较。全部一致 exit 0，否则 exit 1。"""
    tmp = tempfile.mkdtemp(prefix="picfx_verify_")
    try:
        tmp_fixtures = os.path.join(tmp, "fixtures")
        tmp_h = os.path.join(tmp, "pic_fixtures.h")
        tmp_cc = os.path.join(tmp, "pic_fixtures.cc")
        generate_all(tmp_fixtures, tmp_h, tmp_cc)
        pairs = [
            (os.path.join(tmp_fixtures, n), p)
            for n, p in (
                ("photo.jpg", os.path.join(FIXTURE_DIR, "photo.jpg")),
                ("lines.jpg", os.path.join(FIXTURE_DIR, "lines.jpg")),
                ("tiny.jpg", os.path.join(FIXTURE_DIR, "tiny.jpg")),
                ("big.jpg", os.path.join(FIXTURE_DIR, "big.jpg")),
                ("broken.jpg", os.path.join(FIXTURE_DIR, "broken.jpg")),
            )
        ] + [(tmp_h, OUT_H), (tmp_cc, OUT_CC)]
        ok = True
        for gen, checked_in in pairs:
            name = os.path.basename(checked_in)
            if not os.path.exists(checked_in):
                print(f"  MISS {name}: 入库文件不存在")
                ok = False
                continue
            with open(gen, "rb") as f1, open(checked_in, "rb") as f2:
                gen_bytes, ci_bytes = f1.read(), f2.read()
            same = gen_bytes == ci_bytes
            note = ""
            if not same and name.endswith((".h", ".cc")):
                # 文本产物：工作区检出可能带 CRLF（core.autocrlf=true），而脚本
                # 写 LF（= git blob 内容）。按行尾归一化再比，对齐"入库文件"语义。
                same = gen_bytes.replace(b"\r\n", b"\n") == ci_bytes.replace(b"\r\n", b"\n")
                if same:
                    note = "（行尾归一化后一致：工作区 CRLF vs 生成 LF，git blob 相同）"
            print(f"  {'SAME' if same else 'DIFF'} {name}{note}")
            ok = ok and same
        if ok:
            print("VERIFY OK: 重生成产物与入库文件逐字节一致")
            return 0
        print("VERIFY FAIL: 产物不一致（Pillow 版本差异？确认后重新生成并更新入库文件与快照基线）")
        return 1
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def main():
    parser = argparse.ArgumentParser(description="图片浏览模拟器 fixture 生成器（工单 17）")
    parser.add_argument("--verify", action="store_true",
                        help="只校验：临时目录重生成并与入库文件逐字节比较，不写盘")
    args = parser.parse_args()
    if args.verify:
        sys.exit(verify())
    generate_all(FIXTURE_DIR, OUT_H, OUT_CC)


if __name__ == "__main__":
    main()
