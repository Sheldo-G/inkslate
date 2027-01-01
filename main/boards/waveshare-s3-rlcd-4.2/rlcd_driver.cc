#include "rlcd_driver.h"

#include <cstring>
#include <esp_log.h>
#include <esp_err.h>
#include <esp_heap_caps.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#if defined(CONFIG_RLCD_BOARD_PANEL_ST7306)
// 工单 64（C 板 ST7306）：面板纯语义层（init 表/窗口常量/1bpp→2bpp 格式
// 适配）——设备与宿主断言同源单一实现；许可/参照注记见该头文件头注释
// （MIT, Copyright (c) 2026 Waveshare；存档 evidence/t64/round1/license/）。
#include "ui/framework/st7306_panel.h"
#endif

static const char *TAG = "RlcdDriver";

// ===== 构造 / 析构 =====

RlcdDriver::RlcdDriver(spi_display_config_t spiconfig, int width, int height,
                        spi_host_device_t spi_host)
    : mosi_(spiconfig.mosi), scl_(spiconfig.scl),
      dc_(spiconfig.dc), cs_(spiconfig.cs), rst_(spiconfig.rst),
      width_(width), height_(height)
{
    ESP_LOGI(TAG, "初始化 SPI 总线");
    esp_err_t ret;
    spi_bus_config_t buscfg = {};
    int transfer = width_ * height_;
    buscfg.miso_io_num = -1;
    buscfg.mosi_io_num = mosi_;
    buscfg.sclk_io_num = scl_;
    buscfg.quadwp_io_num = -1;
    buscfg.quadhd_io_num = -1;
    buscfg.max_transfer_sz = transfer;
    ret = spi_bus_initialize(spi_host, &buscfg, SPI_DMA_CH_AUTO);
    ESP_ERROR_CHECK(ret);

    esp_lcd_panel_io_spi_config_t io_config = {};
    io_config.dc_gpio_num = dc_;
    io_config.cs_gpio_num = cs_;
    io_config.pclk_hz = 40 * 1000 * 1000;
    io_config.lcd_cmd_bits = 8;
    io_config.lcd_param_bits = 8;
    io_config.spi_mode = 0;
    io_config.trans_queue_depth = 7;
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)spi_host, &io_config, &io_handle_));

    // 工单 26：注册 color 传输完成回调 + 常驻内部 DMA 中转缓冲（分块刷屏用）
    TxDoneSem = xSemaphoreCreateBinary();
    if (TxDoneSem != nullptr) {
        esp_lcd_panel_io_callbacks_t cbs = {};
        cbs.on_color_trans_done = OnColorTransDone;
        ESP_ERROR_CHECK_WITHOUT_ABORT(esp_lcd_panel_io_register_event_callbacks(io_handle_, &cbs, this));
    }
    TxBounce = (uint8_t *)heap_caps_malloc(kTxBounceLen, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    if (TxBounce == nullptr || TxDoneSem == nullptr) {
        // 回退：整帧 tx_color（spi_master 临时内部 DMA 缓冲，15KB 瞬态）+ 重试跳帧
        ESP_LOGW(TAG, "刷屏中转缓冲/信号量分配失败，回退整帧传输路径");
    }

    // 配置复位引脚
    gpio_config_t gpio_conf = {};
    gpio_conf.intr_type = GPIO_INTR_DISABLE;
    gpio_conf.mode = GPIO_MODE_OUTPUT;
    gpio_conf.pin_bit_mask = (0x1ULL << rst_);
    gpio_conf.pull_down_en = GPIO_PULLDOWN_DISABLE;
    gpio_conf.pull_up_en = GPIO_PULLUP_ENABLE;
    ESP_ERROR_CHECK_WITHOUT_ABORT(gpio_config(&gpio_conf));
    Set_ResetIOLevel(1);

    // 分配 1-bit 显示缓冲区
    DisplayLen = transfer >> 3;
    DispBuffer = (uint8_t *)heap_caps_malloc(DisplayLen, MALLOC_CAP_SPIRAM);
    assert(DispBuffer);

    // 分配像素映射 LUT（加速 RGB565 → 1-bit 转换）
    PixelIndexLUT = (uint16_t (*)[300])heap_caps_malloc(transfer * sizeof(uint16_t), MALLOC_CAP_SPIRAM);
    PixelBitLUT   = (uint8_t (*)[300])heap_caps_malloc(transfer * sizeof(uint8_t), MALLOC_CAP_SPIRAM);
    assert(PixelIndexLUT);
    assert(PixelBitLUT);
#if defined(CONFIG_RLCD_BOARD_PANEL_ST7306)
    // 工单 64（C 板 ST7306）：1bpp 中间层改行主序布局（st7306_panel 唯一
    // 权威定义，RLCD_SetPixel/ColorClear 语义不变）+ 分配原生 2bpp 转换
    // 缓冲（30000B PSRAM；内部 RAM 零增量，flush 仍走工单 26 bounce 分块）。
    NativeLen = transfer >> 2;
    NativeBuffer = (uint8_t *)heap_caps_malloc(NativeLen, MALLOC_CAP_SPIRAM);
    assert(NativeBuffer);
    InitRowMajorLUT();
#else
    if (width_ == 400) {
        InitLandscapeLUT();
    } else {
        InitPortraitLUT();
    }
#endif

    ESP_LOGI(TAG, "RLCD 硬件驱动初始化完成 (%dx%d)", width_, height_);
}

RlcdDriver::~RlcdDriver() {
    if (DispBuffer) heap_caps_free(DispBuffer);
    if (PixelIndexLUT) heap_caps_free(PixelIndexLUT);
    if (PixelBitLUT) heap_caps_free(PixelBitLUT);
#if defined(CONFIG_RLCD_BOARD_PANEL_ST7306)
    if (NativeBuffer) heap_caps_free(NativeBuffer);
#endif
    if (TxBounce) heap_caps_free(TxBounce);
    if (TxDoneSem) vSemaphoreDelete(TxDoneSem);
}

// ===== 像素映射 LUT 初始化 =====

void RlcdDriver::InitPortraitLUT() {
    uint16_t W4 = width_ >> 2;
    for (uint16_t y = 0; y < height_; y++) {
        uint16_t byte_y = y >> 1;
        uint8_t  local_y = y & 1;
        for (uint16_t x = 0; x < width_; x++) {
            uint16_t byte_x = x >> 2;
            uint8_t  local_x = x & 3;
            uint32_t index = byte_y * W4 + byte_x;
            uint8_t bit = 7 - ((local_x << 1) | local_y);
            PixelIndexLUT[x][y] = index;
            PixelBitLUT  [x][y] = (1 << bit);
        }
    }
}

void RlcdDriver::InitLandscapeLUT() {
    uint16_t H4 = height_ >> 2;
    for (uint16_t y = 0; y < height_; y++) {
        uint16_t inv_y = height_ - 1 - y;
        uint16_t block_y = inv_y >> 2;
        uint8_t  local_y  = inv_y & 3;
        for (uint16_t x = 0; x < width_; x++) {
            uint16_t byte_x = x >> 1;
            uint8_t  local_x = x & 1;
            uint32_t index = byte_x * H4 + block_y;
            uint8_t bit = 7 - ((local_y << 1) | local_x);
            PixelIndexLUT[x][y] = index;
            PixelBitLUT  [x][y] = (1 << bit);
        }
    }
}

#if defined(CONFIG_RLCD_BOARD_PANEL_ST7306)
// 工单 64（C 板 ST7306）：行主序 MSB-first 1bpp 中间层 LUT。
// 布局唯一权威 = ui/framework/st7306_panel.h RowMajor1bppSlot（constexpr
// 纯函数，宿主断言同源）——设备 LUT 只是它的展开缓存，漂移结构性不可能
// （63 caps 单点纪律同款）。
void RlcdDriver::InitRowMajorLUT() {
    for (uint16_t y = 0; y < height_; y++) {
        for (uint16_t x = 0; x < width_; x++) {
            const rlcd_ui::st7306::Slot1bpp slot =
                rlcd_ui::st7306::RowMajor1bppSlot(x, y, width_);
            PixelIndexLUT[x][y] = (uint16_t)slot.index;
            PixelBitLUT  [x][y] = slot.mask;
        }
    }
}

// 单事务 cmd+params 发送（sample esp_lcd_st7306 对 init/窗口命令的
// esp_lcd_panel_io_tx_param(io, cmd, data, len) 同形态）。与既有
// RLCD_SendCommand/RLCD_SendData 的分离事务风格并存：C 板为未实测
// 硬件，命令帧形态从参照实现（降险）；失败处理走同一 LogSendFailure。
void RlcdDriver::SendCmdParams(uint8_t cmd, const uint8_t *data, size_t len) {
    esp_err_t ret = esp_lcd_panel_io_tx_param(io_handle_, cmd, data, len);
    if (ret != ESP_OK) {
        LogSendFailure("tx_param(params)", ret);
    }
}
#endif

// ===== 硬件控制 =====

void RlcdDriver::Set_ResetIOLevel(uint8_t level) {
    gpio_set_level((gpio_num_t)rst_, level ? 1 : 0);
}

// SPI 发送失败的统一处理：只记录（限流 1 条/秒），绝不 abort。
// 内部 SRAM 紧张时 spi_master 分配不到 DMA 临时缓冲会返回 ESP_ERR_NO_MEM，
// 刷屏失败仅表现为丢一帧（下次 flush 会重发整帧），设备必须继续运行。
void RlcdDriver::LogSendFailure(const char *what, int err) {
    send_fail_count_++;
    int64_t now = esp_timer_get_time();
    if (now - last_send_fail_log_us_ >= 1000000) {
        last_send_fail_log_us_ = now;
        ESP_LOGE(TAG, "SPI %s 发送失败 (%s)，跳过本次传输；累计 %lu 次",
                 what, esp_err_to_name((esp_err_t)err), (unsigned long)send_fail_count_);
    }
}

void RlcdDriver::RLCD_SendCommand(uint8_t Reg) {
    esp_err_t ret = esp_lcd_panel_io_tx_param(io_handle_, Reg, NULL, 0);
    if (ret != ESP_OK) {
        LogSendFailure("tx_param(cmd)", ret);
    }
}

void RlcdDriver::RLCD_SendData(uint8_t Data) {
    esp_err_t ret = esp_lcd_panel_io_tx_param(io_handle_, -1, &Data, 1);
    if (ret != ESP_OK) {
        LogSendFailure("tx_param(data)", ret);
    }
}

// 工单 26：color 传输完成 ISR 回调——唤醒分块刷屏的同步等待
bool IRAM_ATTR RlcdDriver::OnColorTransDone(esp_lcd_panel_io_handle_t panel_io,
                                            esp_lcd_panel_io_event_data_t *edata,
                                            void *user_ctx) {
    auto *self = static_cast<RlcdDriver *>(user_ctx);
    BaseType_t higher_woken = pdFALSE;
    if (self != nullptr && self->TxDoneSem != nullptr) {
        xSemaphoreGiveFromISR(self->TxDoneSem, &higher_woken);
    }
    return higher_woken == pdTRUE;
}

void RlcdDriver::RLCD_Sendbuffera(uint8_t *Data, int len) {
    // 工单 26：分块同步传输——中转缓冲常驻内部 DMA（3750B），刷屏期零瞬态分配。
    // 旧路径整帧 15000B 从 PSRAM 发送：spi_master 每次刷屏临时分配 15KB 内部 DMA
    // 缓冲再释放，是内部 SRAM 周期性 15KB 瞬时下探的主因（t25 idle min 29.4K、
    // t26 会话期 min 11.7K 谷值均由它与其它瞬态叠加构成）。
    // 分块后每块等待传输完成（SPI 40MHz ≈0.75ms/块）再复用缓冲，帧内串行、
    // 帧间无悬挂事务；任一块失败即跳过本帧剩余（下次 flush 整屏重发，语义同旧跳帧）。
    static constexpr int kMaxAttempts = 3;
    if (TxBounce == nullptr || TxDoneSem == nullptr) {
        // 回退路径：整帧 tx_color + 重试跳帧（工单 19 语义）
        esp_err_t ret = ESP_OK;
        for (int attempt = 0; attempt < kMaxAttempts; attempt++) {
            ret = esp_lcd_panel_io_tx_color(io_handle_, -1, Data, len);
            if (ret == ESP_OK) {
                return;
            }
            vTaskDelay(pdMS_TO_TICKS(10));
        }
        LogSendFailure("tx_color", ret);
        return;
    }
    for (int off = 0; off < len; ) {
        const int chunk = (len - off > kTxBounceLen) ? kTxBounceLen : (len - off);
        memcpy(TxBounce, Data + off, chunk);
        esp_err_t ret = ESP_OK;
        for (int attempt = 0; attempt < kMaxAttempts; attempt++) {
            ret = esp_lcd_panel_io_tx_color(io_handle_, -1, TxBounce, chunk);
            if (ret == ESP_OK) {
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(10));
        }
        if (ret != ESP_OK) {
            LogSendFailure("tx_color.chunk", ret);
            return;
        }
        if (xSemaphoreTake(TxDoneSem, pdMS_TO_TICKS(100)) != pdTRUE) {
            LogSendFailure("tx_color.wait", ESP_ERR_TIMEOUT);
            return;
        }
        off += chunk;
    }
}

void RlcdDriver::RLCD_Reset() {
    Set_ResetIOLevel(1);
    vTaskDelay(pdMS_TO_TICKS(50));
    Set_ResetIOLevel(0);
    vTaskDelay(pdMS_TO_TICKS(20));
    Set_ResetIOLevel(1);
    vTaskDelay(pdMS_TO_TICKS(50));
}

// ===== 屏幕操作 =====

void RlcdDriver::RLCD_ColorClear(uint8_t color) {
    memset(DispBuffer, color, DisplayLen);
}

void RlcdDriver::RLCD_Init() {
    RLCD_Reset();

#if defined(CONFIG_RLCD_BOARD_PANEL_ST7306)
    // 工单 64（C 板 ST7306）：init 序列 = sample esp_lcd_st7306 默认表
    // 逐条转写（28 条，OSPTEK HPM：B2=12、MADCTL=48、inversion OFF、
    // sleep-out 后 120ms、尾条 BB=4F）——表体与许可/参照注记在
    // ui/framework/st7306_panel.h（宿主断言钉死表内容/顺序/延时/窗口
    // 常量自洽）。与 ST7305 序列的寄存器级差异对照落档验收页 §驱动。
    // 复位沿极性/时序保留本驱动现行（50/20/50ms 低脉冲；覆盖 sample
    // 10/10/10ms 有余量，A 板 ST7305 真机实证形态）。
    for (size_t i = 0; i < rlcd_ui::st7306::kInitCmdCount; i++) {
        const rlcd_ui::st7306::InitCmd &c = rlcd_ui::st7306::kInitCmds[i];
        SendCmdParams(c.cmd, c.data, c.len);
        if (c.delay_ms != 0) {
            vTaskDelay(pdMS_TO_TICKS(c.delay_ms));
        }
    }
#else
    RLCD_SendCommand(0xD6); RLCD_SendData(0x17); RLCD_SendData(0x02);
    RLCD_SendCommand(0xD1); RLCD_SendData(0x01);
    RLCD_SendCommand(0xC0); RLCD_SendData(0x11); RLCD_SendData(0x04);
    RLCD_SendCommand(0xC1); RLCD_SendData(0x69); RLCD_SendData(0x69); RLCD_SendData(0x69); RLCD_SendData(0x69);
    RLCD_SendCommand(0xC2); RLCD_SendData(0x19); RLCD_SendData(0x19); RLCD_SendData(0x19); RLCD_SendData(0x19);
    RLCD_SendCommand(0xC4); RLCD_SendData(0x4B); RLCD_SendData(0x4B); RLCD_SendData(0x4B); RLCD_SendData(0x4B);
    RLCD_SendCommand(0xC5); RLCD_SendData(0x19); RLCD_SendData(0x19); RLCD_SendData(0x19); RLCD_SendData(0x19);
    RLCD_SendCommand(0xD8); RLCD_SendData(0x80); RLCD_SendData(0xE9);
    RLCD_SendCommand(0xB2); RLCD_SendData(0x02);
    RLCD_SendCommand(0xB3); RLCD_SendData(0xE5); RLCD_SendData(0xF6); RLCD_SendData(0x05); RLCD_SendData(0x46);
    RLCD_SendData(0x77); RLCD_SendData(0x77); RLCD_SendData(0x77); RLCD_SendData(0x77); RLCD_SendData(0x76); RLCD_SendData(0x45);
    RLCD_SendCommand(0xB4); RLCD_SendData(0x05); RLCD_SendData(0x46); RLCD_SendData(0x77); RLCD_SendData(0x77);
    RLCD_SendData(0x77); RLCD_SendData(0x77); RLCD_SendData(0x76); RLCD_SendData(0x45);
    RLCD_SendCommand(0x62); RLCD_SendData(0x32); RLCD_SendData(0x03); RLCD_SendData(0x1F);
    RLCD_SendCommand(0xB7); RLCD_SendData(0x13);
    RLCD_SendCommand(0xB0); RLCD_SendData(0x64);
    RLCD_SendCommand(0x11); vTaskDelay(pdMS_TO_TICKS(200));
    RLCD_SendCommand(0xC9); RLCD_SendData(0x00);
    RLCD_SendCommand(0x36); RLCD_SendData(0x48);
    RLCD_SendCommand(0x3A); RLCD_SendData(0x11);
    RLCD_SendCommand(0xB9); RLCD_SendData(0x20);
    RLCD_SendCommand(0xB8); RLCD_SendData(0x29);
    RLCD_SendCommand(0x21);
    RLCD_SendCommand(0x2A); RLCD_SendData(0x12); RLCD_SendData(0x2A);
    RLCD_SendCommand(0x2B); RLCD_SendData(0x00); RLCD_SendData(0xC7);
    RLCD_SendCommand(0x35); RLCD_SendData(0x00);
    RLCD_SendCommand(0xD0); RLCD_SendData(0xFF);
    RLCD_SendCommand(0x38);
    RLCD_SendCommand(0x29);
#endif
    RLCD_ColorClear(ColorWhite);
}

void RlcdDriver::RLCD_SetPixel(uint16_t x, uint16_t y, uint8_t color) {
    uint32_t idx = PixelIndexLUT[x][y];
    uint8_t  mask = PixelBitLUT[x][y];
    uint8_t *p = &DispBuffer[idx];
    if (color)
        *p |= mask;
    else
        *p &= ~mask;
}

void RlcdDriver::RLCD_Display() {
#if defined(CONFIG_RLCD_BOARD_PANEL_ST7306)
    // 工单 64（C 板 ST7306）：整帧窗口语义——sample draw_bitmap 显式仅
    // 接受整帧窗口（"only full-frame draw is supported"）。与本仓 flush
    // 纪律（工单 05 帧批处理：LVGL 脏区像素只累积进 1bpp 中间层、帧末
    // flush_is_last 一次整屏推送）天然吻合：分钟跳字单脏区 → 末帧推送
    // 1 次语义不变（真机 flush 计数基线复验 = C 板到货轮，票面 §2）。
    // 链路：整帧转换（纯函数 st7306::ConvertMono1bpp）→ 满幅 CASET/
    // RASET（单事务，sample 同形态）→ RAMWR 经工单 26 bounce 分块发送
    // （30000B = 8×3750B；cmd 分离 + tx_color(-1) 分块 = A 板实证形态）。
    rlcd_ui::st7306::ConvertMono1bpp(DispBuffer, NativeBuffer, width_, height_);
    const uint8_t caset[2] = {rlcd_ui::st7306::kColStart, rlcd_ui::st7306::kColEnd};
    const uint8_t raset[2] = {rlcd_ui::st7306::kRowStart, rlcd_ui::st7306::kRowEnd};
    SendCmdParams(0x2A, caset, sizeof(caset));
    SendCmdParams(0x2B, raset, sizeof(raset));
    RLCD_SendCommand(0x2C);
    RLCD_Sendbuffera(NativeBuffer, NativeLen);
#else
    RLCD_SendCommand(0x2A);
    RLCD_SendData(0x12);
    RLCD_SendData(0x2A);
    RLCD_SendCommand(0x2B);
    RLCD_SendData(0x00);
    RLCD_SendData(0xC7);
    RLCD_SendCommand(0x2c);
    RLCD_Sendbuffera(DispBuffer, DisplayLen);
#endif
}

void RlcdDriver::SetContrast(uint8_t level) {
    // 调节 RLCD 对比度（通过修改 VCOM 电压）
    // level 范围: 0x00-0x1F (理论上越大对比度越高)
    // 
    // 实测结果（Waveshare ESP32-S3-RLCD-4.2）：
    //   0x11 = 最佳默认值（出厂初始化值）
    //   过小（<0x0C）或过大（>0x16）都会导致显示过淡
    //   推荐范围：0x0D-0x15（在 0x11 附近微调）
    
    if (level > 0x1F) level = 0x1F;
    
    RLCD_SendCommand(0xC0);  // VCOM 控制寄存器
    RLCD_SendData(level);    // 设置 VCOM 高电压
#if defined(CONFIG_RLCD_BOARD_PANEL_ST7306)
    // 工单 64（C 板 ST7306）：出厂 C0 = {0x12, 0x0A}（sample init 表）——
    // 第二字节按 sample 保持 0x0A（ST7305 为 0x04）。设置页 contrast 取值
    // 范围 13-21 为 ST7305 玻璃实调经验值；ST7306 玻璃的最佳值/范围留
    // C 板真机轮实调（Phase S 只保证接线正确，init 后未调用本函数时
    // 保持出厂 0x12）。
    RLCD_SendData(0x0A);     // 设置 VCOM 低电压（ST7306 sample 出厂值）
#else
    RLCD_SendData(0x04);     // 设置 VCOM 低电压（保持默认）
#endif
    
    ESP_LOGI(TAG, "屏幕对比度已设置为: 0x%02X", level);
}
