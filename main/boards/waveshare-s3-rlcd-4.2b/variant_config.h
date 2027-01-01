#ifndef RLCD_BOARD_VARIANT_CONFIG_H
#define RLCD_BOARD_VARIANT_CONFIG_H

// 板变体差异头（工单 63 多板脚手架）——Waveshare ESP32-S3-Touch-RLCD-4.2B。
//
// B 板 = A 板（waveshare-s3-rlcd-4.2）+ CST836U 触摸；显示（ST7305 400×300
// 1-bit 反射屏）/音频（ES8311+ES7210）/SD/按键引脚与 A 板**逐引脚全同**
//（BSP 核定：sample 仓 esp32_s3_touch_rlcd_4_2b.h，存档 evidence/t63/round1/
// license/bsp_pins_reference.h）——引脚直接复用 family config.h（构建时
// family 目录在 include 路径），本头只承载变体专属差异：触摸引脚。
// caps（kCaps.touch=true）由 family board_caps.h 经 Kconfig 派生（单一事实源，
// 本头不再重复声明——首轮手写 caps 方案的遮蔽教训见 board_caps.h 头注释）。
// 仅在 CONFIG_RLCD_BOARD_HAS_TOUCH 守门下被包含（touch_input.cc）。
//
// 真机验证口径（票面裁决）= **组合验证**：屏 = A 板已验同款、触摸 = C 板同
// 芯片（CST836U）已验（64 轮真机）、引脚 = BSP 核定全同；B 物理板采购留用户可选。
#include <soc/gpio_num.h>  // GPIO_NUM_NC

// ---- 触摸引脚（BSP 核定）----
// 与音频 codec 共用 I2C0（SDA=GPIO13 / SCL=GPIO14，family config.h 的
// AUDIO_CODEC_I2C_*_PIN 同网络，板级 i2c_bus_ 直接共享）；CST836U 7-bit
// 地址 0x15；**无 RST / 无 INT 引脚 = 纯轮询模式**（BSP 原文："polled
// without reset/interrupt GPIOs"——立项票面所记"INT 引脚"经 BSP 核定实为
// NC，落档披露）。
#define RLCD_TOUCH_I2C_ADDR 0x15
#define RLCD_TOUCH_RST_GPIO GPIO_NUM_NC
#define RLCD_TOUCH_INT_GPIO GPIO_NUM_NC
// 触摸坐标系 = 显示坐标系（400×300，BSP x_max/y_max 同 panel；无 swap/mirror）
#define RLCD_TOUCH_X_MAX 400
#define RLCD_TOUCH_Y_MAX 300

#endif  // RLCD_BOARD_VARIANT_CONFIG_H
