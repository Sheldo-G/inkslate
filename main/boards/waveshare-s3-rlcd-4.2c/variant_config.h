#ifndef RLCD_BOARD_VARIANT_CONFIG_H
#define RLCD_BOARD_VARIANT_CONFIG_H

// 板变体差异头（工单 63 多板脚手架）——Waveshare ESP32-S3-Touch-RLCD-4.2C。
//
// C 板 = B 板 + 显示控制器 ST7305→**ST7306**（红显像素硬件在板；用户裁决 v1
// 单色映射不用红像素，UI 与 B 完全一致——产品决策记录：红 accent 另立可选
// 后置票，本家族票不夹带）。显示/音频/SD/按键引脚与 family 逐引脚全同
// （BSP 核定同 B 板：LCD CS40/DC5/MOSI12/SCLK11/RST41；BSP 无 TE 引脚定义，
// 与 A 板 RLCD_TE_PIN 纯占位不接线现状一致）；触摸 = B 板同芯片 CST836U
// （同引脚/同地址/同纯轮询形态）。caps（kCaps.touch=true,
// kCaps.panel_st7306=true）由 family board_caps.h 经 Kconfig 派生（单一事实源）。
//
// 工单 64 R1 已交付：ST7306 驱动接线完整——CONFIG_RLCD_BOARD_PANEL_ST7306
// 守门 RlcdDriver 分支（init 序列/整帧窗口/1bpp→2bpp 格式适配，纯语义层 =
// ui/framework/st7306_panel.h 设备/宿主断言同源；许可核实 = MIT 参照自写，
// 存档 evidence/t64/round1/license/）。真机点屏/flush 基线复验 = C 板到货轮。
// 仅在 CONFIG_RLCD_BOARD_HAS_TOUCH 守门下被包含（touch_input.cc）。
#include <soc/gpio_num.h>  // GPIO_NUM_NC

// ---- 触摸引脚（BSP 核定，与 B 板全同）----
// 与音频 codec 共用 I2C0（SDA=GPIO13 / SCL=GPIO14）；CST836U 7-bit 地址
// 0x15；无 RST / 无 INT = 纯轮询模式。
#define RLCD_TOUCH_I2C_ADDR 0x15
#define RLCD_TOUCH_RST_GPIO GPIO_NUM_NC
#define RLCD_TOUCH_INT_GPIO GPIO_NUM_NC
// 触摸坐标系 = 显示坐标系（400×300；无 swap/mirror，BSP 同款）
#define RLCD_TOUCH_X_MAX 400
#define RLCD_TOUCH_Y_MAX 300

#endif  // RLCD_BOARD_VARIANT_CONFIG_H
