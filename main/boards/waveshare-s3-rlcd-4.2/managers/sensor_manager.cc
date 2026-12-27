#include "sensor_manager.h"
#include "../secret_config.h"
#include "time_sync.h"         // TimegmUtc（RTC 固定 UTC 存储的还原侧，工单 51）
#include "timezone_config.h"  // 时区 NVS 优先应用（工单 07）
#include "esp_log.h"
#include <freertos/FreeRTOS.h>  // pdMS_TO_TICKS / vTaskDelay（原经 esp_sntp.h 传递引入，
#include <freertos/task.h>      //  工单 20 移除 SNTP 依赖后改为显式包含）
#include <string.h>
#include <sys/time.h>

static const char *TAG = "SensorManager";

// I2C 传感器地址
#define SHTC3_ADDR      0x70
#define PCF85063_ADDR   0x51

SensorManager& SensorManager::getInstance() {
    static SensorManager instance;
    return instance;
}

SensorManager::SensorManager() {}

void SensorManager::init(i2c_master_bus_handle_t bus_handle) {
    if (initialized_) return;
    bus_handle_ = bus_handle;
    
    // 添加 SHTC3 温湿度传感器到 I2C 总线
    i2c_device_config_t dev_cfg = {};
    dev_cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    dev_cfg.device_address = SHTC3_ADDR;
    dev_cfg.scl_speed_hz = 100000;
    ESP_ERROR_CHECK(i2c_master_bus_add_device(bus_handle_, &dev_cfg, &shtc3_handle_));

    // 添加 PCF85063 RTC 时钟到 I2C 总线
    dev_cfg.device_address = PCF85063_ADDR;
    ESP_ERROR_CHECK(i2c_master_bus_add_device(bus_handle_, &dev_cfg, &pcf85063_handle_));

    initSHTC3();
    initRTC();

    // 启动时从硬件 RTC 恢复系统时间（即使没有网络，也能显示上次同步的时间）。
    // 工单 51：RTC 固定存 UTC——还原用 time_sync::TimegmUtc（与写入侧 gmtime_r
    // 对称，timegm 设备 newlib 不提供），与 TZ 无关，不再需要"先设编译期默认
    // 时区再 mktime"的旧两步（旧方案在用户时区≠默认时区时重启偏移，审计 D-04）。
    // 读取失败（I2C 故障）不应用未初始化 tm，直接跳过恢复等待 NTP。
    struct tm ti = {};
    if (getRtcTime(&ti)) {
        time_t t = rlcd_board::time_sync::TimegmUtc(ti);
        if (t > 1700000000) {  // 检查 RTC 是否有有效时间（2023年以后）
            struct timeval tv = { .tv_sec = t, .tv_usec = 0 };
            settimeofday(&tv, NULL);
            ESP_LOGI(TAG, "从 RTC 恢复时间成功（UTC 存储）");
        } else {
            ESP_LOGW(TAG, "RTC 时间无效（epoch %ld），跳过恢复，等待 NTP 同步", (long)t);
        }
    } else {
        ESP_LOGW(TAG, "RTC 读取失败（I2C），跳过时间恢复，等待 NTP 同步");
    }

    // 应用用户时区（NVS ui/timezone 优先，工单 07；未设置时回退编译期默认
    // TIMEZONE_STRING，行为与改造前一致）
    rlcd_board::ApplyTimezoneEnv();
    
    initialized_ = true;
    ESP_LOGI(TAG, "传感器初始化完成");
}

void SensorManager::initSHTC3() {
    // SHTC3 软件复位命令
    uint8_t cmd[] = {0x35, 0x17}; 
    i2c_master_transmit(shtc3_handle_, cmd, sizeof(cmd), pdMS_TO_TICKS(100));
}

void SensorManager::initRTC() {
    // PCF85063 控制寄存器初始化
    uint8_t cmd[] = {0x00, 0x00}; 
    i2c_master_transmit(pcf85063_handle_, cmd, sizeof(cmd), pdMS_TO_TICKS(100));
}

// NTP 同步原实现（syncNtpTime）已整体迁至 managers/time_sync.h（工单 20）：
// SNTP 初始化/等待/销毁、结果日志、RTC 写入时机均由该职责点单点负责。

SensorData SensorManager::getTempHumidity() {
    SensorData data = {0, 0, false};
    if (!shtc3_handle_) return data;
    
    // 发送读取命令（正常模式，温度优先）
    uint8_t cmd[] = {0x7C, 0xA2};
    if (i2c_master_transmit(shtc3_handle_, cmd, sizeof(cmd), pdMS_TO_TICKS(100)) == ESP_OK) {
        vTaskDelay(pdMS_TO_TICKS(20)); // 等待测量完成
        uint8_t buf[6];
        if (i2c_master_receive(shtc3_handle_, buf, sizeof(buf), pdMS_TO_TICKS(100)) == ESP_OK) {
            uint16_t t_raw = (buf[0] << 8) | buf[1];
            uint16_t h_raw = (buf[3] << 8) | buf[4];
            data.temperature = -45 + 175 * ((float)t_raw / 65536.0);
            data.humidity = 100 * ((float)h_raw / 65536.0);
            data.valid = true;
        }
    }
    return data;
}

static uint8_t bcd2dec(uint8_t val) { return (val >> 4) * 10 + (val & 0x0f); }
static uint8_t dec2bcd(uint8_t val) { return ((val / 10) << 4) + (val % 10); }

bool SensorManager::getRtcTime(struct tm *timeinfo) {
    if (!pcf85063_handle_) return false;
    uint8_t buf[7];
    uint8_t reg = 0x04;
    if (i2c_master_transmit_receive(pcf85063_handle_, &reg, 1, buf, 7, pdMS_TO_TICKS(100)) != ESP_OK) {
        return false;  // 工单 51：I2C 失败回报 false，调用方不得应用出参
    }
    timeinfo->tm_sec  = bcd2dec(buf[0] & 0x7F);
    timeinfo->tm_min  = bcd2dec(buf[1] & 0x7F);
    timeinfo->tm_hour = bcd2dec(buf[2] & 0x3F);
    timeinfo->tm_mday = bcd2dec(buf[3] & 0x3F);
    timeinfo->tm_wday = bcd2dec(buf[4] & 0x07);
    timeinfo->tm_mon  = bcd2dec(buf[5] & 0x1F) - 1;
    timeinfo->tm_year = bcd2dec(buf[6]) + 100;
    return true;
}

void SensorManager::setRtcTime(struct tm *timeinfo) {
    if (!pcf85063_handle_) return;
    uint8_t buf[8];
    buf[0] = 0x04; // 起始寄存器地址
    buf[1] = dec2bcd(timeinfo->tm_sec);
    buf[2] = dec2bcd(timeinfo->tm_min);
    buf[3] = dec2bcd(timeinfo->tm_hour);
    buf[4] = dec2bcd(timeinfo->tm_mday);
    buf[5] = dec2bcd(timeinfo->tm_wday);
    buf[6] = dec2bcd(timeinfo->tm_mon + 1);
    buf[7] = dec2bcd(timeinfo->tm_year - 100);
    i2c_master_transmit(pcf85063_handle_, buf, 8, pdMS_TO_TICKS(100));
}
