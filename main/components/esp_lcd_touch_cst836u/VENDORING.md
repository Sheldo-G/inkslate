# esp_lcd_touch_cst836u —— vendor 入仓记录（工单 63）

## 来源与许可（核实先于 vendor，票面纪律）

- 来源：Waveshare 官方 sample 仓 `ESP32-S3-Touch-RLCD-4.2B`（GitHub，克隆于
  `%TEMP%\wsboards\`）`examples/esp-idf/01_lvgl/components/esp_lcd_touch_cst836u/`
- 许可：**Apache-2.0（permissive，非 GPL）**，三处一致核定：
  1. 组件 `license.txt` 全文 = Apache License 2.0（存档
     `evidence/t63/round1/license/esp_lcd_touch_cst836u_license.txt`）；
  2. 组件源/头文件 SPDX 头：`SPDX-FileCopyrightText: 2026 Waveshare` +
     `SPDX-License-Identifier: Apache-2.0`；
  3. 组件 `idf_component.yml` `license: Apache-2.0`；
  4. sample 仓根 LICENSE 亦为 Apache-2.0（存档同目录）。
- Apache-2.0 允许 vendor 再分发（保留许可与版权声明、标注修改——本文件即
  §4(b)/(d) 合规注记）。

## vendor vs registry 依赖的选型理由（票面"选一并落档"）

选 **vendor 入仓**：
1. 该组件未见于 Espressif 组件注册表（sample 仓自身即本地 components 随附
   分发；registry 检索无 waveshare 命名空间下同名组件）——"经 idf_component
   依赖"路线无稳定源；
2. 上游 yml 约束 `idf: '>=6.0.2'` 与本仓 ESP-IDF v5.5.6 冲突，registry 路线
   无法本地放宽；vendor 后可控（见下方 delta 1）；
3. 离线可复现构建（国内网络组件拉取有失败史，vendor = 零网络依赖）；
4. 其运行时依赖 `espressif/esp_lcd_touch 1.2.1` 仍走 registry（本仓既有
   65 组件同款通道，dependencies.lock 入库记账）。

## 与上游的 delta（全部注记，源码 .c/.h 零改动）

| # | 文件 | 改动 | 理由 |
|---|------|------|------|
| 1 | `idf_component.yml` | `idf: '>=6.0.2'` → `'>=5.5.0'` | 对齐本仓 IDF v5.5.6；sample example 自身声明 `>=5.5.0,<6.1.0`，组件源码经核未用 IDF6 独有 API（`esp_lcd_panel_io_rx_param(io,-1,…)` 纯读语义在 5.5.6 本地源码核定：`send_param=(lcd_cmd>=0)`，esp_lcd_panel_io_i2c_v1/v2.c） |
| 2 | `CMakeLists.txt` | 注册按 `CONFIG_RLCD_BOARD_HAS_TOUCH` 分支：触摸板型编源文件，A 板注册零源码组件（INCLUDE_DIRS/REQUIRES 两分支恒同——IDF 早期展开收集依赖图时 Kconfig 不可见，静态边保证图一致） | 无触摸板型零开销（票面断言口径的编译层保证）；B 板矩阵首跑实证了 Kconfig 门控 REQUIRES 在早期展开无效的坑（main/CMakeLists 同款教训落档） |
| 3 | 本文件 | 新增 | Apache-2.0 §4 修改注记义务 |

`.c` / `include/.h` / `license.txt` / `README.md` = 上游原文逐字节拷贝。
上游原文 yml 存档：`evidence/t63/round1/license/esp_lcd_touch_cst836u_idf_component.yml.orig`。

## 接入形态（本仓）

- 板级 `ui/host/touch_input.cc`（CONFIG_RLCD_BOARD_HAS_TOUCH 守门）：
  `esp_lcd_new_panel_io_i2c_v2`（板级共享 I2C0 总线句柄，SDA13/SCL14）+
  `ESP_LCD_TOUCH_IO_I2C_CST836U_CONFIG()`（地址 0x15）+
  `esp_lcd_touch_new_i2c_cst836u`（RST/INT = NC 纯轮询，BSP 核定）→
  轮询任务读点 → `rlcd_ui::TouchSample` → `ui_host::PostTouchSample`
  （手势模型/分发契约 = ui/framework 三端同源，见 touch_gesture_model.h）。
- `CONFIG_ESP_LCD_TOUCH_MAX_POINTS=2`：B/C 板 config.json sdkconfig_append
  （组件 _Static_assert 要求 ≥2）。
