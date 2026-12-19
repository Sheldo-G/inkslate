# 宿主端框架测试（ui/tests）

硬件无关层是纯逻辑，用 MinGW g++ 在 PC 上直接编译断言测试——**不烧录、不进任何固件目标**。
设备侧以"编译通过 + 串口日志 + 真机显示"验证（见 `ui/README.md` 第 5 节）。

## 运行

```powershell
pwsh -File main/boards/waveshare-s3-rlcd-4.2/ui/tests/run_tests.ps1
```

= 编译 `framework/page_registry.cc` + `framework/ui_router.cc` + `framework/delete_rhythm.cc` +
`apps/menu_model.cc` + `apps/pomodoro_model.cc` + `test_framework.cc` 跑断言，
再跑 `audit_includes.py` 审计。依赖：`g++`（MinGW，在 PATH）、`python`。

手动编译（等价）：
```powershell
g++ -std=c++17 -Wall -Wextra -Werror -I <板级目录> `
    <板级目录>/ui/framework/page_registry.cc `
    <板级目录>/ui/framework/ui_router.cc `
    <板级目录>/ui/tests/test_framework.cc -o test.exe
./test.exe
```
`<板级目录>` = `main/boards/waveshare-s3-rlcd-4.2`（`-I` 它，`#include "ui/framework/..."` 才可解析）。

## 测试接缝（只断言外部行为，不断言内部实现）

| # | 接缝 | 覆盖 | 抓什么 |
|---|---|---|---|
| 1 | `PageRegistry` | 注册/查找/去重/空指针/顺序/越界 | 注册表契约破坏 |
| 2 | `UiRouter` 生命周期 | Build 一次 / Enter-Leave 配对 / 切换 / 幂等 / 未 SetParent 拒绝 | 激活状态机 |
| 3 | 返回栈 | LIFO / 退栈不压栈 / 无历史退出框架 / 深度封顶丢最老 | 导航栈正确性 |
| 4 | on_current_changed | 激活→非空、退出→nullptr、幂等不重复通知 | 宿主壳切 legacy 页可见性的依据 |
| 5 | 投递/执行分离 | Post 后 drain 前零副作用 / drain 后生效 / 未激活时 PostKey·PostRedraw 短路 / 空 id 拒绝 | 线程契约（默认固件按键零开销） |
| 6 | 按键分发 | 仅当前页收到 / 5 种 KeyAction × 2 键全透传 / 消费标记 / 切页后旧页不收 / 无页安全 | "按键事件→当前页面"通道 |
| 7 | 重绘分发 | 仅当前页 OnRedraw | 周期刷新通道 |
| 8 | `MenuModel`（工单 05） | 注册表→条目/槽位点亮/环绕/置灰拦截/布局持久化 | 菜单契约 |
| 9 | `PomodoroModel`（工单 13） | 倒计时格式化/进度千分比/状态与卡片文案映射/分钟档循环/钳位/结束横幅文案 | 番茄钟视图模型（文案与迁移前逐字对齐） |
| 10 | `MusicModel`/`MusicEngine`（工单 15） | 模式循环 once/next/loop 与曲终决策/手动下一曲回绕/暂停恢复/对话让路（yielded 冻结+自动恢复+手动暂停优先）/列表增删与重扫的播放位保持/歌词三行拆分（legacy 同款）/进度格式化/展示名/空态文案 | 音乐双源状态机（真机 MusicPlayer 与 Mock 共用同一引擎） |

假页面 `FakePage` 记录生命周期调用序列，收集型 executor 延迟执行以验证"投递/执行分离"。

## include 审计（audit_includes.py）

白名单制逐文件列出 `ui/framework` + `ui/apps` 的全部 `#include`，任何硬件依赖
（`esp_*`/`freertos`/`driver/*`/`board.h`/`application.h`/`managers/*` 等）判违规。
`framework/` 连 `lvgl.h` 都禁止（用 `lv_obj_t` 前置声明脱离 LVGL 编译）；`apps/` 允许 `lvgl.h`。
这是工单 02 验收项"页面框架与页面代码不含任何板级硬件头文件依赖，可整体编入模拟器目标"的强制手段。

## contract 审计（audit_contract.py，工单 14 建立；工单 15 legacy 全清零）

expand–contract 的 contract 阶段守门，三类检查：
- **A legacy 引用清零**：旧天气站/旧音乐页/DisplayMode 轮换/USER 键旧语义/双路径
  守卫的 58 个禁用符号在板级源码零出现（含 SetupMusicUI/SetMusicPageVisible/
  LegacyMusicPage/music_* 控件成员）；`weather_ui.cc`、`managers/weather_manager.*`、
  `music_ui.cc`、`ui/host/legacy_music_page.*` 文件必须不存在；
  推流链路幸存检查（SwitchToMusicPage/MusicPage::kPageId/MusicFeedOnLyric/
  MusicFeedBridge）完整。
- **B 框架页注册完整性**：`ui_host.cc` 注册全部 11 个页面（含工单 15 `MusicPage`），
  且含开机默认导航 `ExecuteNavigate(MenuPage::kPageId)`。
- **C 按键单路径化**：板级 .cc 不得再挂 iot_button 语义回调
  （OnClick/OnLongPress/OnDoubleClick），仅允许 OnPressDown/OnPressUp → PostRawKey。

## 现状

4931 checks 全绿（框架 + menu/settings/webcfg/calendar/worldclock/weather/pomodoro/
music/recorder/pics/chat 纯逻辑模型；工单 30 起含 GoHome 回主菜单/清栈/三通道一致性断言，
工单 15 起含 MusicEngine 状态机 8 组断言）；73 个 framework/apps/sim-core 文件
0 硬件依赖违规；contract 审计 0 违规（工单 15 legacy 全清零复跑）。
