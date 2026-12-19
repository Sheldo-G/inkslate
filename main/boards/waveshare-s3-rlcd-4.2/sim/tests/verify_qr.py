#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""QR 正确性离线验证（工单 31）：LVGL 渲染像素 vs python-qrcode 基准矩阵。

不依赖真人扫码即证明 webcfg 页二维码矩阵正确、静区达标、可被解码器识别：

  1. 矩阵比对——对同一 URL 用 python-qrcode（独立事实来源）生成基准模块矩阵，
     编码参数复刻 LVGL lv_qrcode 实际行为（版本按 ECC M 最小适配 + boostEcl
     同版本提升 + 单 byte 段，对齐 qrcodegen_encodeBinary），与模拟器渲染快照
     （test_sim_render.cc §12 写出的 rlcd_sim_webcfg_snapshot.png，1-bit 阈值
     管线后的帧缓冲）中 QR 区域逐模块比对（每模块 5×5 px，采样并要求胞内 uniform）。
  2. 静区断言——QR 画布四周白底静区环 ≥4 模块（ISO/IEC 18004 quiet zone），
     环内像素全白；这是 P1 走查前旧几何（9px 环 / 6px 模块 = 1.5 模块）的缺陷点。
  3. 解码断言——OpenCV QRCodeDetector 对白底框区域直接解码，还原字符串必须
     与 URL 完全一致（端到端"可扫"的离线等价证明；真机手机实扫留人工尾项）。

几何常量镜像 webcfg_page.cc（kQrBoxX/kQrBoxY/kQrBoxSize/kQrSize），改布局须同步。

用法：
  python verify_qr.py [--png <快照路径>] [--url <URL>]
  默认 png = %TEMP%\\rlcd_sim_webcfg_snapshot.png（run_sim_tests.ps1 阶段 2 产出）
       url = http://10.0.0.23/（test_sim_render.cc §12.1 注入的 Mock URL）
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

# ---- 几何契约（镜像 webcfg_page.cc；test_sim_render.cc §12.1 URL 与下方默认一致）----
BOX_X, BOX_Y = 16, 52          # kQrBoxX / kQrBoxY（白底静区框左上角）
BOX_SIZE = 165                 # kQrBoxSize（白底框边长 px）
QR_SIZE = 125                  # kQrSize（lv_qrcode 画布边长 px）
PADDING = (BOX_SIZE - QR_SIZE) // 2   # 静区环宽 px（= 20）
QR_X, QR_Y = BOX_X + PADDING, BOX_Y + PADDING  # QR 画布左上角（36, 72）

# ECC 基准复刻 LVGL lv_qrcode 的编码参数：
#   qr_version = qrcodegen_getMinFitVersion(Ecc_MEDIUM, len)   → 按 M 选最小版本
#   qrcodegen_encodeBinary(..., Ecc_MEDIUM, v, v, Mask_AUTO, boostEcl=true)
#   boostEcl=true：版本不变前提下 ECC 尽量提升（H→Q→M 依次尝试）。
# "http://<ipv4>/" ≤23B → 恒 v2；17B 时 v2-H(14B) 装不下 → 提升停在 Q(20B)。
# byte 模式容量表（ISO 18004，v1-v4 足够覆盖 URL；超出则脚本报错提醒扩表）
BYTE_CAP = {
    1: {"M": 14, "Q": 11, "H": 7},
    2: {"M": 26, "Q": 20, "H": 14},
    3: {"M": 42, "Q": 32, "H": 24},
    4: {"M": 62, "Q": 46, "H": 34},
}
EXPECTED_VERSION = 2
GRID = EXPECTED_VERSION * 4 + 17      # 25 模块
MODULE = QR_SIZE // GRID              # 5 px/模块（整除，无余量摊派）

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


def lvgl_encoding(url):
    """复刻 lv_qrcode_update 编码参数 → (version, ecc 字母)。"""
    n = len(url.encode("utf-8"))
    version = next((v for v in sorted(BYTE_CAP) if BYTE_CAP[v]["M"] >= n), None)
    if version is None:
        raise ValueError(f"URL {n}B 超出容量表 v{max(BYTE_CAP)}，请扩充 BYTE_CAP")
    for ecc in ("H", "Q", "M"):  # boostEcl：同版本下从高到低取第一个装得下的
        if BYTE_CAP[version][ecc] >= n:
            return version, ecc
    raise AssertionError("unreachable")


ECC_CONST = {"M": ERROR_CORRECT_M, "Q": ERROR_CORRECT_Q, "H": ERROR_CORRECT_H}


def reference_matrix(url, ecc_letter, mask=None):
    """python-qrcode 基准：指定 ECC、单段 byte 模式（optimize=0，对齐 encodeBinary）、border=0。"""
    qr = qrcode.QRCode(error_correction=ECC_CONST[ecc_letter], box_size=1,
                       border=0, mask_pattern=mask)
    qr.add_data(url, optimize=0)
    qr.make(fit=True)
    return qr.version, np.array(qr.modules, dtype=bool)


def extract_modules(img):
    """从帧缓冲 QR 区域提取 25×25 模块矩阵；同时校验每模块胞内 uniform（无抗锯齿/错位）。"""
    if img.shape[0] < QR_Y + QR_SIZE or img.shape[1] < QR_X + QR_SIZE:
        raise ValueError(f"快照尺寸 {img.shape} 容不下 QR 区域")
    mat = np.zeros((GRID, GRID), dtype=bool)
    for r in range(GRID):
        for c in range(GRID):
            y0, x0 = QR_Y + r * MODULE, QR_X + c * MODULE
            cell = img[y0:y0 + MODULE, x0:x0 + MODULE]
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
    ap.add_argument("--url", default="http://10.0.0.23/")
    args = ap.parse_args()

    print(f"QR 离线验证（工单 31）：{args.png}")
    img = load_gray(args.png)
    check("快照为 400×300 帧缓冲", img.shape == (300, 400), f"实际 {img.shape}")
    if img.shape != (300, 400):
        print("尺寸不符，终止")
        return 1
    check("帧缓冲只含 0/255 两值（1-bit 阈值管线）",
          set(np.unique(img).tolist()) <= {0, 255})

    # ---- 1. 静区断言（先于矩阵：几何错位的根因区分）----
    quiet_px = PADDING
    check(f"静区环宽 ≥4 模块（{quiet_px}px ≥ 4×{MODULE}px）", quiet_px >= 4 * MODULE,
          f"环宽 {quiet_px}px = {quiet_px / MODULE:.1f} 模块（ISO 18004 要求 4）")
    box = img[BOX_Y:BOX_Y + BOX_SIZE, BOX_X:BOX_X + BOX_SIZE]
    mask = np.ones(box.shape, dtype=bool)
    mask[PADDING:PADDING + QR_SIZE, PADDING:PADDING + QR_SIZE] = False
    ring_nonwhite = int((box[mask] != 255).sum())
    check("静区环像素全白", ring_nonwhite == 0, f"{ring_nonwhite} 个非白像素")

    # ---- 2. 模块 uniform + 矩阵比对 ----
    try:
        rendered = extract_modules(img)
    except ValueError as e:
        check("QR 区域模块提取", False, str(e))
        rendered = None
    if rendered is not None:
        check("QR 区域模块提取（25×25，胞内 uniform）", True)
        ver_expected, ecc = lvgl_encoding(args.url)
        ver, ref_auto = reference_matrix(args.url, ecc)
        check(f"基准编码参数 = LVGL boostEcl 复刻（v{ver_expected}/ECC {ecc}）",
              ver == ver_expected == EXPECTED_VERSION, f"python-qrcode 选了 v{ver}")
        if np.array_equal(rendered, ref_auto):
            check("逐模块比对 = python-qrcode 基准（auto mask）", True)
        else:
            # 掩码选择实现差异兜底：8 个掩码中必须恰有一个与渲染完全一致
            hits = [m for m in range(8)
                    if np.array_equal(rendered, reference_matrix(args.url, ecc, mask=m)[1])]
            check("逐模块比对 = python-qrcode 基准（8 掩码枚举）", len(hits) == 1,
                  f"auto 掩码不匹配且枚举命中 {hits}（0=矩阵错，>1=不可能）")
            if len(hits) == 1:
                print(f"    注：Nayuki 与 python-qrcode 的 auto 掩码选择不同（渲染用 mask {hits[0]}），矩阵本身正确")

        # ---- 3. 解码断言（端到端可扫的离线等价）----
        crop = img[BOX_Y:BOX_Y + BOX_SIZE, BOX_X:BOX_X + BOX_SIZE]
        big = cv2.resize(crop, None, fx=4, fy=4, interpolation=cv2.INTER_NEAREST)
        text, _, _ = cv2.QRCodeDetector().detectAndDecode(big)
        check("OpenCV QRCodeDetector 解码还原 URL", text == args.url,
              f"解出 \"{text}\"，期望 \"{args.url}\"")

    print()
    if failures:
        print(f"QR 离线验证失败 {len(failures)} 项：{failures}")
        return 1
    print("QR 离线验证全部通过：静区 4 模块 + 矩阵与独立基准一致 + 解码还原 URL")
    return 0


if __name__ == "__main__":
    sys.exit(main())
