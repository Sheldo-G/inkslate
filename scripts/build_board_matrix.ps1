# 板矩阵编译（工单 63 多板脚手架）：三板型 × idf.py build，全部 EXIT=0 才算过。
# release 流水线段（docs/agents/publishing.md 第 1/6 步引用）；日常在板级/Kconfig/
# CMake/触摸层改动后手动跑。
#
# 用法（IDF 环境已 export 的 pwsh）：
#   pwsh -File scripts/build_board_matrix.ps1                # 三板全跑
#   pwsh -File scripts/build_board_matrix.ps1 -Boards b,c    # 子集
#
# 机制：
# - A 板（默认板）= 仓库根 sdkconfig + 默认 build/ 目录（与 check_all/日常构建
#   同一产物路径，暖缓存增量）；
# - B/C 板 = sdkconfig.matrix_<板名>（从根 sdkconfig 派生：剔除 CONFIG_BOARD_TYPE_*
#   与 CONFIG_RLCD_BOARD_* 行后追加该板型行 + 板目录 config.json sdkconfig_append，
#   查重）+ 独立 build_matrix/<板名> 目录（冷缓存全量重建，一轮 ~12-18 分钟）；
# - 依赖：family secret_config.h（setup_build.ps1 产物，三板共享）；B/C 首跑会
#   经组件管理器拉取 espressif/esp_lcd_touch（registry，dependencies.lock 记账）。
# - 产物账：每板记录 EXIT / 耗时 / xiaozhi.bin 字节数（per-board bin 命名与
#   Release 平台条目见 publishing.md 第 8 步）。
param(
    [string[]]$Boards = @('a', 'b', 'c')
)
$ErrorActionPreference = 'Stop'
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
Set-Location $repoRoot

if (-not (Get-Command idf.py -ErrorAction SilentlyContinue)) {
    Write-Host "未探测到 idf.py——先在 IDF 环境执行（export.ps1）再跑本脚本" -ForegroundColor Red
    exit 2
}
if (-not (Test-Path (Join-Path $repoRoot 'sdkconfig'))) {
    Write-Host "根 sdkconfig 缺失——先跑 pwsh -File scripts/setup_build.ps1" -ForegroundColor Red
    exit 2
}

$boardMap = [ordered]@{
    'a' = @{ dir = 'waveshare-s3-rlcd-4.2';  kconfig = 'CONFIG_BOARD_TYPE_WAVESHARE_S3_RLCD_4_2' }
    'b' = @{ dir = 'waveshare-s3-rlcd-4.2b'; kconfig = 'CONFIG_BOARD_TYPE_WAVESHARE_S3_RLCD_4_2B' }
    'c' = @{ dir = 'waveshare-s3-rlcd-4.2c'; kconfig = 'CONFIG_BOARD_TYPE_WAVESHARE_S3_RLCD_4_2C' }
}

$results = [System.Collections.Generic.List[object]]::new()
foreach ($key in $Boards) {
    if (-not $boardMap.Contains($key)) { Write-Host "未知板键: $key（可选 a/b/c）" -ForegroundColor Red; exit 2 }
    $board = $boardMap[$key]
    $boardDirName = $board.dir
    $cfgPath = Join-Path $repoRoot "main/boards/$boardDirName/config.json"
    if (-not (Test-Path $cfgPath)) { Write-Host "缺板级 config.json: $cfgPath" -ForegroundColor Red; exit 2 }
    $cfg = Get-Content $cfgPath -Raw -Encoding UTF8 | ConvertFrom-Json
    $append = @($cfg.builds[0].sdkconfig_append)

    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    if ($key -eq 'a') {
        # 默认板：根 sdkconfig + 默认 build/（暖缓存；板型行由 setup_build 保证在位）
        Write-Host "`n===== 板 [$key] $boardDirName（默认板，build/ 增量）=====" -ForegroundColor Cyan
        idf.py build *> "build_matrix_$key.log"
        $exit = $LASTEXITCODE
        $log = "build_matrix_$key.log"
    } else {
        # 变体板：派生 sdkconfig + 独立 build_matrix 目录（冷缓存全量）
        $sdkName = "sdkconfig.matrix_$boardDirName"
        $lines = Get-Content (Join-Path $repoRoot 'sdkconfig') -Encoding UTF8 |
            Where-Object { $_ -notmatch '^#?\s*CONFIG_BOARD_TYPE_' -and $_ -notmatch '^#?\s*CONFIG_RLCD_BOARD_' }
        $lines += "$($board.kconfig)=y"
        foreach ($a in $append) {
            $name = ($a -split '=')[0]
            $lines = @($lines | Where-Object { $_ -notmatch "^#?\s*$([regex]::Escape($name))([ =]|$)" })
            $lines += $a
        }
        Set-Content -Path (Join-Path $repoRoot $sdkName) -Value $lines -Encoding UTF8
        Write-Host "`n===== 板 [$key] $boardDirName（$sdkName + build_matrix/$boardDirName 冷建）=====" -ForegroundColor Cyan
        idf.py -B "build_matrix/$boardDirName" -D "SDKCONFIG=$sdkName" build *> "build_matrix_$key.log"
        $exit = $LASTEXITCODE
        $log = "build_matrix_$key.log"
    }
    $sw.Stop()
    $sizeLine = (Select-String -Path $log -Pattern 'xiaozhi\.bin binary size (0x[0-9a-f]+)' |
                 Select-Object -Last 1)
    $size = if ($sizeLine) { $sizeLine.Matches[0].Groups[1].Value } else { '-' }
    $results.Add([pscustomobject]@{
        板 = "$key ($boardDirName)"; EXIT = $exit
        秒 = [math]::Round($sw.Elapsed.TotalSeconds, 0); app尺寸 = $size; 日志 = $log
    })
    if ($exit -ne 0) {
        Write-Host "[FAIL] 板 [$key] EXIT=$exit（日志尾：）" -ForegroundColor Red
        Get-Content $log -Tail 15
    }
}

Write-Host "`n========== 板矩阵编译摘要 ==========" -ForegroundColor Cyan
$results | Format-Table -AutoSize | Out-String -Width 160 | Write-Host
$failed = @($results | Where-Object { $_.EXIT -ne 0 })
if ($failed.Count -gt 0) {
    Write-Host "板矩阵失败：$($failed.板 -join ', ')" -ForegroundColor Red
    exit 1
}
Write-Host "板矩阵全部通过：$($results.Count) 板 EXIT=0" -ForegroundColor Green
exit 0
