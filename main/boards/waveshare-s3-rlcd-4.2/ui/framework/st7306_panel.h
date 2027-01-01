#ifndef RLCD_UI_ST7306_PANEL_H
#define RLCD_UI_ST7306_PANEL_H

#include <cstddef>
#include <cstdint>

// ST7306 面板纯语义层（工单 64，C 板 ESP32-S3-Touch-RLCD-4.2C）。
//
// 内容：init 寄存器表 / 窗口写常量 / 1bpp→2bpp 原生格式适配（纯函数）。
// 硬件无关（只依赖 <cstdint>）：设备端 RlcdDriver 的 C 板分支与宿主断言
// 测试三处同源单一实现；sim 不引用（面板原生格式在 sim 抽象层之下，
// sim/WASM/截图基线零改动 = C 板 UI 与 B 完全一致的结构保证）。
//
// ── 许可与参照注记（核实记录 evidence/t64/round1/license/）──
// init 序列与像素打包语义参照 Waveshare 官方 sample 仓
// ESP32-S3-Touch-RLCD-4.2C `examples/factory/components/esp_lcd_st7306/`
// （MIT License, Copyright (c) 2026 Waveshare；组件 license.txt + yml 双源
// 核定，源/头无 SPDX 已如实落档）及其 BSP `esp32_s3_touch_rlcd_4_2c.c`
// （仓根 Apache-2.0）的 bsp_display_pack_st7306 + bsp_display_mirror_native_y
// 组合语义。本文件为参照自写（vendor 组件架构与本仓 flush 纪律不匹配，
// 选型理由见 LICENSE_VERIFICATION.md）；寄存器值/掩码 = 硬件事实数据。
// init 序列上游参照链：sample README 注明 OSPTEK ST7306 demo
// `Initial_ST7306()`（blob fee3aaa5ddf063f58dcd3f5ffe8ce42d6bded6e5）。
namespace rlcd_ui {
namespace st7306 {

// ---- 面板几何（400×300 横屏；UI 坐标 x 右、y 下，与 ST7305 板一致）----
constexpr int kPanelWidth = 400;
constexpr int kPanelHeight = 300;

// ---- 原生 2bpp 格式 ----
// 每字节 = 一个 2×2 cell（4 个 UI 像素，每像素 2 bit：高位=红平面、
// 低位=黑平面；BLACK 掩码 A0/50/0A/05、RED 掩码 80/40/08/04——sample
// 实测核定）。全屏均匀字节（sample 注释原文 "Verified uniform native
// bytes"）：WHITE=0x33、BLACK=0xFF、RED=0xCC。
// v1 单色映射（用户裁决，票面 §1/§3）：只产生 WHITE/BLACK；红像素硬件
// 在板但软件不用（红 accent 另立可选后置票，本票不夹带）。
constexpr uint8_t kNativeWhite = 0x33;
constexpr uint8_t kNativeBlack = 0xFF;
constexpr uint8_t kNativeRed = 0xCC;  // v1 不产生；常量留解码/后置票用

// 逻辑色（解码校验用；v1 转换输出只含 kWhite/kBlack）
enum class Color : uint8_t { kWhite = 0, kBlack = 1, kRed = 2 };

// 原生字节合法性：每对 2bit 的低位（黑平面位）必须置位——白=(0,1)、
// 黑=(1,1) 合法，红=(1,0) 与 (0,0) 非法位形。全帧每字节过此判定 =
// 「v1 永不产生红」的机器断言口径。
constexpr bool IsValidNativeByte(uint8_t b) { return (b & 0x33) == 0x33; }

// ---- 窗口写语义（sample draw_bitmap 核定：仅接受整帧窗口）----
// sample 显式拒绝局部窗（"only full-frame draw is supported"，README Notes
// 同文）。CASET/RASET 固定满幅：列 0x05..0x36 = 50 单元、行 0x00..0xC7 =
// 200 单元（对照 ST7305 现行 CASET 0x12..0x2A = 25 单元 / RASET 同款——
// 2bpp cell 列寻址粒度差异）。本仓 flush 纪律（工单 05 帧批处理：脏区
// 只累积进 1bpp 中间层、帧末一次整屏推送）与该语义天然吻合：C 板推送
// 恒整帧，分钟跳字单脏区 → 末帧整帧推送 1 次语义不变（真机 flush 计数
// 基线复验 = C 板到货轮，票面 §2）。
constexpr uint8_t kColStart = 0x05;
constexpr uint8_t kColEnd = 0x36;
constexpr uint8_t kRowStart = 0x00;
constexpr uint8_t kRowEnd = 0xC7;

// 原生帧字节数 = w*h/4（400×300 → 30000B；1bpp 中间层 = w*h/8 = 15000B）。
// w/h 必须为偶数（2×2 cell 整除）。
constexpr size_t NativeFrameBytes(int w, int h) {
    return static_cast<size_t>(w) * static_cast<size_t>(h) / 4;
}

// 整帧窗口判定（x1/y1 开区间 = esp_lcd draw_bitmap 约定）。宿主断言
// 「窗口语义对照」的可测部分；设备端 C 板分支恒发满幅常量。
constexpr bool IsFullFrameWindow(int x0, int y0, int x1, int y1, int w, int h) {
    return x0 == 0 && y0 == 0 && x1 == w && y1 == h;
}

// ---- init 寄存器表（sample st7306_default_init_cmds 逐条转写，28 条）----
// 顺序/载荷/延时保持 sample 原样（OSPTEK HPM、B2=12、MADCTL=48、
// inversion OFF、sleep-out 0x11 后延时 120ms、尾条 0xBB {0x4F}）。
// 与 ST7305 现行为差异（C0/C1/C2/C4/C5/D8/B2/B3 寄存器值、INVON→INVOFF、
// CASET 范围、延时 200→120ms、新增尾条 BB）落档验收页 §驱动。
struct InitCmd {
    uint8_t cmd;
    const uint8_t* data;  // nullptr = 无参数
    uint8_t len;
    uint16_t delay_ms;    // 发送后延时（0 = 不延时）
};
extern const InitCmd kInitCmds[];
extern const size_t kInitCmdCount;

// ---- 1bpp 中间层布局（C 板 DispBuffer：行主序、MSB 先、bit=1 为白）----
// 布局唯一权威定义在此：设备端 LUT 构建（RlcdDriver::InitRowMajorLUT）与
// 宿主断言同源本函数，漂移结构性不可能（63 caps 单点纪律同款）。
// 约束：w % 8 == 0（整字节行）。位语义与 RLCD_SetPixel 现行一致
// （color!=0 → 置位 = 白；RLCD_ColorClear(ColorWhite)=memset 0xFF 不变）。
struct Slot1bpp {
    uint32_t index;  // 字节下标
    uint8_t mask;    // 位掩码（单 bit）
};
constexpr Slot1bpp RowMajor1bppSlot(int x, int y, int w) {
    return Slot1bpp{
        static_cast<uint32_t>(y) * (static_cast<uint32_t>(w) / 8) +
            (static_cast<uint32_t>(x) >> 3),
        static_cast<uint8_t>(0x80u >> (x & 7))};
}

// ---- 原生像素定位（含 Y 翻转）----
// BSP 参照实现 = pack（横屏公式，无翻转）+ mirror_native_y（cell 列内
// cell 行反转 + nibble 交换）两步；本层折算为一步等价：按 y' = h-1-y
// 直接取位（偶数 h 下逐位等价，宿主断言以 test 内独立复刻的两步参考
// 实现全帧比对钉死——TestSt7306GeometryMatchesBspReference）。
struct NativeSlot {
    uint32_t index;  // 原生字节下标
    uint8_t mask;    // 该像素的 2 bit（红位 | 黑位）
};
NativeSlot PixelLocation(int x, int y, int h);

// cell 级纯表：4 个 UI 像素黑标志 → 原生字节。
// 组合语义（翻转已内化行序）：0x33 | BL<<7 | BR<<6 | TL<<3 | TR<<2，
// TL/TR = cell 顶行（UI y 偶行）、BL/BR = 底行。16 种输入全覆盖，
// 宿主断言以字面期望表穷举（TestSt7306PackCellExhaustive）。
uint8_t PackCell(bool tl_black, bool tr_black, bool bl_black, bool br_black);

// ---- 整帧转换（设备 flush 热路径）----
// src = 1bpp 行主序中间层（w*h/8 字节，布局 = RowMajor1bppSlot，bit=1 白）
// dst = 原生 2bpp 帧（w*h/4 字节）。w/h 偶数、w%8==0。
// 输出恒满足 IsValidNativeByte（红平面位只在黑像素置位、黑平面位恒置位
// ——v1 单色映射的构造性保证）。
void ConvertMono1bpp(const uint8_t* src, uint8_t* dst, int w, int h);

// 解码（宿主断言/巡检用）：原生帧中 UI 像素 (x,y) 的逻辑色。
// 前置：帧字节全部过 IsValidNativeByte（(0,0) 非法位形按白解码，
// 构造性保证下不可达）。
Color DecodePixel(const uint8_t* native_frame, int x, int y, int h);

}  // namespace st7306
}  // namespace rlcd_ui

#endif  // RLCD_UI_ST7306_PANEL_H
