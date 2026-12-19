# 统一测试门禁（工单 36 retro ②）：一键聚合快速套件，单退出码 + 各段计数摘要。
#
# 用法：
#   pwsh -File scripts/check_all.ps1              # 全量快速套件（宿主+4审计+格式+sim+QR+lunar）
#   pwsh -File scripts/check_all.ps1 -Fast        # pre-commit 钩子快子集（格式审计+宿主+4审计+lunar，剔除 sim/cmake 慢段）
#   pwsh -File scripts/check_all.ps1 -WithDeviceBuild  # 追加设备构建段（需 IDF 环境）
#
# 段清单（全量模式）：
#   1. format   ui/tests/audit_format.py          行宽审计（工单 36⑤）
#   2. host     ui/tests/run_tests.ps1            宿主框架测试 + include/contract/buildcfg 三审计
#   3. lunar    test/host/lunar/build_and_run.ps1 农历/节气引擎宿主测试
#   4. sim      sim/tests/run_sim_tests.ps1       模拟器 core + render（CMake/Ninja）
#   5. qr       sim/tests/verify_qr.py            QR 矩阵离线验证（依赖段 4 快照 + qrcode/numpy/cv2）
#   6. device   idf.py build                      仅 -WithDeviceBuild；默认段全为宿主级、不依赖 IDF，
#                                                 未探测到 IDF 环境的段自动跳过 + 警告（不计失败）
#
# 依赖探测：g++（MinGW）、python、cmake/ninja（sim 段）、idf.py（device 段）——
# 缺失的段标 SKIP + 黄字警告，其余段照常跑；任一段 FAIL → 退出码 1。
# 长输出纪律：每段输出同时落 %TEMP%\rlcd_check_all\<段名>.log（屏幕照常直排，段内自带摘要）。
param(
    [switch]$Fast,
    [switch]$WithDeviceBuild
)
$ErrorActionPreference = 'Continue'

# git 钩子（git-sh）环境防御（t36 实测根因，probe 差分定位）：
# 1) LC_CTYPE=C.UTF-8：UCRT MinGW g++/as/ld 的 setlocale 会据此切 UTF-8，而 Win32 ANSI API
#    仍按系统 ACP(GBK) 解析——中文用户名 TEMP / 中文路径下的 MinGW 安装全部 ENOENT
#    （"can't create ...\ccXXXX.o" / "ld: cannot find crt2.o"）。直跑无此变量=C locale=正常。
# 2) TMPDIR：钩子环境额外导出（值同 TEMP），一并清除以对齐直跑环境。
foreach ($v in 'LC_CTYPE', 'LC_ALL', 'LANG', 'TMPDIR') {
    $val = (Get-Item "Env:$v" -ErrorAction SilentlyContinue).Value
    if ($val) {
        Write-Host "[WARN] 检测到钩子/MSYS 环境变量 ${v}=[$val]，已清除（避免 MinGW 工具链路径编码错乱）" -ForegroundColor Yellow
        Remove-Item "Env:$v"
    }
}

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$boardDir = Join-Path $repoRoot 'main\boards\waveshare-s3-rlcd-4.2'
$logDir = Join-Path $env:TEMP 'rlcd_check_all'
New-Item -ItemType Directory -Force -Path $logDir | Out-Null
$psExe = (Get-Process -Id $PID).Path
$results = [System.Collections.Generic.List[object]]::new()
$swTotal = [System.Diagnostics.Stopwatch]::StartNew()

function Add-Result([string]$Name, [string]$Status, [string]$Count, [double]$Seconds, [string]$Detail) {
    $results.Add([pscustomobject]@{
        段 = $Name; 状态 = $Status; 计数 = $Count
        秒 = [math]::Round($Seconds, 1); 备注 = $Detail
    })
}

function Invoke-Segment {
    param(
        [Parameter(Mandatory)][string]$Name,
        [Parameter(Mandatory)][ValidateSet('ps', 'py', 'idf')][string]$Kind,
        [Parameter(Mandatory)][string]$Target,
        [string[]]$TargetArgs = @(),
        [string]$CountPattern = '([\d,]+)\s+checks',
        [string]$CountSuffix = 'checks',
        [string]$SkipIfMissing = $null
    )
    if ($SkipIfMissing -and -not (Get-Command $SkipIfMissing -ErrorAction SilentlyContinue)) {
        Write-Host "[SKIP] ${Name}：未探测到 $SkipIfMissing（该段跳过，不计失败）" -ForegroundColor Yellow
        Add-Result $Name 'SKIP' '' 0 "$SkipIfMissing 缺失"
        return
    }
    Write-Host "`n========== 段：$Name ==========" -ForegroundColor Cyan
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    $log = Join-Path $logDir ($Name + '.log')
    $out = $null
    Push-Location $repoRoot
    try {
        switch ($Kind) {
            'ps'  { $out = & $psExe -NoProfile -ExecutionPolicy Bypass -File $Target @TargetArgs 2>&1 | Tee-Object -FilePath $log }
            'py'  { $out = & python $Target @TargetArgs 2>&1 | Tee-Object -FilePath $log }
            'idf' { $out = & idf.py @TargetArgs 2>&1 | Tee-Object -FilePath $log }
        }
    } finally {
        Pop-Location
    }
    $code = $LASTEXITCODE
    $sw.Stop()
    $text = ($out | Out-String)
    $counts = @()
    foreach ($m in [regex]::Matches($text, $CountPattern)) {
        if ($m.Groups.Count -gt 1 -and $m.Groups[1].Success) { $counts += $m.Groups[1].Value }
        else { $counts += 'x' }
    }
    $count = if ($CountPattern -eq '\[PASS\]') { "$($counts.Count) PASS" }
             elseif ($counts.Count -gt 0) { ($counts -join ' + ') + " $CountSuffix" } else { '' }
    if ($code -eq 0) {
        Write-Host "[PASS] ${Name}（$([math]::Round($sw.Elapsed.TotalSeconds,1))s，日志：$log）" -ForegroundColor Green
        Add-Result $Name 'PASS' $count $sw.Elapsed.TotalSeconds "EXIT=0"
    } else {
        Write-Host "[FAIL] ${Name} EXIT=$code（日志：$log，尾部：）" -ForegroundColor Red
        Get-Content $log -Tail 15
        Add-Result $Name 'FAIL' $count $sw.Elapsed.TotalSeconds "EXIT=$code"
    }
}

$mode = if ($Fast) { 'Fast（pre-commit 钩子子集）' } else { '全量快速套件' }
Write-Host "check_all —— 统一测试门禁（工单 36）模式：$mode" -ForegroundColor Cyan
Write-Host "仓库：$repoRoot    日志目录：$logDir"

# ---- 1. 格式审计（最快，先给信号）----
Invoke-Segment -Name 'format' -Kind 'py' `
    -Target (Join-Path $boardDir 'ui\tests\audit_format.py') `
    -CountPattern '扫描 (\d+) 文件' -CountSuffix '文件' -SkipIfMissing 'python'

# ---- 2. 宿主框架测试 + include/contract/buildcfg 审计 ----
Invoke-Segment -Name 'host' -Kind 'ps' `
    -Target (Join-Path $boardDir 'ui\tests\run_tests.ps1') -SkipIfMissing 'g++'

if (-not $Fast) {
    # ---- 3. 模拟器 core + render（CMake/Ninja，全量模式独有——钩子快子集剔除以保 <3 分钟）----
    $simTool = if (-not (Get-Command cmake -ErrorAction SilentlyContinue)) { 'cmake' }
               elseif (-not (Get-Command ninja -ErrorAction SilentlyContinue)) { 'ninja' } else { 'g++' }
    Invoke-Segment -Name 'sim' -Kind 'ps' `
        -Target (Join-Path $boardDir 'sim\tests\run_sim_tests.ps1') -SkipIfMissing $simTool

    # ---- 4. QR 矩阵离线验证（显式段；依赖 sim render 快照 + python 三方件）----
    $qrSnapshot = Join-Path $env:TEMP 'rlcd_sim_webcfg_snapshot.png'
    if (-not (Get-Command python -ErrorAction SilentlyContinue)) {
        Write-Host "[SKIP] qr：未探测到 python" -ForegroundColor Yellow
        Add-Result 'qr' 'SKIP' '' 0 'python 缺失'
    } elseif (-not (Test-Path $qrSnapshot)) {
        Write-Host "[SKIP] qr：sim render 快照不存在（$qrSnapshot；sim 段未跑或未过）" -ForegroundColor Yellow
        Add-Result 'qr' 'SKIP' '' 0 '快照缺失'
    } else {
        python -c "import qrcode, numpy, cv2" 2>$null
        if ($LASTEXITCODE -ne 0) {
            Write-Host "[SKIP] qr：python 依赖缺失（pip install qrcode numpy opencv-python-headless）" -ForegroundColor Yellow
            Add-Result 'qr' 'SKIP' '' 0 'python 依赖缺失'
        } else {
            Invoke-Segment -Name 'qr' -Kind 'py' `
                -Target (Join-Path $boardDir 'sim\tests\verify_qr.py') -CountPattern '\[PASS\]'
        }
    }
}

# ---- 5. 农历/节气引擎宿主测试 ----
Invoke-Segment -Name 'lunar' -Kind 'ps' `
    -Target (Join-Path $repoRoot 'test\host\lunar\build_and_run.ps1') -SkipIfMissing 'g++'

# ---- 6. 设备构建（可选；需要 IDF 环境，未探测到自动跳过+警告）----
if ($WithDeviceBuild) {
    if (-not (Get-Command idf.py -ErrorAction SilentlyContinue)) {
        Write-Host "[SKIP] device：未探测到 idf.py（先执行 . <IDF>\export.ps1，或用 scripts/setup_build.ps1 引导）" -ForegroundColor Yellow
        Add-Result 'device' 'SKIP' '' 0 'IDF 环境未加载'
    } else {
        Invoke-Segment -Name 'device' -Kind 'idf' -TargetArgs @('build') -CountPattern '($^)'
    }
}

# ---- 摘要 ----
$swTotal.Stop()
Write-Host "`n========== check_all 摘要（$mode，总耗时 $([math]::Round($swTotal.Elapsed.TotalSeconds,1))s）==========" -ForegroundColor Cyan
$results | Format-Table -AutoSize | Out-String -Width 200 | Write-Host
$failed = @($results | Where-Object { $_.状态 -eq 'FAIL' })
$skipped = @($results | Where-Object { $_.状态 -eq 'SKIP' })
if ($failed.Count -gt 0) {
    Write-Host "存在失败段：$($failed.段 -join ', ') —— 详见 %TEMP%\rlcd_check_all\ 对应日志" -ForegroundColor Red
    exit 1
}
$skipNote = if ($skipped.Count -gt 0) { "（跳过 $($skipped.Count) 段：$($skipped.段 -join ', ')）" } else { '' }
Write-Host "全部通过：$(@($results | Where-Object { $_.状态 -eq 'PASS' }).Count) 段$skipNote" -ForegroundColor Green
exit 0
