# 宿主端编译并运行并发/生命周期定向压力测试（工单 62；Windows + MinGW g++）。
# 覆盖：S1 双源播放/停止交错（D-01）/ S2 双源输出租约交错（D-02）/
#       S3 窗口重入 + 录音中 SD 租约冲突组合（D-03）——见 stress_concurrency.cc 头注释。
# 用法: pwsh -File build_and_run.ps1（check_all.ps1 conc 段同款调用）
#
# 控制台代码页自愈（工单 62 实测教训）：前序段（如 lunar build_and_run）把共享
# 控制台 OutputEncoding 置为 UTF-8 后，WinLibs ld 在中文用户名安装路径下解析
# crt/库路径失败（cannot find crt2.o/default-manifest.o，与 check_all.ps1 头注
# LC_CTYPE 故障同根因）——本脚本编译前强制恢复系统 ANSI 代码页（注意 pwsh7 的
# [Text.Encoding]::Default 是 UTF-8 不是 ACP，须按 CurrentCulture ANSICodePage
# 取），运行前才切 UTF-8 读中文输出；连跑多轮不再互相毒化。
$ErrorActionPreference = 'Stop'
$root = Resolve-Path (Join-Path $PSScriptRoot '..\..\..')
$boardDir = Join-Path $root 'main\boards\waveshare-s3-rlcd-4.2'
$outDir = Join-Path $PSScriptRoot 'build'
New-Item -ItemType Directory -Force -Path $outDir | Out-Null
$exe = Join-Path $outDir 'stress_concurrency.exe'

try {
    $ansi = [System.Text.Encoding]::GetEncoding(
        [System.Globalization.CultureInfo]::CurrentCulture.TextInfo.ANSICodePage)
    [Console]::OutputEncoding = $ansi
} catch { }

& g++ -std=c++17 -Wall -Wextra -Werror -O2 `
    -I $boardDir `
    (Join-Path $PSScriptRoot 'stress_concurrency.cc') `
    -o $exe
if ($LASTEXITCODE -ne 0) { throw "compile failed: $LASTEXITCODE" }

[Console]::OutputEncoding = [System.Text.Encoding]::UTF8
& $exe
exit $LASTEXITCODE
