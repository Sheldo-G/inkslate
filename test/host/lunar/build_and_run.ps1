# 宿主端编译并运行农历/节气引擎断言测试（Windows + MinGW g++）。
# 工单 45：新增太阳位置子模块断言（solar_position_test.cc，同 lunar 模块纯增量）。
# 用法: pwsh -File build_and_run.ps1
$ErrorActionPreference = 'Stop'
$root = Resolve-Path (Join-Path $PSScriptRoot '..\..\..')
$outDir = Join-Path $PSScriptRoot 'build'
New-Item -ItemType Directory -Force -Path $outDir | Out-Null
$exe = Join-Path $outDir 'lunar_calendar_test.exe'
$solarExe = Join-Path $outDir 'solar_position_test.exe'

& g++ -std=gnu++2b -Wall -Wextra -O2 `
    -I (Join-Path $root 'main') `
    (Join-Path $PSScriptRoot 'lunar_calendar_test.cc') `
    (Join-Path $root 'main\lunar\lunar_calendar.cc') `
    -o $exe
if ($LASTEXITCODE -ne 0) { throw "compile failed: $LASTEXITCODE" }

& g++ -std=gnu++2b -Wall -Wextra -O2 `
    -I (Join-Path $root 'main') `
    (Join-Path $PSScriptRoot 'solar_position_test.cc') `
    (Join-Path $root 'main\lunar\solar_position.cc') `
    (Join-Path $root 'main\lunar\lunar_calendar.cc') `
    -o $solarExe
if ($LASTEXITCODE -ne 0) { throw "compile failed (solar): $LASTEXITCODE" }

[Console]::OutputEncoding = [System.Text.Encoding]::UTF8
& $exe
$lunarExit = $LASTEXITCODE
& $solarExe
$solarExit = $LASTEXITCODE
if ($lunarExit -ne 0 -or $solarExit -ne 0) { exit 1 }
exit 0
