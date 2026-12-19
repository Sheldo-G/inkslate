# WASM 浏览器模拟器一键构建（工单 03 主交付物）。
#
# 产物：sim/dist/（index.html + rlcd_sim.js + rlcd_sim.wasm，独立文件夹）
# 运行：双击 sim/dist/serve.bat（本地静态服务 + 自动开浏览器；file:// 直开见 README）
#
# 依赖：
# - Emscripten（emcc 在 PATH，或 emsdk 装在 -EmsdkRoot 指定目录，默认 D:\emsdk）
# - CMake + Ninja（在 PATH；WinLibs 自带）
# 参数：
# -LvglSrc / -FontsSrc：外部源覆盖（默认本仓库 managed_components → 主检出回退，见 CMakeLists.txt）
# -SingleFile：额外产出 dist/standalone/index.html（wasm 内嵌 base64，file:// 双击即开）
param(
    [string]$EmsdkRoot = 'D:\emsdk',
    [string]$LvglSrc = '',
    [string]$FontsSrc = '',
    [switch]$SingleFile
)
$ErrorActionPreference = 'Stop'
$simDir = Split-Path -Parent $MyInvocation.MyCommand.Path

# ---- 1. 定位 emcc ----
$emcc = Get-Command emcc -ErrorAction SilentlyContinue
if (-not $emcc) {
    $envScript = Join-Path $EmsdkRoot 'emsdk_env.ps1'
    if (Test-Path $envScript) {
        Write-Host "== 载入 emsdk 环境：$EmsdkRoot ==" -ForegroundColor Cyan
        & $envScript | Out-Null
    }
}
if (-not (Get-Command emcc -ErrorAction SilentlyContinue)) {
    Write-Host @"
未找到 emcc。安装（国内网络已验证可行）：
  git clone --depth 1 https://github.com/emscripten-core/emsdk.git D:\emsdk
  & D:\emsdk\emsdk.bat install latest
  & D:\emsdk\emsdk.bat activate latest
（二进制经 storage.googleapis.com 分发；若被墙需代理后重试）
"@ -ForegroundColor Red
    exit 1
}
Write-Host "== emcc: $((emcc -v | Select-Object -First 1)) ==" -ForegroundColor Cyan

$cmakeArgs = @('-B', "$simDir/build/wasm", '-S', $simDir, '-G', 'Ninja',
               '-DCMAKE_BUILD_TYPE=Release')
if ($LvglSrc)  { $cmakeArgs += "-DRLCD_LVGL_SRC=$LvglSrc" }
if ($FontsSrc) { $cmakeArgs += "-DRLCD_FONTS_SRC=$FontsSrc" }

Write-Host "== emcmake configure ==" -ForegroundColor Cyan
cmd /c "emcmake cmake $($cmakeArgs -join ' ')"
if ($LASTEXITCODE -ne 0) { exit 1 }

Write-Host "== 构建 rlcd_sim_wasm ==" -ForegroundColor Cyan
cmake --build "$simDir/build/wasm" --target rlcd_sim_wasm
if ($LASTEXITCODE -ne 0) { exit 1 }

# ---- 2. 组装独立 dist 文件夹 ----
$dist = Join-Path $simDir 'dist'
New-Item -ItemType Directory -Force -Path $dist | Out-Null
Copy-Item "$simDir/build/wasm/rlcd_sim.js" $dist -Force
Copy-Item "$simDir/build/wasm/rlcd_sim.wasm" $dist -Force
Copy-Item "$simDir/wasm/web/index.html" $dist -Force
Copy-Item "$simDir/serve.bat" $dist -Force -ErrorAction SilentlyContinue

if ($SingleFile) {
    Write-Host "== 构建 standalone（SINGLE_FILE，file:// 双击即开） ==" -ForegroundColor Cyan
    $sfArgs = @('-B', "$simDir/build/wasm-single", '-S', $simDir, '-G', 'Ninja',
                '-DCMAKE_BUILD_TYPE=Release', '-DRLCD_SIM_SINGLE_FILE=ON')
    if ($LvglSrc)  { $sfArgs += "-DRLCD_LVGL_SRC=$LvglSrc" }
    if ($FontsSrc) { $sfArgs += "-DRLCD_FONTS_SRC=$FontsSrc" }
    cmd /c "emcmake cmake $($sfArgs -join ' ')"
    if ($LASTEXITCODE -eq 0) {
        cmake --build "$simDir/build/wasm-single" --target rlcd_sim_wasm
        if ($LASTEXITCODE -eq 0) {
            $sf = Join-Path $dist 'standalone'
            New-Item -ItemType Directory -Force -Path $sf | Out-Null
            Copy-Item "$simDir/build/wasm-single/rlcd_sim.js" $sf -Force
            Copy-Item "$simDir/wasm/web/index.html" $sf -Force
        }
    }
}

Write-Host @"

== 构建完成 ==
产物目录：$dist
运行方式：
  1) 双击 $dist\serve.bat（本地静态服务，自动开浏览器，推荐）
  2) 或任意静态服务：python -m http.server -d $dist 8080 → http://localhost:8080
  3) file:// 双击 index.html 需 standalone 版（build_wasm.ps1 -SingleFile）
"@ -ForegroundColor Green
