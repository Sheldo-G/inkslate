#ifndef __RLCD_DRIVER_H__
#define __RLCD_DRIVER_H__

#include <cstdint>
#include <driver/gpio.h>
#include <driver/spi_common.h>
#include <esp_lcd_panel_io.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

// RLCD 像素颜色（1-bit 单色屏，只有黑白两色）
enum ColorSelection {
    ColorBlack = 0,    
    ColorWhite = 0xff
};

// SPI 显示屏引脚配置
typedef struct {
    uint8_t mosi;
    uint8_t scl;
    uint8_t dc;
    uint8_t cs;
    uint8_t rst;
} spi_display_config_t;

// RLCD 硬件驱动层
// 
// 负责底层 SPI 通信、像素映射、屏幕初始化等硬件操作。
// 这个类不涉及任何 UI 逻辑，只提供像素级别的绘制能力。
//
// 工单 64（C 板 ESP32-S3-Touch-RLCD-4.2C）：CONFIG_RLCD_BOARD_PANEL_ST7306
// （Kconfig 派生，= board_caps.h kCaps.panel_st7306 的单一事实源）守门出
// ST7306 分支——init 序列/窗口常量/1bpp→2bpp 格式适配的纯语义层在
// ui/framework/st7306_panel.h（设备/宿主断言同源）；本类只做接线：
// 行主序 1bpp 中间层 LUT + 原生 2bpp 转换缓冲 + 整帧窗口发送。
// A/B 板（ST7305）预处理后逐字节零变化（工单 63 #if 门控纪律同款）。
class RlcdDriver {
public:
    RlcdDriver(spi_display_config_t spiconfig, int width, int height, 
               spi_host_device_t spi_host = SPI3_HOST);
    ~RlcdDriver();

    // 屏幕初始化（发送初始化命令序列）
    void RLCD_Init();
    // 清屏（填充指定颜色）
    void RLCD_ColorClear(uint8_t color);
    // 设置单个像素
    void RLCD_SetPixel(uint16_t x, uint16_t y, uint8_t color);
    // 将缓冲区内容刷新到屏幕
    void RLCD_Display();
    // 设置屏幕对比度 (0x00-0x1F)
    void SetContrast(uint8_t level);

    // 获取屏幕尺寸
    int width() const { return width_; }
    int height() const { return height_; }

    // 获取 SPI IO 句柄（LVGL 初始化可能需要）
    esp_lcd_panel_io_handle_t io_handle() const { return io_handle_; }

private:
    // SPI 引脚配置
    int mosi_;
    int scl_;
    int dc_;
    int cs_;
    int rst_;
    int width_;
    int height_;

    // SPI IO 句柄
    esp_lcd_panel_io_handle_t io_handle_ = nullptr;

    // 1-bit 显示缓冲区
    uint8_t *DispBuffer = nullptr;
    int DisplayLen = 0;

#if defined(CONFIG_RLCD_BOARD_PANEL_ST7306)
    // 工单 64（C 板 ST7306）：原生 2bpp 转换缓冲（w*h/4 = 30000B，PSRAM）。
    // DispBuffer 仍为 1bpp 中间层（15000B，行主序布局），帧末整帧转换后
    // 经工单 26 的 3750B bounce 分块发送（30000 = 8×3750 整除）——
    // 内部 RAM 零增量（对照 sample BSP 的 30KB 内部 DMA 常驻缓冲）。
    uint8_t *NativeBuffer = nullptr;
    int NativeLen = 0;
#endif

    // 像素映射查找表（加速 RGB565 → 1-bit 转换）
    uint16_t (*PixelIndexLUT)[300] = nullptr;
    uint8_t  (*PixelBitLUT)[300] = nullptr;

    // 初始化像素映射 LUT（竖屏/横屏两种模式）
    void InitPortraitLUT();
    void InitLandscapeLUT();

#if defined(CONFIG_RLCD_BOARD_PANEL_ST7306)
    // 工单 64（C 板）：行主序 1bpp 中间层 LUT——布局唯一权威 =
    // ui/framework/st7306_panel.h RowMajor1bppSlot（宿主断言同源）
    void InitRowMajorLUT();
    // 单事务 cmd+params 发送（sample esp_lcd_st7306 的 tx_param 同形态；
    // C 板 init/窗口命令走此路径，未实测硬件从参照实现降险）
    void SendCmdParams(uint8_t cmd, const uint8_t *data, size_t len);
#endif

    // 硬件控制
    void Set_ResetIOLevel(uint8_t level);
    void RLCD_SendCommand(uint8_t Reg);
    void RLCD_SendData(uint8_t Data);
    void RLCD_Sendbuffera(uint8_t *Data, int len);
    void RLCD_Reset();

    // SPI 发送失败统计（刷屏 DMA 缓冲分配失败时重试+跳帧，绝不 abort）
    void LogSendFailure(const char *what, int err);
    uint32_t send_fail_count_ = 0;
    int64_t last_send_fail_log_us_ = 0;

    // 工单 26：分块刷屏的常驻内部 DMA 中转缓冲（替代 spi_master 每次刷屏
    // 为 PSRAM 帧缓冲临时分配的 15KB 内部 DMA 缓冲——会话期/idle 内存谷值主因）
    static constexpr int kTxBounceLen = 3750;  // 15000B 整帧 / 4 块
    uint8_t *TxBounce = nullptr;
    SemaphoreHandle_t TxDoneSem = nullptr;
    static bool IRAM_ATTR OnColorTransDone(esp_lcd_panel_io_handle_t panel_io,
                                           esp_lcd_panel_io_event_data_t *edata,
                                           void *user_ctx);
};

#endif
