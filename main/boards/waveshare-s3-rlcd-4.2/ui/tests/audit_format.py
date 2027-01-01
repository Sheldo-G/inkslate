#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""格式审计（工单 36 retro ⑤）：ColumnLimit 行宽守门——机械违例交给确定性检查。

背景：code-review Standards 轴曾在 4 个文件抓到 33 行超 100 列（.clang-format
明文规定 ColumnLimit: 100），全靠人审。本审计把"行宽"这一条机械化，接入
scripts/check_all.ps1 与 pre-commit 钩子；reviewer 只管 judgement call。

──────────────────────── 扫描域（本项目新代码） ────────────────────────
  - main/boards/waveshare-s3-rlcd-4.2/ui/    framework/apps/host/tests（本项目全新）
  - main/boards/waveshare-s3-rlcd-4.2/sim/   模拟器（本项目全新；跳过 build/dist/third_party）
  - main/boards/waveshare-s3-rlcd-4.2/managers/ 中本项目新文件（见 PROJECT_MANAGER_PREFIXES：
    music_player.*〔t15〕/ recorder_manager.*〔t16〕/ time_sync.h〔工单20〕/ timezone_config.h〔工单07〕，
    git --diff-filter=A 证据）
  - main/lunar/、test/host/                  本项目全新
  - main/psram_allocator.h、main/ota_server_time.h   本项目抽出的设备同源纯函数头

──────────────────── 上游域排除清单（fork 基线，纪律：不动） ────────────────────
  - main/audio/、main/protocols/、main/application.*、main/boards/<其他板型>/ 等
    全部 main/ 上游文件（例：mqtt_protocol.cc 剩 8 行超限经 blame 确认全为上游遗留，
    见 .scratch/rlcd-ui-rebuild/code-review-fixes.md A2）
  - managers/pomodoro_manager.*、sdcard_manager.*、sensor_manager.*
    （上游提交 a39b60c / 2cc38df 引入，2026-02，非本项目文件）
  - 板级根文件 waveshare-s3-rlcd-4.2.cc / rlcd_driver.* / custom_lcd_display.* /
    config.h / compat_ui.cc / data_update_task.cc —— 上游板支持与本项目改动混合，
    行归属不明，不入扫描域
  - managed_components/、sim 的 build 产物与 dist/ JS 产物

──────────────────────────── 计数模型（裁剪决策） ────────────────────────────
违例 = 单行 Unicode 码点数（tab 按 4 展开）> ColumnLimit（从仓库根 .clang-format 解析）。
不直接采用 `clang-format --dry-run -Werror` 作门禁，实测依据（工单 36）：
  1) dry-run 对每个风格差异 hunk 都报同一条 "code should be clang-formatted"，
     无法隔离 ColumnLimit 单项；本项目纪律是"手工折行、最小 diff"
     （code-review-fixes.md A2：整文件 clang-format 对 control_plane.cc =
     381 插入/298 删除，判定噪声过大弃用），文件并非全量 clang-format 干净，
     直接当门禁 = 全域误报红。
  2) clang-format 将东亚宽字符计 2 列，会把 33 行密集中文注释（本项目 house
     style）拉入违例；A2 修复时确立的"逐行长度扫描"即码点计数，本审计沿用，
     与既有基线一致。
可选 --crosscheck：探测 clang-format（PATH → IDF esp-clang 工具链），对扫描域跑
dry-run 并报违例 hunk 计数；仅信息输出，不影响退出码，默认关闭（慢且噪声大）。

──────────────────────── 存量豁免基线（BASELINE） ────────────────────────
按"行内容 sha1 前 16 位"豁免（不用行号——行号随并行工单编辑漂移）。当前 12 行
全部位于工单 35 并行冻结区（ui/apps/* 与 sim/core/* 正被 t35 重写，本票边界
不触碰）。t35 合入 integration 后：折行修复这些行 → 基线自动失配 → 本脚本报
"陈旧豁免可清理" → 跑 `python audit_format.py --prune` 重写基线段落。
新增违例（不在基线）一律 FAIL，冻结区也不例外。

用法：python audit_format.py [--crosscheck] [--prune]   （check_all.ps1 自动调用）
退出码：0 = 无新增违例；1 = 存在新增违例；2 = 环境/配置错误。
"""
import argparse
import glob
import hashlib
import os
import re
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
BOARD_DIR = os.path.abspath(os.path.join(HERE, "..", ".."))
REPO_ROOT = os.path.abspath(os.path.join(BOARD_DIR, "..", "..", ".."))

CODE_EXTS = (".cc", ".cpp", ".c", ".h", ".hpp")
SKIP_DIRS = {"build", "dist", "third_party", "managed_components", "node_modules"}

# managers/ 中本项目新文件的文件名前缀（上游 pomodoro/sdcard/sensor 不扫，见模块 docstring）
PROJECT_MANAGER_PREFIXES = (
    "music_player.", "recorder_manager.", "time_sync.h", "timezone_config.h",
    # 工单 62 并发/生命周期所有权 seam（审计 D-01/D-02/D-03，宿主可测纯头）
    "decoder_registry.", "output_lease.", "lifecycle_handoff.",
    # 工单 62 微轮 #2：推流第三源接线的板级安装实现
    "media_resource_bridge_board.",
)

# 独立入域的单文件（相对仓库根）
EXTRA_FILES = ("main/psram_allocator.h", "main/ota_server_time.h",
               # 工单 62 微轮 #2：推流第三源接线桥（板级无关纯件，宿主可测）
               "main/media_resource_bridge.h", "main/media_resource_bridge.cc",
               # 工单 63：板能力 caps（Kconfig 派生单一事实源）+ B/C 变体触摸引脚头
               "main/boards/waveshare-s3-rlcd-4.2/board_caps.h",
               "main/boards/waveshare-s3-rlcd-4.2b/variant_config.h",
               "main/boards/waveshare-s3-rlcd-4.2c/variant_config.h")

# BASELINE-BEGIN（--prune 重写此段；条目 = 文件: [sha1(行内容)前16位, ...]）
BASELINE = {
    # ── t35 并行冻结区（工单 35 主菜单视觉重做 + 状态栏 mock），t36 边界不触碰 ──
    "ui/apps/menu_page.cc": ["69c2dfe231577100"],                                   # L511 动画条件
    "ui/apps/pics_model.cc": ["ea97cf4733f7b9fd", "07d092eb037f25dc"],              # L38/L41 宽高比判定
    "ui/apps/weather_model.cc": ["bcc9082ecdc3584c", "4e35e6ff58d48ecf"],           # L92/L95 JSON 字面量解析
    "sim/core/mock_services.cc": ["e9c9d94f3b5ffafc", "5ad904c37b1cb8a3",           # L29/L265/L577/
                                  "d54ccb4949b4d069", "b8060cd09c8bfa62",           # L811/L829/L839
                                  "be9fa274b3174e55", "93012d60f9b3bf16"],
    "sim/core/mock_services.h": ["976412a1cffe2a17"],                               # L26 GetString override
}
# BASELINE-END
# 基线键为扫描域内相对路径（相对 BOARD_DIR 或 REPO_ROOT，见 domain_files 的 rel 规则）

failures = []


def read_column_limit():
    path = os.path.join(REPO_ROOT, ".clang-format")
    try:
        with open(path, "r", encoding="utf-8") as f:
            m = re.search(r"^ColumnLimit:\s*(\d+)", f.read(), re.M)
        return int(m.group(1)) if m else 100
    except OSError:
        return 100


def walk_code_files(root, rel_to):
    """收集 root 下代码文件，返回 (abs, rel) 列表；rel 相对 rel_to，统一 / 分隔。"""
    out = []
    for dirpath, dirnames, filenames in os.walk(root):
        dirnames[:] = [d for d in dirnames if d not in SKIP_DIRS]
        for name in sorted(filenames):
            if name.endswith(CODE_EXTS):
                ap = os.path.join(dirpath, name)
                rel = os.path.relpath(ap, rel_to).replace(os.sep, "/")
                out.append((ap, rel))
    return out


def domain_files():
    files = []
    files += walk_code_files(os.path.join(BOARD_DIR, "ui"), BOARD_DIR)
    files += walk_code_files(os.path.join(BOARD_DIR, "sim"), BOARD_DIR)
    mgr_dir = os.path.join(BOARD_DIR, "managers")
    if os.path.isdir(mgr_dir):
        for name in sorted(os.listdir(mgr_dir)):
            if name.endswith(CODE_EXTS) and name.startswith(PROJECT_MANAGER_PREFIXES):
                files.append((os.path.join(mgr_dir, name), "managers/" + name))
    files += walk_code_files(os.path.join(REPO_ROOT, "main", "lunar"), REPO_ROOT)
    files += walk_code_files(os.path.join(REPO_ROOT, "test", "host"), REPO_ROOT)
    for rel in EXTRA_FILES:
        ap = os.path.join(REPO_ROOT, rel.replace("/", os.sep))
        if os.path.isfile(ap):
            files.append((ap, rel))
    return files


def baseline_lookup(rel):
    """基线键兼容两种写法：带板目录前缀或域内短路径。"""
    short_forms = {
        rel,
        rel.replace("main/boards/waveshare-s3-rlcd-4.2/", ""),
    }
    if rel.startswith("main/"):
        short_forms.add(rel[len("main/"):])
    for form in short_forms:
        if form in BASELINE:
            return BASELINE[form]
        board_form = "main/boards/waveshare-s3-rlcd-4.2/" + form
        if board_form in BASELINE:
            return BASELINE[board_form]
    return []


def find_clang_format():
    exe = shutil.which("clang-format")
    if exe:
        return exe
    # 回退探测仅在 IDF_TOOLS_PATH 已设置时生效（去个人化：不再兜底个人安装路径）
    tools = os.environ.get("IDF_TOOLS_PATH")
    if tools:
        hits = sorted(glob.glob(os.path.join(tools, "esp-clang", "*", "esp-clang", "bin",
                                             "clang-format.exe")))
        if hits:
            return hits[-1]
    return None


def scan(limit):
    """返回 (files, lines, violations, exempt_used)；violations = [(rel, lineno, len, text)]"""
    files = domain_files()
    total_lines = 0
    violations = []
    exempt_used = {}  # rel -> {hash: count}
    for ap, rel in files:
        try:
            with open(ap, "r", encoding="utf-8", errors="replace") as f:
                content = f.read()
        except OSError as e:
            print(f"  [FAIL] 读取失败 {rel}: {e}")
            failures.append(rel)
            continue
        lines = content.splitlines()
        total_lines += len(lines)
        allowed = list(baseline_lookup(rel))
        for i, line in enumerate(lines):
            if len(line.expandtabs(4)) <= limit:
                continue
            h = hashlib.sha1(line.encode("utf-8")).hexdigest()[:16]
            if h in allowed:
                allowed.remove(h)
                exempt_used.setdefault(rel, {})[h] = exempt_used.get(rel, {}).get(h, 0) + 1
            else:
                violations.append((rel, i + 1, len(line.expandtabs(4)), line.strip()))
    # 陈旧豁免 = 基线条目未被消费
    stale = []
    for rel, hashes in BASELINE.items():
        used = exempt_used.get(rel, {})
        pool = list(hashes)
        for h, n in used.items():
            for _ in range(n):
                if h in pool:
                    pool.remove(h)
        for h in pool:
            stale.append((rel, h))
    return files, total_lines, violations, exempt_used, stale


def crosscheck(files):
    exe = find_clang_format()
    if not exe:
        print("  [SKIP] --crosscheck：未找到 clang-format（PATH 与 IDF esp-clang 均无）")
        return
    print(f"  [INFO] crosscheck 引擎：{exe}")
    total = 0
    per_file = []
    for ap, rel in files:
        r = subprocess.run([exe, "--dry-run", "--style=file", ap],
                           capture_output=True, text=True, encoding="utf-8",
                           errors="replace")
        n = (r.stdout + r.stderr).count("clang-format-violations")
        if n:
            per_file.append((rel, n))
            total += n
    print(f"  [INFO] clang-format dry-run 全风格违例 hunk：{total}（{len(per_file)} 文件；"
          f"含缩进/空格等非行宽项，仅参考，不计门禁）")
    for rel, n in sorted(per_file, key=lambda x: -x[1])[:10]:
        print(f"         {n:5d}  {rel}")


def prune(stale):
    """重写 BASE-BEGIN..END 段：剔除陈旧条目。仅在 --prune 时调用。"""
    if not stale:
        print("  [INFO] --prune：无陈旧条目，基线未变")
        return
    live = {}
    stale_keys = {(rel, h) for rel, h in stale}
    for rel, hashes in BASELINE.items():
        keep = [h for h in hashes if (rel, h) not in stale_keys]
        if keep:
            live[rel] = keep
    path = os.path.abspath(__file__)
    with open(path, "r", encoding="utf-8") as f:
        src = f.read()
    lines = ["# BASELINE-BEGIN（--prune 重写此段；条目 = 文件: [sha1(行内容)前16位, ...]）",
             "BASELINE = {"]
    for rel in sorted(live):
        lines.append(f"    {rel!r}: {live[rel]!r},")
    lines += ["}", "# BASELINE-END"]
    new_block = "\n".join(lines)
    src2 = re.sub(r"# BASELINE-BEGIN.*?# BASELINE-END", new_block, src, flags=re.S)
    if src2 == src:
        print("  [FAIL] --prune：未找到 BASELINE 标记段，未改动")
        sys.exit(2)
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(src2)
    print(f"  [INFO] --prune：已清理 {len(stale)} 条陈旧豁免并重写基线（注意保留原注释需手工补）")


def main():
    ap = argparse.ArgumentParser(description="ColumnLimit 行宽审计（工单 36）")
    ap.add_argument("--crosscheck", action="store_true",
                    help="附加 clang-format --dry-run 全风格违例计数（仅信息，不计门禁）")
    ap.add_argument("--prune", action="store_true",
                    help="重写基线段，剔除已失配（被并行工单改写）的陈旧豁免条目")
    args = ap.parse_args()

    limit = read_column_limit()
    print(f"格式审计（工单 36）：ColumnLimit {limit} 行宽守门（码点计数，tab=4）")
    files, total_lines, violations, exempt_used, stale = scan(limit)
    exempt_n = sum(sum(v.values()) for v in exempt_used.values())
    print(f"  扫描 {len(files)} 文件 / {total_lines} 行（本项目域；上游域排除清单见脚本头）")

    if violations:
        print(f"  [FAIL] 新增违例 {len(violations)} 行：")
        for rel, ln, width, text in violations:
            shown = text if len(text) <= 90 else text[:87] + "..."
            print(f"         {rel}:{ln}（{width} 列）{shown}")
        failures.append("width")
    else:
        print(f"  [PASS] 新增违例 0 行")
    print(f"  [INFO] 存量豁免 {exempt_n} 行（BASELINE：t35 并行冻结区，见脚本头说明）")
    if stale:
        print(f"  [WARN] 陈旧豁免 {len(stale)} 条（对应行已被改写）：可跑 --prune 清理")
        for rel, h in stale:
            print(f"         {rel} {h}")
    if args.prune:
        prune(stale)
    if args.crosscheck:
        crosscheck(files)

    if failures:
        print(f"\n格式审计失败：{len(violations)} 行新增超 {limit} 列——请手工折行"
              f"（纪律：最小 diff，不跑 clang-format -i，见 code-review-fixes.md A2）")
        sys.exit(1)
    print(f"\n格式审计全部通过（新增违例 0，豁免 {exempt_n}）")
    sys.exit(0)


if __name__ == "__main__":
    main()
