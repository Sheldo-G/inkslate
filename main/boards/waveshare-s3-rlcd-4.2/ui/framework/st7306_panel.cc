#include "ui/framework/st7306_panel.h"

// ST7306 面板纯语义层实现（工单 64，C 板）。
// 许可/参照注记与选型理由见 st7306_panel.h 头注释（MIT, Copyright (c)
// 2026 Waveshare——esp_lcd_st7306 组件参照自写；存档 evidence/t64/round1/
// license/LICENSE_VERIFICATION.md）。本文件零硬件依赖，设备/宿主测试同源。

namespace rlcd_ui {
namespace st7306 {
namespace {

// init 载荷字节（sample st7306_default_init_cmds 转写，值 = 硬件事实数据）
const uint8_t kPayloadD6[] = {0x17, 0x02};  // NVMLOAD
const uint8_t kPayloadD1[] = {0x01};        // BSTEN
const uint8_t kPayloadC0[] = {0x12, 0x0A};  // GCTRL/VCOM（ST7305 现行为 11/04）
const uint8_t kPayloadC1[] = {0x73, 0x3E, 0x3C, 0x3C};  // VSHP
const uint8_t kPayloadC2[] = {0x00, 0x21, 0x23, 0x23};  // VSLP
const uint8_t kPayloadC4[] = {0x32, 0x5C, 0x5A, 0x5A};  // VSHN
const uint8_t kPayloadC5[] = {0x32, 0x35, 0x37, 0x37};  // VSLN
const uint8_t kPayloadD8[] = {0xA6, 0xE9};              // OSC
const uint8_t kPayloadB2[] = {0x12};                    // GATEEQ（HPM，ST7305 为 0x02）
const uint8_t kPayloadB3[] = {0xE5, 0xF6, 0x17, 0x77, 0x77,
                              0x77, 0x77, 0x77, 0x77, 0x71};  // SRCSEQ
const uint8_t kPayloadB4[] = {0x05, 0x46, 0x77, 0x77,
                              0x77, 0x77, 0x76, 0x45};  // GATSEQ（与 ST7305 同值）
const uint8_t kPayload62[] = {0x32, 0x03, 0x1F};
const uint8_t kPayloadB7[] = {0x13};  // FRCTRL
const uint8_t kPayloadB0[] = {0x64};  // DUTY
const uint8_t kPayloadC9[] = {0x00};
const uint8_t kPayload36[] = {0x48};  // MADCTL（与 ST7305 同值）
const uint8_t kPayload3A[] = {0x11};  // COLMOD = 2bpp（与 ST7305 同值）
const uint8_t kPayloadB9[] = {0x20};  // NLINV
const uint8_t kPayloadB8[] = {0x29};  // INVSET
const uint8_t kPayload2A[] = {kColStart, kColEnd};  // CASET 满幅（窗口常量同源）
const uint8_t kPayload2B[] = {kRowStart, kRowEnd};  // RASET 满幅
const uint8_t kPayload35[] = {0x00};                // TEON（面板侧输出，主机不消费）
const uint8_t kPayloadD0[] = {0xFF};                // AUTOPWR
const uint8_t kPayloadBB[] = {0x4F};                // 尾条（ST7305 序列无此条）

}  // namespace

// 顺序/延时与 sample 逐条一致：sleep-out(0x11) 延时 120ms（ST7305 现行
// 200ms）；IDMOFF(0x38) → DISPON(0x29) → INVOFF(0x20)（ST7305 为 INVON
// 0x21 且位置在 CASET 前）→ 尾条 0xBB。
const InitCmd kInitCmds[] = {
    {0xD6, kPayloadD6, 2, 0},
    {0xD1, kPayloadD1, 1, 0},
    {0xC0, kPayloadC0, 2, 0},
    {0xC1, kPayloadC1, 4, 0},
    {0xC2, kPayloadC2, 4, 0},
    {0xC4, kPayloadC4, 4, 0},
    {0xC5, kPayloadC5, 4, 0},
    {0xD8, kPayloadD8, 2, 0},
    {0xB2, kPayloadB2, 1, 0},
    {0xB3, kPayloadB3, 10, 0},
    {0xB4, kPayloadB4, 8, 0},
    {0x62, kPayload62, 3, 0},
    {0xB7, kPayloadB7, 1, 0},
    {0xB0, kPayloadB0, 1, 0},
    {0x11, nullptr, 0, 120},  // SLPOUT + 120ms
    {0xC9, kPayloadC9, 1, 0},
    {0x36, kPayload36, 1, 0},  // MADCTL
    {0x3A, kPayload3A, 1, 0},  // COLMOD
    {0xB9, kPayloadB9, 1, 0},
    {0xB8, kPayloadB8, 1, 0},
    {0x2A, kPayload2A, 2, 0},  // CASET 满幅
    {0x2B, kPayload2B, 2, 0},  // RASET 满幅
    {0x35, kPayload35, 1, 0},  // TEON
    {0xD0, kPayloadD0, 1, 0},
    {0x38, nullptr, 0, 0},  // IDMOFF
    {0x29, nullptr, 0, 0},  // DISPON
    {0x20, nullptr, 0, 0},  // INVOFF
    {0xBB, kPayloadBB, 1, 0},
};
const size_t kInitCmdCount = sizeof(kInitCmds) / sizeof(kInitCmds[0]);

NativeSlot PixelLocation(int x, int y, int h) {
    // BSP pack+mirror_native_y 组合的一步等价：按 y' = h-1-y 取位。
    // sample 横屏公式：index = (x/2)*(h/2) + y'/2；
    // red_bit = 7 - ((y'&1)*4 + (x&1))；掩码 = 红位 | 黑位（低 2 位）。
    const int yi = h - 1 - y;
    const int red_bit = 7 - ((yi & 1) * 4 + (x & 1));
    NativeSlot s;
    s.index = (static_cast<uint32_t>(x) / 2) * (static_cast<uint32_t>(h) / 2) +
              static_cast<uint32_t>(yi) / 2;
    s.mask = static_cast<uint8_t>((1u << red_bit) | (1u << (red_bit - 2)));
    return s;
}

uint8_t PackCell(bool tl_black, bool tr_black, bool bl_black, bool br_black) {
    // 白像素贡献 = 掩码低 2 位（黑平面位），基线全白 cell = 0x33；
    // 黑像素再置红平面高位。翻转内化后行序 = 底行占高 nibble 高位：
    // BL→bit7、BR→bit6、TL→bit3、TR→bit2（推导/参考实现比对见宿主断言）。
    uint8_t v = kNativeWhite;
    if (bl_black) v |= 0x80;
    if (br_black) v |= 0x40;
    if (tl_black) v |= 0x08;
    if (tr_black) v |= 0x04;
    return v;
}

void ConvertMono1bpp(const uint8_t* src, uint8_t* dst, int w, int h) {
    // 按 2×2 cell 遍历（设备 flush 热路径）：从 1bpp 行主序中间层取
    // 4 个 UI 像素（bit=1 白 → black = !bit），写入翻转内化的 cell 位。
    const int cell_cols = w / 2;
    const int cell_rows = h / 2;
    const int row_bytes = w / 8;
    for (int cx = 0; cx < cell_cols; ++cx) {
        const int x = cx * 2;
        // 行主序取位（RowMajor1bppSlot 同款公式内联，避免逐像素函数调用）
        const uint8_t m0 = static_cast<uint8_t>(0x80u >> (x & 7));
        const uint8_t m1 = static_cast<uint8_t>(0x80u >> ((x + 1) & 7));
        uint8_t* out_col = dst + static_cast<size_t>(cx) * cell_rows;
        for (int cy = 0; cy < cell_rows; ++cy) {
            const int y = cy * 2;
            const uint8_t* row0 = src + static_cast<size_t>(y) * row_bytes + (x >> 3);
            const uint8_t* row1 = row0 + row_bytes;
            const bool tl = (*row0 & m0) == 0;
            const bool tr = (*row0 & m1) == 0;
            const bool bl = (*row1 & m0) == 0;
            const bool br = (*row1 & m1) == 0;
            out_col[cell_rows - 1 - cy] = PackCell(tl, tr, bl, br);
        }
    }
}

Color DecodePixel(const uint8_t* native_frame, int x, int y, int h) {
    const NativeSlot s = PixelLocation(x, y, h);
    const uint8_t b = native_frame[s.index];
    const bool red_plane = (b & (s.mask & 0xCC)) != 0;
    const bool black_plane = (b & (s.mask & 0x33)) != 0;
    if (red_plane && black_plane) return Color::kBlack;
    if (red_plane) return Color::kRed;  // v1 转换输出不可达（IsValidNativeByte 口径）
    return Color::kWhite;
}

}  // namespace st7306
}  // namespace rlcd_ui
