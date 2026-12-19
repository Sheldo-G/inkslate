# 原生窗口版模拟器构建（工单 03 副产物，开发迭代用）。
# 产物：sim/build/native/rlcd_sim_native.exe（SDL2 存在时优先，否则 Win32 GDI 兜底）
# 依赖：g++、cmake、ninja（WinLibs 在 PATH）。SDL2：解压官方 mingw zip 到 sim/third_party/ 即自动启用。
param(
    [string]$LvglSrc = '',
    [string]$FontsSrc = ''
)
$ErrorActionPreference = 'Stop'
$simDir = Split-Path -Parent $MyInvocation.MyCommand.Path

$cmakeArgs = @('-B', "$simDir/build/native", '-S', $simDir, '-G', 'Ninja',
               '-DCMAKE_BUILD_TYPE=Release',
               '-DCMAKE_C_COMPILER=gcc', '-DCMAKE_CXX_COMPILER=g++')
if ($LvglSrc)  { $cmakeArgs += "-DRLCD_LVGL_SRC=$LvglSrc" }
if ($FontsSrc) { $cmakeArgs += "-DRLCD_FONTS_SRC=$FontsSrc" }

cmake @cmakeArgs
if ($LASTEXITCODE -ne 0) { exit 1 }
cmake --build "$simDir/build/native" --target rlcd_sim_native
if ($LASTEXITCODE -ne 0) { exit 1 }

Write-Host @"

== 构建完成 ==
运行：& "$simDir\build\native\rlcd_sim_native.exe"
键位：→/B = BOOT，←/K = KEY（按住=长按，双击=两击），P = 导出 PNG，Esc = 退出
"@ -ForegroundColor Green
