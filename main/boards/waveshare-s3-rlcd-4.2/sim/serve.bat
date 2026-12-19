@echo off
rem RLCD 模拟器本地静态服务（dist 文件夹自带副本）
cd /d "%~dp0"
start "" http://localhost:8123/index.html
where python >nul 2>nul && (python -m http.server 8123 & goto :eof)
where py >nul 2>nul && (py -m http.server 8123 & goto :eof)
echo 未找到 python，无法启动静态服务。file:// 直开请双击仓库内已入库的 standalone\index.html（重建：build_wasm.ps1 -SingleFile）。
pause
