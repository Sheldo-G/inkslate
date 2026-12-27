# 安装 git pre-commit 钩子（工单 36 retro ②）。幂等可重跑，新克隆后重装即可。
#
# 钩子内容：调 scripts/check_all.ps1 -Fast -Strict（格式审计 + 宿主测试含
# include/contract/buildcfg 三审计 + lunar 宿主测试；工单 51/Q-08 起加 -Strict——
# 必需段 SKIP 判失败，干净开发机应零 SKIP，仅环境自愈失败才拦提交并落 diag.log）。
# 全量套件（sim 渲染/QR/设备构建）手动跑：
#   pwsh -File scripts/check_all.ps1
# 单次提交跳过门禁：git commit --no-verify
#
# 注意：钩子装在主 .git/hooks（core.hooksPath 未改时），全部 worktree 共享——
# 因此钩子脚本自带保护：worktree 基线早于工单 36（无 scripts/check_all.ps1）时直接放行，
# 不会阻塞并行工单的提交。改本脚本后需重跑一次安装才生效（共享钩子，重装时机
# 与并行工单协调：工单 51 版 -Strict 于合并期重装）。
$ErrorActionPreference = 'Stop'

$root = (git rev-parse --show-toplevel).Trim()
$hooksDir = $null
$custom = (git config --get core.hooksPath)
if ($custom) {
    if (-not [System.IO.Path]::IsPathRooted($custom)) { $custom = Join-Path $root $custom }
    $hooksDir = [System.IO.Path]::GetFullPath($custom)
} else {
    # worktree 下 --git-common-dir 指向主 .git（可能为相对路径）
    $common = (git rev-parse --git-common-dir).Trim()
    if (-not [System.IO.Path]::IsPathRooted($common)) { $common = Join-Path $root $common }
    $hooksDir = [System.IO.Path]::GetFullPath((Join-Path $common 'hooks'))
}
New-Item -ItemType Directory -Force -Path $hooksDir | Out-Null

# sh 脚本必须 LF 行尾（CRLF 会让 git-sh 报 "\r: command not found"）
$hook = @'
#!/bin/sh
# pre-commit 快速门禁（工单 36；工单 51/Q-08 起 -Fast -Strict：必需段 SKIP 判失败）
# 全量：pwsh -File scripts/check_all.ps1   跳过：git commit --no-verify
repo_root=$(git rev-parse --show-toplevel) || exit 0
# git-sh 向钩子导出 LC_CTYPE=C.UTF-8（及 TMPDIR），会让 UCRT MinGW g++/as/ld 的 setlocale
# 切到 UTF-8，而 Win32 ANSI API 仍按系统 ACP(GBK) 解析路径——中文用户名/安装路径全部
# "No such file or directory"（t36 实测根因，probe 差分定位）。清掉恢复与直跑一致的 C locale。
unset LC_CTYPE LC_ALL LANG LANGUAGE LC_COLLATE LC_MESSAGES LC_MONETARY LC_NUMERIC LC_TIME TMPDIR
if [ ! -f "$repo_root/scripts/check_all.ps1" ]; then
    echo "pre-commit: 未找到 scripts/check_all.ps1（worktree 基线早于工单 36），跳过门禁" >&2
    exit 0
fi
if command -v pwsh >/dev/null 2>&1; then
    PS_BIN=pwsh
elif command -v powershell >/dev/null 2>&1; then
    PS_BIN=powershell
else
    echo "pre-commit: 未找到 pwsh/powershell，跳过门禁" >&2
    exit 0
fi
exec "$PS_BIN" -NoProfile -ExecutionPolicy Bypass -File "$repo_root/scripts/check_all.ps1" -Fast -Strict
'@

$hookPath = Join-Path $hooksDir 'pre-commit'
[System.IO.File]::WriteAllText($hookPath, ($hook -replace "`r`n", "`n"),
    [System.Text.UTF8Encoding]::new($false))

Write-Host "已安装 pre-commit 钩子：$hookPath" -ForegroundColor Green
Write-Host "  快子集 = 格式审计 + 宿主测试（含 include/contract/buildcfg 审计）+ lunar 宿主测试（-Fast -Strict：必需段 SKIP 判失败）"
Write-Host "  全量手动跑：pwsh -File scripts/check_all.ps1；跳过：git commit --no-verify"
