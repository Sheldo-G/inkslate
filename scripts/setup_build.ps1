# 一键构建引导（工单 36 retro ①）：幂等，可重复跑，替代 AGENTS.md 原三行手工步骤。
#
# 完成三步（每步先检测、已就绪则跳过）：
#   1. sdkconfig 缺失或 CONFIG_IDF_TARGET 不是 "esp32s3" → idf.py set-target esp32s3
#   2. sdkconfig 末尾追加 4 行板型配置（逐行查重再追加；Kconfig 取最后出现，
#      覆盖 set-target 生成的默认板型与 "# CONFIG_... is not set" 行——工单 31 实证）
#   3. main/boards/waveshare-s3-rlcd-4.2/secret_config.h 不存在 → 从 example 复制
#
# 用法（仓库根任意处）：pwsh -File scripts/setup_build.ps1 [-IdfRoot D:\ESP\v5.5.6]
# 完成后构建（本脚本的环境加载不回流到调用会话，需自行 export）：
#   $env:IDF_TOOLS_PATH='<IdfRoot>\tools'
#   . '<IdfRoot>\esp-idf\export.ps1'
#   idf.py build
#
# 长输出纪律（AGENTS.md 卫生规则）：set-target / export 输出全部落 %TEMP% 日志，只回显结果。
param(
    [string]$IdfRoot = $(if ($env:IDF_ROOT) { $env:IDF_ROOT } else { 'D:\ESP\v5.5.6' })
)
$ErrorActionPreference = 'Stop'

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$boardDir = Join-Path $repoRoot 'main\boards\waveshare-s3-rlcd-4.2'
$sdkconfig = Join-Path $repoRoot 'sdkconfig'
$logDir = Join-Path $env:TEMP 'rlcd_setup_build'
New-Item -ItemType Directory -Force -Path $logDir | Out-Null

# 4 行板型配置（与板级 config.json sdkconfig_append + AGENTS.md 构建清单三方同步，
# 由 ui/tests/audit_build_config.py 守门；QR 行缺失时 webcfg 页二维码被编译裁掉，见工单 31）
$requiredLines = @(
    'CONFIG_BOARD_TYPE_WAVESHARE_S3_RLCD_4_2=y',
    'CONFIG_USE_WECHAT_MESSAGE_STYLE=n',
    'CONFIG_USE_DEVICE_AEC=y',
    'CONFIG_LV_USE_QRCODE=y'
)

function Show-Tail([string]$log, [int]$n = 15) {
    if (Test-Path $log) { Get-Content $log -Tail $n }
}

# ---------- 步骤 0：IDF 环境（仅本脚本进程内生效；set-target 需要 idf.py） ----------
$exportPs1 = Join-Path $IdfRoot 'esp-idf\export.ps1'
if (-not (Test-Path $exportPs1)) {
    Write-Host "[FAIL] 未找到 ESP-IDF：$exportPs1（用 -IdfRoot 指定安装根，如 D:\ESP\v5.5.6）" -ForegroundColor Red
    exit 1
}
if (-not $env:IDF_TOOLS_PATH) { $env:IDF_TOOLS_PATH = Join-Path $IdfRoot 'tools' }
if ($null -eq (Get-Command idf.py -ErrorAction SilentlyContinue)) {
    Write-Host "== 加载 ESP-IDF 环境（export.ps1，输出落日志）==" -ForegroundColor Cyan
    $exportLog = Join-Path $logDir 'export.log'
    . $exportPs1 *> $exportLog
    if ($null -eq (Get-Command idf.py -ErrorAction SilentlyContinue)) {
        Write-Host "[FAIL] export.ps1 后仍无 idf.py，日志尾部：" -ForegroundColor Red
        Show-Tail $exportLog
        exit 1
    }
    Write-Host "   OK（日志：$exportLog）"
} else {
    Write-Host "== IDF 环境已在当前会话（跳过 export）==" -ForegroundColor Cyan
}

# ---------- 步骤 1：set-target（sdkconfig 缺失或 target 不符时） ----------
$needSetTarget = $true
if (Test-Path $sdkconfig) {
    $targetLine = Select-String -Path $sdkconfig -Pattern '^CONFIG_IDF_TARGET=' | Select-Object -Last 1
    if ($targetLine -and $targetLine.Line -eq 'CONFIG_IDF_TARGET="esp32s3"') { $needSetTarget = $false }
}
if ($needSetTarget) {
    Write-Host "== idf.py set-target esp32s3（输出落日志）==" -ForegroundColor Cyan
    $stLog = Join-Path $logDir 'set_target.log'
    Push-Location $repoRoot
    & idf.py set-target esp32s3 *> $stLog
    $code = $LASTEXITCODE
    Pop-Location
    if ($code -ne 0) {
        Write-Host "[FAIL] set-target EXIT=$code，日志尾部：" -ForegroundColor Red
        Show-Tail $stLog 30
        exit 1
    }
    Write-Host "   OK EXIT=0（日志：$stLog）"
} else {
    Write-Host "== sdkconfig 已存在且 target=esp32s3（跳过 set-target）==" -ForegroundColor Cyan
}

# ---------- 步骤 2：4 行板型配置查重追加 ----------
if (-not (Test-Path $sdkconfig)) {
    Write-Host "[FAIL] set-target 后仍无 sdkconfig：$sdkconfig" -ForegroundColor Red
    exit 1
}
$existing = @(Get-Content $sdkconfig)
$missing = @($requiredLines | Where-Object { $existing -notcontains $_ })
if ($missing.Count -gt 0) {
    # 4 行均为 ASCII；不带 -Encoding，避免 Windows PowerShell 5.1 的 utf8 BOM 差异
    Add-Content -Path $sdkconfig -Value $missing
    Write-Host "== sdkconfig 追加 $($missing.Count) 行板型配置（已查重）==" -ForegroundColor Cyan
    $missing | ForEach-Object { Write-Host "   + $_" }
} else {
    Write-Host "== sdkconfig 4 行板型配置已齐全（跳过追加）==" -ForegroundColor Cyan
}

# ---------- 步骤 3：secret_config.h ----------
$secret = Join-Path $boardDir 'secret_config.h'
$example = "$secret.example"
if (-not (Test-Path $secret)) {
    if (-not (Test-Path $example)) {
        Write-Host "[FAIL] 缺少模板：$example" -ForegroundColor Red
        exit 1
    }
    Copy-Item $example $secret
    Write-Host "== secret_config.h 已从 example 复制（gitignored；按需填和风天气 Key/Host、时区、NTP）==" -ForegroundColor Cyan
} else {
    Write-Host "== secret_config.h 已存在（跳过复制）==" -ForegroundColor Cyan
}

# ---------- 下一步 ----------
Write-Host ""
Write-Host "引导完成。下一步（新会话需先加载 IDF 环境）：" -ForegroundColor Green
Write-Host "  `$env:IDF_TOOLS_PATH='$IdfRoot\tools'"
Write-Host "  . '$exportPs1'"
Write-Host "  idf.py build          # 长输出落日志：idf.py build *> build.log; `$LASTEXITCODE"
exit 0
