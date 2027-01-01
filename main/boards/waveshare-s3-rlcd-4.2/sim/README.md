# RLCD 浏览器模拟器（工单 03）

与真机**同一份 UI 源码**（`ui/framework` + `ui/apps`）+ 同一份 LVGL 9.4 源码，编译到
浏览器 WASM 的 400×300 黑白模拟器；副产物为 Windows 原生窗口版（Win32 GDI / SDL2）。
此后所有 UI 工单的视觉验收在这里完成，不依赖烧录。

> 分层约定见 `../README.md`（页面框架）。本目录（`sim/`）**不进 idf.py 构建**，
> 也不依赖任何 ESP-IDF 头（include 审计的同源约束：sim 只 include ui/framework + lvgl.h + 标准库）。

---

## 1. 目录结构

```
sim/
├── CMakeLists.txt        # 三目标：rlcd_sim_wasm（Emscripten）/ rlcd_sim_native（MinGW）/ rlcd_sim_tests
├── lv_conf.h             # 模拟器 LVGL 配置（与设备 sdkconfig 的逐项对齐清单在文件头注释）
├── build_wasm.ps1        # 一键 WASM 构建 → dist/
├── build_native.ps1      # 一键原生窗口构建
├── serve.bat             # dist 本地静态服务 + 自动开浏览器
├── core/                 # 模拟器核心（WASM / 原生 / 测试三方共用，硬件无关）
│   ├── sim_app.h/.cc         # 宿主壳：LVGL 显示 + 1-bit 阈值 flush + executor 命令队列 + 1Hz 重绘
│   ├── mock_services.h/.cc   # 服务 Mock 绑定（Settings/Clock/Battery/Weather/Calendar/Audio/Chat/System + Pomodoro 倒计时引擎[工单 13] + Pics 图片列表[工单 17]；Chat 含脚本化演示对话）
│   ├── pic_fixtures.h/.cc    # 图片浏览内置 JPEG fixture C 数组（工单 17，生成脚本产物勿手改）
│   ├── pic_decoder.h/.cc     # TJpgDec 解码封装（工单 17；LVGL 树内 src/libs/tjpgd，需 LV_USE_TJPGD=1）
│   └── png_writer.h/.cc      # 零依赖 PNG 编码器（原生版"导出 PNG"用；WASM 走 canvas.toBlob）
│   # 按键状态机已移入 ../ui/framework/key_state_machine.*（工单 04：设备与模拟器同源）
├── fixtures/             # fixture 源 JPEG（工单 17；人检/重新生成用，运行时不读取）
├── wasm/
│   ├── main_wasm.cc      # Emscripten 入口 + JS 桥（按键/注入/导航）
│   └── web/index.html    # 浏览器壳：canvas、键位、PNG 导出、数据注入面板
├── native/
│   ├── main_win32.cc     # Win32 GDI 窗口（零依赖兜底，默认）
│   └── main_sdl.cc       # SDL2 窗口（third_party/SDL2-* 存在时自动启用）
├── tests/
│   ├── test_sim_core.cc   # 纯逻辑断言（按键状态机[framework 同源] / Mock / PNG），g++ 秒级
│   ├── test_sim_render.cc # 渲染快照断言（LVGL + hello/listdemo/menu/settings/chat/pomodoro/calendar/dayview/worldclock/webcfg 页 + 阈值管线），CMake 原生构建
│   └── run_sim_tests.ps1  # 一键跑上面两阶段
├── third_party/          # SDL2 开发库解压处（gitignored，见 §6）
├── build/                # CMake 构建目录（gitignored）
└── dist/                 # WASM 产物（工单 31：standalone/ 单文件版已提交入库，
                          #   双击即开；多文件版 index.html+js+wasm 仍 gitignored，本地重建）
```

> **走查/演示免构建入口（工单 31）**：直接双击仓库内
> `sim/dist/standalone/index.html`（wasm base64 内嵌，file:// 可用）。
> 注意 `sim/wasm/web/index.html` 是**源码模板**（构建时才与 js/wasm 组装进
> dist/），单独双击必黑屏——P1 走查 D 组误报的根因。

外部源参数化（默认取仓库根 `managed_components/`，只读引用；全新 worktree/克隆未跑过
`idf.py reconfigure|build` 时该目录不存在——先跑 `pwsh -File scripts/setup_build.ps1`，或显式指定）：
`-DRLCD_LVGL_SRC=<lvgl__lvgl 路径>`、`-DRLCD_FONTS_SRC=<78__xiaozhi-fonts 路径>`
（两个 ps1 脚本均有 `-LvglSrc/-FontsSrc` 参数；源缺失时 CMake FATAL_ERROR 会给出指引）。

---

## 2. 工具链安装（国内网络实测记录，2026-12）

| 工具 | 用途 | 安装 |
|---|---|---|
| Emscripten | WASM 构建（主交付物） | `git clone --depth 1 https://github.com/emscripten-core/emsdk.git D:\emsdk` → `& D:\emsdk\emsdk.bat install latest` → `activate latest`。**二进制只从 storage.googleapis.com 分发**（无官方国内镜像；实测单连接 ~120-150KB/s，主包 ~675MB 约 1 小时+，`downloads/` 内断点续传可重跑 install）。**提速技巧**：GCS 支持 Range，8 路并行 `curl -r` 分片后按序 `copy /b` 拼成 `downloads/<hash>-wasm-binaries.zip`（文件名带 hash 前缀，emsdk 按名复用缓存），实测 ~10 分钟完成。华为云"emscripten 镜像"是门户假页面（全返回 HTML），勿用 |
| MinGW g++ / cmake / ninja | 原生构建 + 测试 | 已在 PATH（WinLibs winget 包自带三者） |
| SDL2（可选） | 原生窗口副产物 | 官方 mingw zip：github release / libsdl.org 直连均被重置；**实测可用源：清华 MSYS2 镜像** `https://mirrors.tuna.tsinghua.edu.cn/msys2/mingw/mingw64/mingw-w64-x86_64-SDL2-2.32.8-1-any.pkg.tar.zst`（1.5MB，`tar -xf` 到 `third_party/sdl2-msys2/` 即被 CMake 自动识别）。装不上也不阻塞：CMake 自动回退 Win32 GDI 窗口（同一份 sim/core，仅窗口后端不同） |

---

## 3. 构建 / 运行

### WASM 浏览器版（主交付物）

```powershell
pwsh -File main/boards/waveshare-s3-rlcd-4.2/sim/build_wasm.ps1          # → sim/dist/
pwsh -File main/boards/waveshare-s3-rlcd-4.2/sim/build_wasm.ps1 -SingleFile  # 额外产出 dist/standalone/（file:// 双击即开）
```

运行（四选一）：
0. **免构建（推荐走查用）**：双击仓库内已入库的 `sim/dist/standalone/index.html`（工单 31）；
1. **双击 `sim/dist/serve.bat`**——起本地静态服务（:8123）并自动开浏览器（需先本地构建多文件版）；
2. 任意静态服务：`python -m http.server -d sim/dist 8080` → `http://localhost:8080`；
3. **file:// 直开本地构建产物**：Chrome/Edge 禁止 file:// 下 fetch wasm，需用 `-SingleFile`
   重建的 `dist/standalone/index.html`（wasm base64 内嵌）；Firefox 可直接双击 `dist/index.html`。

### 原生窗口版（开发迭代副产物）

```powershell
pwsh -File main/boards/waveshare-s3-rlcd-4.2/sim/build_native.ps1
& main/boards/waveshare-s3-rlcd-4.2/sim/build/native/rlcd_sim_native.exe
```

### 测试

```powershell
pwsh -File main/boards/waveshare-s3-rlcd-4.2/sim/tests/run_sim_tests.ps1   # 模拟器三阶段
pwsh -File main/boards/waveshare-s3-rlcd-4.2/ui/tests/run_tests.ps1        # 框架测试 + include/contract/构建配置审计
```

### 截图集导出（工单 18）

```powershell
cd main/boards/waveshare-s3-rlcd-4.2/sim
cmake --build build/native --target rlcd_sim_shots
.\build\native\rlcd_sim_shots.exe <输出目录>     # 32 张 400×300 PNG
```

`sim/tools/screenshot_dump.cc`：脚本化走查全部 15 个注册页 + 关键状态（主页两态 / 删除节奏
闪烁反白半周期截帧 / 天气极值 / 月历 imminent 反白 / 日视图时间线常规+滚动 /
音乐本地+推流双模式 / 录音
电平条 / QR 页 / 按键反馈瞬时态：长按词牌与双击脉冲定格），Mock 注入与渲染测试同源；时区固定 CST-8 保证月历确定性。
设计基线入库于仓库 `docs/screenshots/`（重新生成后勿手改）。

阶段 2 顺带把当前帧写到 `%TEMP%\rlcd_sim_hello_snapshot.png`（人工走查可视化产物）。
阶段 3（工单 31，可选）：`tests/verify_qr.py` 对阶段 2 写出的
`%TEMP%\rlcd_sim_webcfg_snapshot.png` 做 QR 离线验证——python-qrcode 独立基准
逐模块比对（复刻 lv_qrcode 的版本选择 + boostEcl ECC 提升）+ 静区 ≥4 模块
（ISO 18004）+ OpenCV QRCodeDetector 解码还原 QR 内容；依赖缺失时跳过不阻塞
（启用：`pip install qrcode numpy opencv-python-headless`）。
**工单 60 起版本无关化**：QR 内容 = 带会话 token 的扫码串（`?t=<12 hex>` → v3），
版本/模块尺寸由内容长度推导（不再硬编码 v2），并新增形态下限断言（模块 ≥4px、
版本 ≤3、静区模块数）；QR 内容改读阶段 2 写出的 sidecar
`%TEMP%\rlcd_sim_webcfg_url.txt`（消除"脚本默认串 vs 测试注入串"的口径漂移，
`--url` 仍可覆盖）。

---

## 4. 键盘映射表

| 物理键 | 键盘（WASM & 原生一致） | 屏幕按钮（WASM） | 短按（松手判定） | 长按 | 双击（400ms 窗口） |
|---|---|---|---|---|---|
| BOOT (GPIO0) | `→` 或 `B` | BOOT 按钮 | 下一项/右移（菜单：下一条目；hello：计数+1） | **按住 550ms**（2026-12-19 用户调优两轮终值，原 800ms）：回主菜单（全局兜底，工单 30：直达 menu 并清返回栈；菜单页上无操作） | 开始/停止 AI 对话 |
| KEY (GPIO18) | `←` 或 `K` | KEY 按钮 | 上一项/左移（菜单：上一条目；hello：计数-1） | **按住 550ms**（原 700ms）：确定/选择（菜单：进入选中 App；置灰槽位被拒并提示） | 预留不绑定 |

**主菜单页（工单 05 门面 + 工单 35 视觉重做）**：滑动排布默认——水平条目卡片
（黑块内**上图标下文字**，选中卡反白=黑图标），BOOT/KEY 短按移动时播弹簧缓动
动画（过冲回弹，hookby 同款手感）；未实现 App 槽位为棋盘抖动置灰卡（可选中、
KEY 长按进入被拒 + 底部提示）。**顶部常驻状态栏**横贯三区（时间+日期 / SHTC3
温湿度 / WiFi 图标+电量%，全栏无中文；面板"状态栏"区可注入温湿度与 WiFi 态，
`_sim_set_env` / `_sim_set_wifi`）；卡片下缘**圆点进度条**（当前项=胶囊，跟随
弹簧动画实时移动；网格排布隐藏）；底部 5×7 单像素笔画英文提示行贴底。
面板"菜单排布：滑动/网格"按钮切换第二排布（网格=4×3 **仅小图标无文字**；
写 SettingsStore + PostTask，与真机串口 `menuview slide|grid` 同一路径，
NVS ns/key = `ui/menu_layout`）。真机 boot 默认同为框架主菜单（工单 14 contract：
legacy 天气站已拆除）；模拟器与真机同款门面策略：退出框架时自动回主菜单。

- 长按 = 按住不放（浏览器按键自动重复已被过滤，由 C++ 状态机计时，与真机语义一致）；
- 短按在**松手后 400ms（双击窗口）期满**才派发——与真机 iot_button 行为一致；
- `P` = 导出当前屏幕 PNG（浏览器下载 `rlcd-screen-<时间戳>.png`；原生版写 exe 工作目录）；`Esc` = 退出（原生）。

## 4b. 触摸映射（工单 63：模拟 B/C 板 CST836U 触摸）

直接在屏幕画布上操作（WASM 画布指针事件 / 原生版鼠标左键；两端同映射）：

| 鼠标动作 | 触摸手势 | 键语义（与真机触摸路径同源） |
|---|---|---|
| 点击 | tap | KEY 短按（松手判定 + 400ms 窗，与键盘 `←`/`K` 全同形） |
| 按住 ≥550ms | 按住 | KEY 长按（词牌同源——状态机阈值 Tick 即发） |
| 快速连点 | 双 tap | KEY 双击（第二击按下即发） |
| 水平拖拽向左 | 左滑（≥40px，≤500ms，\|dx\|≥2\|dy\|） | BOOT 短按**语义直发**（下一项；不经状态机——连续滑动永不并入 BOOT 双击） |
| 水平拖拽向右 | 右滑 | KEY 短按**语义直发**（上一项） |
| 竖直拖拽 / 慢拖 | 竖滑/慢拖 | v1 不映射（竖滑回退 tap；慢拖归 hold） |

手势判定与分发 = `../ui/framework/touch_gesture_model.*` **单一实现**——真机
（`ui/host/touch_input.cc` 轮询 CST836U）、模拟器（`SimApp::TouchSample`）、
宿主断言（test_framework §32 误触矩阵）三端同源零 fork；WASM 前端仅做
「client 坐标 → 400×300 仿真坐标」折算，零手势逻辑（`sim_touch` JS 桥）。
注入断言 = sim render §24 触摸走查（tap/滑动/长按进入/双击/双击窗内起滑
误触端到端）；键盘路径零变化（既有基线 32 张 + 3406 断言 ±0 钉死）。

按键状态机（`../ui/framework/key_state_machine.cc`）是**独立可测的纯逻辑**，
工单 04 起**真机 ui_host 与模拟器共享这同一份实现**（同一 spec 语义：松手判定、
双键统一 550ms（2026-12-19 用户调优两轮终值，原 800/700）、双击窗口、三连击=双击+短按），
边界用例见 `tests/test_sim_core.cc`。

**listdemo 列表演示页（工单 04 删除节奏验收载体）**：导航面板"列表演示页"按钮
（或 `navigateTo('listdemo')`）进入。键位：BOOT 短按=下一项、KEY 短按=上一项、
**KEY 长按=进待删（选中行闪烁）→ 再长按 KEY=真删**、BOOT 短按=取消待删、
4 秒无操作自动取消；BOOT 长按=回主菜单（全局兜底，工单 30）、BOOT 双击=ToggleChat
（全局兜底，`sim_debug_audio_toggles()` 可观测计数）。

**AI 对话页（工单 06）**：导航面板"AI 对话页"按钮（或 `navigateTo('chat')`）进入，
也可在**任意框架页面 BOOT 双击**——MockAudio 联动 MockChatFeed 启动 9 秒脚本化
演示对话（连接→聆听→ASR→思考→TTS 两句→待机），`ChatFlowPolicy` 在下个 1Hz
redraw tick 自动跳对话页、结束宽限后自动回退（与真机同一份策略源码）。页内键位：
BOOT 短按=上翻转录、KEY 短按=下翻（翻到底恢复贴底跟随）；BOOT 长按=回主菜单
（全局兜底，工单 30）、BOOT 双击=打断播报（全局兜底）。大表情 = xiaozhi twemoji 32px C 数组 ×3 放大。

**番茄钟页（工单 13）**：导航面板"番茄钟页"按钮（或 `navigateTo('pomodoro')`）进入；
面板"番茄钟"区可启动/暂停/停止（与真机 `self.pomodoro.*` 工具驱动同一 Mock 源）、
切换 SD 卡可用性（降级提示走查）。键位：空闲态 BOOT 短按=分钟档循环（15/25/45/60，
持久化 `pomodoro/minutes`）、KEY 短按=白噪音开关（`pomodoro/noise`）、KEY 长按=启动；
运行/暂停态 BOOT 短按=暂停/恢复、KEY 长按=停止；BOOT 长按/双击=全局兜底。
**模拟时间加速**：面板倍率按钮（×1/×10/×60，`Module._sim_time_scale(60)`）——
25 分钟倒计时 25 秒走完，自然结束触发"时间到"横幅（8 秒自动消除）+ 进度条满格，
全流程浏览器可走查；按键长按/双击窗口同倍率缩放（时序语义不变）。

**音乐页（工单 15，双源）**：导航面板"音乐页"按钮（或 `navigateTo('music')`）进入；
面板"音乐"区可启动 AI 推流演示（`_sim_music_stream_demo`，40s 歌词脚本，=语音"放首歌"）、
打断推流、本地播放/暂停/下一曲/停止、切换 SD 卡可用性（无卡空态走查）、让路注入
（`_sim_music_yield`，模拟对话开始/结束的自动暂停恢复）。三视图：① 本地列表
（BOOT/KEY 短按导航、KEY 双击=播放选中曲、KEY 长按=删除节奏）；② 本地播放
（BOOT 短按=暂停/恢复、KEY 短按=下一曲、KEY 双击=模式循环 once/next/loop、
KEY 长按=回列表且播放继续）；③ 推流歌词（当前句反白条、进度条、KEY 长按=切本地列表
且推流继续）。推流自然结束自动退页（对位真机 SwitchToWeatherPage）。本地播放走时
由 MockClock 驱动（拨钟/加速即前进），与真机 MusicPlayer 共用 MusicEngine 状态机。

**settings 设置页（工单 07）**：导航面板"设置页"按钮（或 `navigateTo('settings')`）
进入。10 个条目（音量/对比度/菜单排布/时区/小时制/WiFi/SD 卡/系统信息/版本信息/
Web 配置动作），7 行滚动窗口。键位：列表态 BOOT 短按=下一项 / KEY 短按=上一项 /
KEY 长按=进入 / BOOT 长按=回主菜单（全局兜底，工单 30）；编辑态 BOOT 短按=减 / KEY 短按=加
（选项循环）/ KEY 长按=确认（MockSettings 持久化 + `MockSystem::ApplySetting`
即时生效，menu_layout 确认后主菜单排布同步切换）/ BOOT 长按=取消；信息视图
KEY 长按或 BOOT 长按=返回。动作条目（WiFi/SD）确认后 `MockSystem` 计数可断言，
SD 失败文案可经 `app.mocks().system.SetSdRemountFails(true)` 注入（原生/宿主测试）。
标题栏时钟随 时区/小时制 设置即时变化（MockClock 墙钟）。`textcfg` 条目（工单 08
起为动作"打开Web配置"）确认后经 `MockWebConfig::Open` + 跳转 webcfg 页。

**webcfg Web 配置页（工单 08；工单 60 加固）**：导航面板"Web 配置页"按钮（或
`navigateTo('webcfg')`）进入；HTTP 服务本体不进模拟器——`MockWebConfig` 以占位
URL（`http://192.0.2.1/`，可 `SetUrl` 注入）+ **确定性会话 token**
（`kMockToken="0a1b2c3d4e5f"`，可 `SetToken` 注入；真机每次 Start 随机）渲染
URL + lv_qrcode 二维码（sim 的 lv_conf.h 与设备 sdkconfig 同开 `LV_USE_QRCODE`），
脚注明示"仅真机"。**屏显 URL 文本行 = 裸地址，QR 编码 = 扫码串**（裸地址 +
`?t=<token>`，即 `GetScanUrl()`；Mock 与生产公式同源由 §12 断言）。KEY 长按=
开/关服务（`MockWebConfig` 开/关计数可断言），BOOT 长按=回主菜单（全局兜底，工单 30）。
渲染快照断言见 `test_sim_render.cc` §12（静区全白/定位图案中心/黑白模块并存/
URL 与状态行白字/开关联动 + §12.2b **形态断言**：换 token 重渲染 → 几何恒定、
模块图案指纹改变、同 token 指纹复现）。QR 几何契约（工单 31 建立，工单 60 复核）：
白底框 165px、画布 125px；裸地址 ≤23B → v2 25 模块 × 5px、静区环 20px = 4 模块；
**带 token 的扫码串 ≤38B → v3 29 模块 × 4px + 画布居中余量 4px → 静区 24px = 6 模块**
（均 ≥ ISO 18004 的 4；token 取 12 hex 就是为守住 v3/4px，见 `webcfg_model.h`）。
矩阵正确性离线验证 = `tests/verify_qr.py`（§3 阶段 3，版本无关化），形态包络宿主断言 =
`WebConfigModel::QrGeometryFor`，设备侧开关持久化载体见 `ui/tests/audit_build_config.py`。
**23 号基线口径**：真机 token 随机 → 真机 QR 字节不可复现，故 `23_webcfg_qr.png`
用 Mock 的确定性 token 保持**字节基线**可复现（工单 60 一次性重抓 v2→v3），
"每次不同"维度由上述形态断言覆盖；计数仍 32 张。

**图片浏览页（工单 17）**：导航面板"图片浏览页"按钮（或 `navigateTo('pics')`）
进入。**单页双视图**：列表视图（5 个内置 fixture：big/broken/lines/photo/tiny
升序）键位 BOOT 短按=下一项 / KEY 短按=上一项 / **KEY 双击=打开查看** /
KEY 长按×2=删除节奏（真删 fixture，面板"恢复内置 fixture"复位）/ BOOT 长按=
回主菜单（全局兜底）。查看视图键位 BOOT 短按=下一张 / KEY 短按=上一张 /
KEY 长按=适配(contain)/填充(cover)切换 / KEY 双击=抖动模式循环（自动→Floyd→
Bayer；photo 自动=Floyd、lines 自动=Bayer）/ BOOT 长按=回列表（本页消费）。
broken.jpg = 损坏文件错误态走查；面板"SD 卡在位"取消勾选 = 无卡降级文案。
渲染快照断言见 `tests/test_sim_render.cc` §16（含**同图同参数两次渲染逐字节
一致**的抖动稳定性断言：缓存命中与驱逐重解码两条路径）。

---

## 5. 模拟数据注入

三层入口，落到**同一个** `MockServices`（页面代码零改动）：

1. **浏览器面板**（index.html 右侧）：电池、时钟（可拨到任意日期测跨日/跨年）、天气实况
   （含边界样例：湿度 100%、UV=-1 无数据）、日程（留空时间=全天条目）、导航跳转；
2. **JS API**（浏览器 console）：
   ```js
   Module._sim_set_battery(7, 1);                       // 电量 7%，充电中
   Module._sim_set_env(24.5, 60);                       // 状态栏温湿度（工单 35）
   Module._sim_set_wifi(0);                             // 状态栏 WiFi 未连接图标（工单 35）
   Module._sim_set_unix_time(1893456000);               // 墙钟拨到 2030-01-01
   Module._sim_set_unix_time(-1);                       // 恢复跟随本机时钟
   Module.ccall('sim_set_weather_fetched', null, ['number', 'string'],
     [Date.now()/1000 - 3600, '']);                     // 天气更新时间戳（工单 40）
   Module.ccall('sim_add_event', null,
     ['number','number','number','number','number','string'],
     [2026,12,25,9,30,'圣诞节']);                        // 假日程
   navigateTo('hello');                                 // 走 UiRouter 同一投递入口
   Module._sim_pomodoro_start(25, 1);                   // 启动番茄钟（=语音 start，自动跳页）
   Module._sim_time_scale(60);                          // 模拟时间 ×60（长倒计时快速走查）
   Module._sim_pomodoro_sd(0);                          // 拔掉 SD 卡（白噪音降级提示）
    Module._sim_pics_sd(0);                              // 图片浏览：拔 SD 卡（无卡降级走查，工单 17）
    Module._sim_pics_reset();                            // 图片浏览：恢复内置 fixture（删除走查后复位）
   Module._sim_chat_demo();                             // 脚本化演示对话（9s）
   Module._sim_chat_abort();                            // 打断演示对话
   Module._sim_chat_set_state(2);                       // 0待机1连接2聆听3思考4播报
   Module.ccall('sim_chat_set_emotion', null, ['string'], ['happy']);
   Module.ccall('sim_chat_push_message', null, ['string','string'],
     ['assistant','上海今天多云，12℃。']);                // 注入一条转录
   Module._sim_chat_clear();                            // 清空转录
   navigateTo('chat');                                  // 走 UiRouter 同一投递入口
    Module._sim_music_stream_demo();                     // AI 推流演示（=语音"放首歌"，自动跳音乐页）
    Module._sim_music_play(0);                           // 本地播放第 1 首（自动跳音乐页）
    Module._sim_music_sd(0);                             // 拔掉 SD 卡（音乐页空态降级）
    Module._sim_music_yield(1);                          // 对话让路中（本地播放自动暂停）
   ```
3. **C++ API**（原生版/宿主测试）：`app.mocks().weather.SetNow(...)`、
   `app.mocks().calendar.Add(...)`、`app.mocks().clock.SetUnixSeconds(...)` 等，
   接口契约见 `core/mock_services.h` 与 `ui/framework/services.h`。

默认假数据（开箱即有）：天气=上海多云 12℃/体感 4℃/湿度 100%/UV 无数据 + 3 日预报
（含 -30℃ 极寒样例）；日程=今天定时 + 今天全天（节气）+ 未来一条；电池 88% 未充电；
时钟=宿主真实墙钟；音频=no-op + 调用计数（`MockAudio::toggle_count` 可断言）；
系统=假快照（CPU 240MHz / SRAM 120/320KB / PSRAM 7000/8192KB / 电池 88% /
WiFi 已连接 / 固件 2.2.2-sim，工单 07）+ 动作计数（`MockSystem::apply_count` /
`sd_remount_count` / `wifi_reconfig_count` / `wifi_disconnect_count` 可断言，
`SetSdRemountFails(true)` 注入 SD 失败态）。

---

## 6. 与真机渲染一致性（对齐义务）

- **1-bit 阈值管线逐像素复刻**：LVGL RGB565 partial render → flush 时
  `(*buffer < 0x7FFF) ? 黑 : 白`（真机 `custom_lcd_display.cc` `Lvgl_flush_cb` 同一常量；
  纯阈值无抖动）→ 400×300 帧缓冲。`tests/test_sim_render.cc` 断言帧缓冲只含 0/255 两值。
- **lv_conf.h 对齐清单**：`lv_conf.h` 文件头有逐项对照表（81 项 sdkconfig 基线）。
  关键差异敏感项：`LV_COLOR_DEPTH 16`、`LV_COLOR_MIX_ROUND_OFS 128`（抗锯齿→阈值边界）、
  `LV_FONT_FMT_TXT_LARGE 1`（大 CJK 字体）、widget/主题逐项一致。
  **改设备 sdkconfig 的 CONFIG_LV_* 必须同步改这里**，否则模拟器与真机渲染漂移。
- 字体同源：`assets/fonts/font_uni16_global.c` + 预生成变体（仓库内；47 R3 B6 起
  PuHui 清零）+ `78__xiaozhi-fonts/src/emoji/*_32.c`（managed_components，mock 契约）。
- SDL2 开发库（如启用）解压到 `third_party/SDL2-<ver>/`（含 `x86_64-w64-mingw32/`），
  CMake 自动探测；gitignored。

已知差异 / 限制：
- **浏览器显示区按设备像素整数倍呈现**（工单 35 round3）：canvas backing =
  400×300 × dev（dev = round(2·dpr)，窄视口降档），CSS = backing/dpr，合成层 1:1
  零重采样。背景：非整数总缩放（如 dpr 1.25 × CSS 2× = 2.5×）下最近邻重采样会让
  1px 笔画行（提示行字形底行）在浏览器合成层丢像素——帧缓冲完整而目视缺损；
- 真机 `RlcdDriver::InitLandscapeLUT` 的屏幕像素交织排布**未复刻**（视觉验收不需要，
  逐像素级保真时可移植该纯整数 LUT，见探索笔记 05 §1）
- JPEG 解码器两端不同源（工单 17，有意差异）：真机 = esp_new_jpeg（SIMD + 8 倍数
  scale 降采样）；模拟器 = LVGL 树内 ChaN TJpgDec（`LV_USE_TJPGD=1` 模拟器专用，
  全尺寸解码）。缩放/分类/抖动纯管线（`ui/apps/pics_model.*`）两端同一份源码，
  1-bit 量化后解码器亚像素差异不可见；；
- emoji（twemoji）通道（工单 06 已接）：对话页大表情用 xiaozhi-fonts 编译期
  C 数组 `src/emoji/emoji_*_32.c`（sim CMake glob 编入；真机走 assets 分区
  mmap 的 theme emoji_collection，同源 twemoji 图像）；
- WASM Mock Settings 为纯内存（刷新页面即复位）；
- 真机与模拟器共用 `ui/framework/key_state_machine.cc`（工单 04 已同源化）：
  真机 Tick 由按需 esp_timer(10ms) 驱动，模拟器由 Step 驱动；语义完全一致。

---

## 7. 架构契约（与工单 02 交接一致）

- **executor = 主循环命令队列**：`UiRouter` 投递侧压入 `SimApp::queue_`，`Step()` 内
  drain——绝不内联执行（`OnKey` 内导航不重入），与真机 `Application::Schedule` 语义对位；
- **单线程泵**：`Step(wall_ms)` 由 RAF（WASM）/消息循环定时器（Win32）/测试循环驱动；
  时钟推进 → 按键 Tick → drain → `lv_timer_handler` → 1Hz `PostRedraw`（对位真机 DataUpdateTask）；
- **锁模型**：模拟器天然无竞争，直接调 `Execute*`；页面代码依旧绝不自锁（真机死锁前科，见 ui/README §2.2）；
- LVGL tick 经 `lv_tick_set_cb` 绑定仿真时钟（`SimApp::sim_ms_`），动画/定时器与测试完全确定。
