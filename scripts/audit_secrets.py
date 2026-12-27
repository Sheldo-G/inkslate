#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""推送前秘密扫描（工单 59C）。

源于 2026-12-27 P0 处置：GEMINI_API_KEY 字面量下架（dev 6c6c324 / public
11154d0，Key 已验证失效 API_KEY_INVALID）。本段把"推送前人肉 grep"固化为
确定性门禁：check_all 全量 + pre-commit Fast 子集均执行（段名 secrets）。

扫描范围 = `git ls-files` 全部 tracked 文本文件（含新增 staged；未 track 的
临时文件不在推送面内故不扫）。二进制按扩展名跳过；UTF-8 解码失败按二进制跳过。

模式表（字面量凭据形态；命中只回报 前6字符+***+长度，绝不回显完整秘密）：
  google_api_key    AIzaSy...            Google API Key（P0 事故同款形态）
  openai_style_key  sk-...               OpenAI/兼容网关风格 Key
  github_pat        ghp_...              GitHub personal access token
  slack_token       xox[baprs]-...       Slack token 族
  private_key       -----BEGIN .. PRIVATE KEY-----  私钥块（Ed25519/RSA/EC 等）
  qweather_key_hdr  X-QW-Api-Key: <值>   和风凭据头带值字面量（代码走变量引用
                    不命中；文档/脚本里的带值形态才命中——票 12 起 Key 只经
                    NVS/编译期头文件，头文件 gitignored，tracked 面应零命中）
  jwt_bearer        Bearer <JWT三段>     JWT 字面量（三段 base64url 精确形态；
                    官方文档占位 "Bearer your_token" 不命中——本仓不引入 JWT）

白名单（文件级清单入库，沿 32-hex 先例 docs/agents/publishing.md）：
  scripts/audit_secrets.py  模式串自引用豁免——qweather_key_hdr 的正则字面量
                            "X-QW-Api-Key:\\s*\\S{10,}" 会被其自身匹配（\\s* 可
                            零宽 + \\S{10,} 吃掉正则余文）；其余六式经构造不自匹配。

退出码：0 = 零命中；1 = 有命中（逐条 file:line + 模式名 + 掩码）。
用法：python scripts/audit_secrets.py [--verbose]
"""
import os
import re
import subprocess
import sys

sys.stdout.reconfigure(encoding="utf-8", errors="replace")

PATTERNS = [
    ("google_api_key", re.compile(r"AIzaSy[A-Za-z0-9_\-]{20,}")),
    ("openai_style_key", re.compile(r"\bsk-[A-Za-z0-9]{20,}")),
    ("github_pat", re.compile(r"\bghp_[A-Za-z0-9]{30,}")),
    ("slack_token", re.compile(r"\bxox[baprs]-")),
    ("private_key", re.compile(r"-----BEGIN [A-Z ]*PRIVATE KEY-----")),
    ("qweather_key_hdr", re.compile(r"X-QW-Api-Key:\s*\S{10,}")),
    ("jwt_bearer", re.compile(
        r"Bearer\s+[A-Za-z0-9_\-]{20,}\.[A-Za-z0-9_\-]{20,}\.[A-Za-z0-9_\-]{10,}")),
]

WHITELIST_FILES = {
    "scripts/audit_secrets.py",  # 模式串自引用（见文件头白名单说明）
}

BINARY_EXT = {
    ".png", ".jpg", ".jpeg", ".gif", ".bmp", ".webp", ".ico", ".bin", ".wav",
    ".mp3", ".ogg", ".zip", ".gz", ".7z", ".pdf", ".woff", ".woff2", ".ttf",
    ".otf", ".eot", ".pyc", ".o", ".a", ".so", ".dll", ".exe", ".elf", ".map",
}


def mask(hit: str) -> str:
    return hit[:6] + "***" + "(len=%d)" % len(hit)


def main() -> int:
    repo_root = subprocess.run(
        ["git", "rev-parse", "--show-toplevel"],
        capture_output=True, check=True).stdout.decode().strip()
    out = subprocess.run(["git", "ls-files", "-z"], capture_output=True,
                         check=True, cwd=repo_root).stdout
    files = [f for f in out.decode("utf-8").split("\0") if f]

    scanned = skipped = 0
    violations = []  # (path, lineno, pattern_name, masked)
    for rel in files:
        norm = rel.replace(os.sep, "/")
        ext = os.path.splitext(norm)[1].lower()
        if ext in BINARY_EXT:
            skipped += 1
            continue
        path = os.path.join(repo_root, rel)
        try:
            raw = open(path, "rb").read()
        except OSError:
            skipped += 1
            continue
        try:
            text = raw.decode("utf-8")
        except UnicodeDecodeError:
            skipped += 1  # 非 UTF-8 按二进制处理（资产/生成物）
            continue
        if "\x00" in text[:8192]:
            skipped += 1
            continue
        scanned += 1
        if norm in WHITELIST_FILES:
            continue
        for lineno, line in enumerate(text.splitlines(), 1):
            for name, rx in PATTERNS:
                m = rx.search(line)
                if m:
                    violations.append((norm, lineno, name, mask(m.group(0))))

    print("秘密扫描（工单 59C）：扫描 %d 文件（跳过二进制 %d），模式 %d 条，白名单 %d 文件"
          % (scanned, skipped, len(PATTERNS), len(WHITELIST_FILES)))
    # ASCII 摘要行（check_all 计数提取用——中文行经 PowerShell 管道存在编码歧义）
    print("SECRET_AUDIT scanned=%d skipped=%d patterns=%d violations=%d"
          % (scanned, skipped, len(PATTERNS), len(violations)))
    if violations:
        print("[FAIL] 命中 %d 处：" % len(violations))
        for path, lineno, name, masked in violations:
            print("       %s:%d  [%s]  %s" % (path, lineno, name, masked))
        print("处置：字面量下架改 env/NVS/gitignored 头文件注入（P0 先例 dev 6c6c324）；"
              "已推送的凭据一律视为泄露=吊销轮换，不重写历史。")
        return 1
    print("[PASS] 零命中")
    return 0


if __name__ == "__main__":
    sys.exit(main())
