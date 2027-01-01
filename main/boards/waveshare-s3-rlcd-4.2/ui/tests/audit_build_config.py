#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""构建配置持久化审计（工单 31）：QR 开关必须存在于所有持久化载体。

背景：工单 08 只把 CONFIG_LV_USE_QRCODE=y 追加到了当时的本地 sdkconfig
（gitignored），没有进任何持久化载体——新克隆/新 worktree 构建出的固件
`#if LV_USE_QRCODE` 整段被裁掉，真机 webcfg 页只画白底静区框、无二维码
（P1 人工走查 C 组实测缺陷）。本审计守门四个载体，全部通过退出码 0：

  A. 板级 config.json —— sdkconfig_append 含 CONFIG_LV_USE_QRCODE=y
     （scripts/release.py 发布流程的唯一配置来源；板级载体，不影响其他板型：
     全局 sdkconfig.defaults 开 QR 会让其他板型撞上 qrcodegen 重复符号链接错）
  B. 仓库根 AGENTS.md —— 构建清单追加项含 CONFIG_LV_USE_QRCODE=y
     （手工 idf.py build 流程的文档事实来源）
  C. sim/lv_conf.h —— LV_USE_QRCODE 1（模拟器与设备两端同开，渲染一致性义务）
  D. main/CMakeLists.txt —— qrcodegen 符号重命名守卫仍在
     （CONFIG_LV_USE_QRCODE=y 生效的前提：不与 esp_emote_gfx 内嵌副本撞符号）
  E. scripts/setup_build.ps1 —— $requiredLines 全量包含 config.json sdkconfig_append
     各项 + 板型行（工单 51/Q-01：FONT_PLACEHOLDER 曾在 config.json 有而引导脚本无，
     新克隆一键引导后缺字无占位回退且本审计全绿——config.json 为规范源，
     引导脚本必须机器校验对齐，不再靠人肉三方同步）

用法：python audit_build_config.py   （run_tests.ps1 自动调用）
"""
import json
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
BOARD_DIR = os.path.abspath(os.path.join(HERE, "..", ".."))
REPO_ROOT = os.path.abspath(os.path.join(BOARD_DIR, "..", "..", ".."))

failures = []


def check(name, ok, detail=""):
    mark = "PASS" if ok else "FAIL"
    print(f"  [{mark}] {name}" + (f" —— {detail}" if detail and not ok else ""))
    if not ok:
        failures.append(name)


def read(path):
    with open(path, "r", encoding="utf-8") as f:
        return f.read()


print("构建配置持久化审计（工单 31）")

# ---------- A. 板级 config.json：release.py 流程载体 ----------
cfg_path = os.path.join(BOARD_DIR, "config.json")
appends = []
try:
    cfg = json.loads(read(cfg_path))
    for build in cfg.get("builds", []):
        appends.extend(build.get("sdkconfig_append", []))
    check("A. config.json sdkconfig_append 含 CONFIG_LV_USE_QRCODE=y",
          "CONFIG_LV_USE_QRCODE=y" in appends,
          f"实际 append 项：{appends}")
except (OSError, ValueError, KeyError) as e:
    check("A. config.json 可解析", False, str(e))

# ---------- B. AGENTS.md：手工构建流程文档载体 ----------
agents = read(os.path.join(REPO_ROOT, "AGENTS.md"))
check("B. AGENTS.md 构建清单含 CONFIG_LV_USE_QRCODE=y",
      "CONFIG_LV_USE_QRCODE=y" in agents,
      "手工 idf.py 流程按 AGENTS.md 追加 sdkconfig，缺该项则新克隆构建无 QR")

# ---------- C. sim/lv_conf.h：模拟器端同开 ----------
lv_conf = read(os.path.join(BOARD_DIR, "sim", "lv_conf.h"))
check("C. sim/lv_conf.h LV_USE_QRCODE 1",
      re.search(r"^\s*#define\s+LV_USE_QRCODE\s+1\b", lv_conf, re.M) is not None)

# ---------- D. main/CMakeLists.txt：qrcodegen 符号重命名守卫 ----------
cmake = read(os.path.join(REPO_ROOT, "main", "CMakeLists.txt"))
# 工单 63：守卫条件从单板 choice 扩为 family 判定（三变体同款 QR 开关）
check("D. qrcodegen 符号重命名守卫存在（CONFIG_LV_USE_QRCODE 门控）",
      "RLCD_BOARD_FAMILY AND CONFIG_LV_USE_QRCODE" in cmake
      and '"${qr_sym}=rlcd_${qr_sym}"' in cmake)

# ---------- E. scripts/setup_build.ps1：一键引导载体与规范源对齐（工单 51/Q-01） ----------
ps1 = read(os.path.join(REPO_ROOT, "scripts", "setup_build.ps1"))
m = re.search(r"\$requiredLines\s*=\s*@\((.*?)\)", ps1, re.S)
required = re.findall(r"'([^']+)'", m.group(1)) if m else []
missing = [a for a in appends if a not in required]
check("E. setup_build.ps1 requiredLines 全量包含 config.json sdkconfig_append",
      m is not None and not missing,
      f"缺失项：{missing}（config.json 为规范源，引导脚本必须全量对齐）")
check("E2. setup_build.ps1 requiredLines 含板型行",
      "CONFIG_BOARD_TYPE_WAVESHARE_S3_RLCD_4_2=y" in required)

if failures:
    print(f"\n构建配置审计失败 {len(failures)} 项：{failures}")
    sys.exit(1)
print("\n构建配置审计全部通过（6/6）")
sys.exit(0)
