#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""QR 正确性离线验证（工单 31 建立；工单 60 版本无关化）：LVGL 渲染像素 vs python-qrcode 基准矩阵。

不依赖真人扫码即证明 webcfg 页二维码矩阵正确、静区达标、可被解码器识别：

  1. 矩阵比对——对同一 URL 用 python-qrcode（独立事实来源）生成基准模块矩阵，
     编码参数复刻 LVGL lv_qrcode 实际行为（版本按 ECC M 最小适配 + boostEcl
     同版本提升 + 单 byte 段，对齐 qrcodegen_encodeBinary），与模拟器渲染快照
     （test_sim_render.cc §12 写出的 rlcd_sim_webcfg_snapshot.png，1-bit 阈值
     管线后的帧缓冲）中 QR 区域逐模块比对（每模块 module_px 见下，采样并要求
     胞内 uniform）。
  2. 静区断言——QR 模块区四周白底 ≥4 模块（ISO/IEC 18004 quiet zone）；
     工单 60 起静区 = 白底环 PADDING + 画布内居中余量（lv_qrcode 的
     scale = 画布/模块数 整数除法的剩余），两段都必须是亮色。
     这是 P1 走查前旧几何（9px 环 / 6px 模块 = 1.5 模块）的缺陷点。
  3. 解码断言——OpenCV QRCodeDetector 对白底框区域直接解码，还原字符串必须
     与 QR 内容完全一致（端到端"可扫"的离线等价证明；真机手机实扫留人工尾项）。
  4. 形态断言（工单 60）——模块像素 ≥4（反射屏可扫性下限，设计线）、版本在
     包络内（token URL ≤42B → v≤3）。真机每次 Start 的会话 token 随机 → QR
     字节不可复现，故"每次不同"这一维度由**形态**守门（宿主断言
     WebConfigModel::QrGeometryFor 覆盖整条长度包络，本脚本核渲染实况）。

工单 60 变更（QR 内容自裸 URL 变为带会话 token 的扫码串）：
  · 版本不再硬编码 v2——由 QR 内容长度推导（v2/25 模块/5px → v3/29 模块/4px），
    几何常量（BOX/QR/PADDING）仍镜像 webcfg_page.cc，改布局须同步；
  · QR 内容不再靠"脚本默认 URL 与测试注入 URL 恰好一致"——优先读测试写出的
    sidecar `rlcd_sim_webcfg_url.txt`（与快照同目录），彻底消除口径漂移；
    显式 --url 仍可覆盖（人工复验/回归旧基线用）。

几何常量镜像 webcfg_page.cc（kQrBoxX/kQrBoxY/kQrBoxSize/kQrSize）。

用法：
  python verify_qr.py [--png <快照路径>] [--url <QR 内容>]
  默认 png = %TEMP%\\rlcd_sim_webcfg_snapshot.png（run_sim_tests.ps1 阶段 2 产出）
       url = 同目录 rlcd_sim_webcfg_url.txt（测试写出的 QR 实际内容），
             缺失时回退 http://10.0.0.23/?t=0a1b2c3d4e5f（mock 确定性扫码串）
依赖：pip install qrcode numpy opencv-python-headless
"""
import argparse
import os
import sys

import cv2
import numpy as np
import qrcode
from qrcode.constants import (ERROR_CORRECT_H, ERROR_CORRECT_M,
                              ERROR_CORRECT_Q)

# ---- 几何契约（镜像 webcfg_page.cc；QR 内容取自测试写出的 sidecar，见 resolve_url）----
BOX_X, BOX_Y = 16, 52          # kQrBoxX / kQrBoxY（白底静区框左上角）
BOX_SIZE = 165                 # kQrBoxSize（白底框边长 px）
QR_SIZE = 125                  # kQrSize（lv_qrcode 画布边长 px）
PADDING = (BOX_SIZE - QR_SIZE) // 2   # 白底静区环宽 px（= 20）
CANVAS_X, CANVAS_Y = BOX_X + PADDING, BOX_Y + PADDING   # QR 画布左上角（36, 72）

# 工单 60 形态下限：模块像素 ≥4（v3/29 模块 → 125//29 = 4）；低于此值反射屏
# 可扫性余量变薄，说明 QR 内容长度跑出设计包络（token 加长/IP 形态变化）。
MIN_MODULE_PX = 4
MIN_QUIET_MODULES = 4          # ISO/IEC 18004
MAX_VERSION = 3                # 扫码串 ≤42B（ECC M）→ v3；超出即 URL 设计跑偏

# ECC 基准复刻 LVGL lv_qrcode 的编码参数：
#   qr_version = qrcodegen_getMinFitVersion(Ecc_MEDIUM, len)   → 按 M 选最小版本
#   qrcodegen_encodeBinary(..., Ecc_MEDIUM, v, v, Mask_AUTO, boostEcl=true)
#   boostEcl=true：版本不变前提下 ECC 尽量提升（H→Q→M 依次尝试）。
# byte 模式容量表（ISO 18004，v1-v6 覆盖本设备 URL 包络；超出则脚本报错提醒扩表）
BYTE_CAP = {
    1: {"M": 14, "Q": 11, "H": 7},
    2: {"M": 26, "Q": 20, "H": 14},
    3: {"M": 42, "Q": 32, "H": 24},
    4: {"M": 62, "Q": 46, "H": 34},
    5: {"M": 84, "Q": 60, "H": 44},
    6: {"M": 106, "Q": 74, "H": 58},
}
# 镜像 WebConfigModel::QrGeometryFor（宿主断言同源；两处判据必须一致）
DEFAULT_FALLBACK_URL = "http://10.0.0.23/?t=0a1b2c3d4e5f"

failures = []


def check(name, ok, detail=""):
    print(f"  [{'PASS' if ok else 'FAIL'}] {name}" + (f" —— {detail}" if detail and not ok else ""))
    if not ok:
        failures.append(name)


def load_gray(path):
    # np.fromfile + imdecode：绕开 cv2.imread 的 Windows 非 ASCII 路径问题
    data = np.fromfile(path, dtype=np.uint8)
    img = cv2.imdecode(data, cv2.IMREAD_GRAYSCALE)
    if img is None:
        print(f"无法读取 PNG：{path}")
        sys.exit(2)
    return img


def resolve_url(explicit, png_path):
    """QR 内容：显式 --url > 快照同目录 sidecar（测试写出的实际内容）> 默认回退。"""
    if explicit:
        return explicit, "--url 显式指定"
    sidecar = os.path.join(os.path.dirname(os.path.abspath(png_path)),
                           "rlcd_sim_webcfg_url.txt")
    if os.path.exists(sidecar):
        with open(sidecar, "r", encoding="utf-8") as fh:
            url = fh.read().strip()
        if url:
            return url, f"sidecar {os.path.basename(sidecar)}"
    return DEFAULT_FALLBACK_URL, "内置回退（sidecar 缺失）"


def lvgl_encoding(url):
    """复刻 lv_qrcode_update 编码参数 → (version, ecc 字母)。"""
    n = len(url.encode("utf-8"))
    version = next((v for v in sorted(BYTE_CAP) if BYTE_CAP[v]["M"] >= n), None)
    if version is None:
        raise ValueError(f"QR 内容 {n}B 超出容量表 v{max(BYTE_CAP)}，请扩充 BYTE_CAP")
    for ecc in ("H", "Q", "M"):  # boostEcl：同版本下从高到低取第一个装得下的
        if BYTE_CAP[version][ecc] >= n:
            return version, ecc
    raise AssertionError("unreachable")


def geometry(version):
    """镜像 lv_qrcode 的 scale/margin 整数运算 → (grid, module_px, margin_px, quiet_modules)。"""
    grid = version * 4 + 17
    module_px = QR_SIZE // grid                 # 整数除法：模块恒整数像素
    margin_px = (QR_SIZE - module_px * grid) // 2   # 余量居中（画布内亮色 → 计入静区）
    quiet_modules = (PADDING + margin_px) // module_px if module_px else 0
    return grid, module_px, margin_px, quiet_modules


ECC_CONST = {"M": ERROR_CORRECT_M, "Q": ERROR_CORRECT_Q, "H": ERROR_CORRECT_H}


def reference_matrix(url, ecc_letter, mask=None):
    """python-qrcode 基准：指定 ECC、单段 byte 模式（optimize=0，对齐 encodeBinary）、border=0。"""
    qr = qrcode.QRCode(error_correction=ECC_CONST[ecc_letter], box_size=1,
                       border=0, mask_pattern=mask)
    qr.add_data(url, optimize=0)
    qr.make(fit=True)
    return qr.version, np.array(qr.modules, dtype=bool)


def extract_modules(img, grid, module_px, origin_x, origin_y):
    """从帧缓冲 QR 模块区提取 grid×grid 矩阵；校验每模块胞内 uniform（无抗锯齿/错位）。"""
    if img.shape[0] < origin_y + module_px * grid or img.shape[1] < origin_x + module_px * grid:
        raise ValueError(f"快照尺寸 {img.shape} 容不下 QR 模块区")
    mat = np.zeros((grid, grid), dtype=bool)
    for r in range(grid):
        for c in range(grid):
            y0, x0 = origin_y + r * module_px, origin_x + c * module_px
            cell = img[y0:y0 + module_px, x0:x0 + module_px]
            uniq = np.unique(cell)
            if uniq.size != 1:
                raise ValueError(f"模块 ({r},{c}) 胞内像素不 uniform：{uniq}（几何错位或抗锯齿污染）")
            mat[r, c] = (uniq[0] < 128)  # 0=黑=dark
    return mat


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--png", default=os.path.join(
        os.environ.get("TEMP", os.environ.get("TMP", ".")),
        "rlcd_sim_webcfg_snapshot.png"))
    ap.add_argument("--url", default="")
    args = ap.parse_args()

    url, url_src = resolve_url(args.url, args.png)
    print(f"QR 离线验证（工单 31 / 工单 60 版本无关化）：{args.png}")
    print(f"QR 内容（{url_src}）：{url}  [{len(url.encode('utf-8'))}B]")

    img = load_gray(args.png)
    check("快照为 400×300 帧缓冲", img.shape == (300, 400), f"实际 {img.shape}")
    if img.shape != (300, 400):
        print("尺寸不符，终止")
        return 1
    check("帧缓冲只含 0/255 两值（1-bit 阈值管线）",
          set(np.unique(img).tolist()) <= {0, 255})

    # ---- 1. 编码参数与几何形态（工单 60：token 使 URL 变长 → v3/4px）----
    ver_expected, ecc = lvgl_encoding(url)
    grid, module_px, margin_px, quiet_modules = geometry(ver_expected)
    print(f"几何：v{ver_expected}/ECC {ecc} → {grid}×{grid} 模块 × {module_px}px"
          f"（画布余量 {margin_px}px）；静区 = 环 {PADDING}px + 余量 {margin_px}px"
          f" = {quiet_modules} 模块")
    check(f"版本在设计包络内（≤ v{MAX_VERSION}）", ver_expected <= MAX_VERSION,
          f"v{ver_expected}（QR 内容过长 → 模块变小，反射屏可扫性下降）")
    check(f"模块像素 ≥ {MIN_MODULE_PX}px（形态下限）", module_px >= MIN_MODULE_PX,
          f"实际 {module_px}px（v{ver_expected}/{grid} 模块）")
    check(f"静区 ≥ {MIN_QUIET_MODULES} 模块（ISO 18004）",
          quiet_modules >= MIN_QUIET_MODULES,
          f"{quiet_modules} 模块（环 {PADDING}px + 画布余量 {margin_px}px）/ {module_px}px")

    # ---- 2. 静区像素断言（先于矩阵：几何错位的根因区分）----
    mod_x, mod_y = CANVAS_X + margin_px, CANVAS_Y + margin_px   # 模块区左上角
    box = img[BOX_Y:BOX_Y + BOX_SIZE, BOX_X:BOX_X + BOX_SIZE]
    mask = np.ones(box.shape, dtype=bool)
    mask[(mod_y - BOX_Y):(mod_y - BOX_Y) + module_px * grid,
         (mod_x - BOX_X):(mod_x - BOX_X) + module_px * grid] = False
    ring_nonwhite = int((box[mask] != 255).sum())
    check("静区（白底环 + 画布余量）像素全白", ring_nonwhite == 0,
          f"{ring_nonwhite} 个非白像素")

    # ---- 3. 模块 uniform + 矩阵比对 ----
    try:
        rendered = extract_modules(img, grid, module_px, mod_x, mod_y)
    except ValueError as e:
        check("QR 区域模块提取", False, str(e))
        rendered = None
    if rendered is not None:
        check(f"QR 模块提取（{grid}×{grid}，胞内 uniform）", True)
        ver, ref_auto = reference_matrix(url, ecc)
        check(f"基准编码参数 = LVGL boostEcl 复刻（v{ver_expected}/ECC {ecc}）",
              ver == ver_expected, f"python-qrcode 选了 v{ver}")
        if np.array_equal(rendered, ref_auto):
            check("逐模块比对 = python-qrcode 基准（auto mask）", True)
        else:
            # 掩码选择实现差异兜底：8 个掩码中必须恰有一个与渲染完全一致
            hits = [m for m in range(8)
                    if np.array_equal(rendered, reference_matrix(url, ecc, mask=m)[1])]
            check("逐模块比对 = python-qrcode 基准（8 掩码枚举）", len(hits) == 1,
                  f"auto 掩码不匹配且枚举命中 {hits}（0=矩阵错，>1=不可能）")
            if len(hits) == 1:
                print(f"    注：Nayuki 与 python-qrcode 的 auto 掩码选择不同（渲染用 mask {hits[0]}），矩阵本身正确")

        # ---- 4. 解码断言（端到端可扫的离线等价）----
        crop = img[BOX_Y:BOX_Y + BOX_SIZE, BOX_X:BOX_X + BOX_SIZE]
        big = cv2.resize(crop, None, fx=4, fy=4, interpolation=cv2.INTER_NEAREST)
        text, _, _ = cv2.QRCodeDetector().detectAndDecode(big)
        check("OpenCV QRCodeDetector 解码还原 QR 内容", text == url,
              f"解出 \"{text}\"，期望 \"{url}\"")
        # 工单 60：扫码串必须带会话 token（否则手机打开的页面对 /api/* 全 403）
        check("QR 内容携带会话 token（?t=<12 hex>）",
              "?t=" in url and len(url.split("?t=")[-1]) == 12,
              f"内容 {url}")

    print()
    if failures:
        print(f"QR 离线验证失败 {len(failures)} 项：{failures}")
        return 1
    print("QR 离线验证全部通过：形态包络 + 静区达标 + 矩阵与独立基准一致 + 解码还原内容")
    return 0


if __name__ == "__main__":
    sys.exit(main())
