// 触摸输入层设备胶水实现（工单 63）。链路与线程模型见 touch_input.h 头注释；
// 手势→键语义映射与分发契约 = ui/framework/touch_gesture_model（三端同源）。
// A 板（无 CONFIG_RLCD_BOARD_HAS_TOUCH）编译为空壳 = 零开销（票面断言口径）。
#include "ui/host/touch_input.h"

#if defined(CONFIG_RLCD_BOARD_HAS_TOUCH)

#include <esp_heap_caps.h>
#include <esp_lcd_panel_io.h>
#include <esp_lcd_touch.h>
#include <esp_lcd_touch_cst836u.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/idf_additions.h>  // xTaskCreatePinnedToCoreWithCaps（PSRAM 栈）
#include <freertos/task.h>

#include <utility>

#include "ui/host/ui_host.h"
#include "variant_config.h"  // RLCD_TOUCH_*（变体目录专属头，B/C 板守门下包含）

namespace rlcd_ui {
namespace host {
namespace {

constexpr const char* TAG = "TouchInput";
constexpr uint32_t kTaskStackBytes = 4096;  // PSRAM 栈（工单 37/38 内部 RAM 洼地纪律）
// v1.5 缺陷 #1：优先级降为 1（低于 audio_output=4 / audio_communication=3 /
// audio_detection=3 / main=3 / opus_codec=2），绝不抢占语音音频与网络任务。
constexpr UBaseType_t kTaskPriority = 1;

esp_lcd_touch_handle_t g_touch = nullptr;
esp_lcd_panel_io_handle_t g_io = nullptr;
std::function<void()> g_notify_activity;  // 按下沿用户活动打点（板级捕获 lambda）

// 坐标钳制到显示系（BSP 同款钳制语义自写；BSP 的左下角经验修正在真机轮
// R2 按手感调优，v1 不预置魔数）。首触点 = 单指模型（第二触点忽略，落档）。
int32_t ClampCoord(int32_t v, int32_t max_v) {
    if (v < 0) return 0;
    if (v > max_v - 1) return max_v - 1;
    return v;
}

void TouchPollTask(void*) {
    bool was_down = false;
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(TouchPollPolicy::NextPollPeriodMs(was_down)));
        if (g_touch == nullptr) continue;
        if (esp_lcd_touch_read_data(g_touch) != ESP_OK) {
            continue;  // 读失败帧：跳过（驱动内部限频告警），不合成抬起
        }
        uint16_t x[1] = {0};
        uint16_t y[1] = {0};
        uint16_t strength[1] = {0};
        uint8_t num = 0;
        esp_lcd_touch_get_coordinates(g_touch, x, y, strength, &num, 1);
        const bool down = (num > 0);
        const bool prev_down = was_down;
        was_down = down;
        if (!TouchPollPolicy::ShouldDispatchSample(down, prev_down)) {
            continue;  // 空闲态零投递：不唤醒 LVGL/UI 执行器
        }
        const uint32_t now = static_cast<uint32_t>(esp_timer_get_time() / 1000);
        if (down && !prev_down && g_notify_activity) {
            g_notify_activity();  // 按下沿用户活动打点（与实体键同款）
        }
        TouchSample s;
        s.t_ms = now;
        s.x = down ? ClampCoord(x[0], RLCD_TOUCH_X_MAX) : 0;
        s.y = down ? ClampCoord(y[0], RLCD_TOUCH_Y_MAX) : 0;
        s.down = down;
        PostTouchSample(s);
    }
}

}  // namespace

bool InitializeTouchInput(i2c_master_bus_handle_t bus,
                          std::function<void()> notify_user_activity) {
    g_notify_activity = std::move(notify_user_activity);

    // panel_io：CST836U @0x15 挂板级共享 I2C0（SDA13/SCL14 与 codec 同总线，
    // BSP 核定）；IO 配置 = 组件头 ESP_LCD_TOUCH_IO_I2C_CST836U_CONFIG() 宏
    // + 400kHz（BSP CONFIG_BSP_I2C_CLK_SPEED_HZ 同款）+ 有限超时。
    esp_lcd_panel_io_i2c_config_t io_cfg = ESP_LCD_TOUCH_IO_I2C_CST836U_CONFIG();
    io_cfg.scl_speed_hz = 400000;
    io_cfg.transaction_timeout_ms = 100;
    if (esp_lcd_new_panel_io_i2c_v2(bus, &io_cfg, &g_io) != ESP_OK) {
        ESP_LOGE(TAG, "CST836U panel_io 创建失败");
        return false;
    }

    // 触摸配置（BSP 核定形态）：RST/INT = NC 纯轮询；坐标 = 显示系 400×300，
    // 无 swap/mirror。
    const esp_lcd_touch_config_t tp_cfg = {
        .x_max = RLCD_TOUCH_X_MAX,
        .y_max = RLCD_TOUCH_Y_MAX,
        .rst_gpio_num = RLCD_TOUCH_RST_GPIO,
        .int_gpio_num = RLCD_TOUCH_INT_GPIO,
        .levels = {.reset = 0, .interrupt = 0},
        .flags = {.swap_xy = 0, .mirror_x = 0, .mirror_y = 0},
        .process_coordinates = nullptr,
    };
    const esp_err_t ret = esp_lcd_touch_new_i2c_cst836u(g_io, &tp_cfg, &g_touch);
    if (ret != ESP_OK || g_touch == nullptr) {
        ESP_LOGE(TAG, "CST836U 初始化失败: %s（芯片无响应？触摸降级不可用）",
                 esp_err_to_name(ret));
        esp_lcd_panel_io_del(g_io);
        g_io = nullptr;
        return false;
    }

    // 轮询任务：PSRAM 栈（内部 RAM 稳态洼地纪律，工单 37/38）；失败不静默。
    const BaseType_t ok = xTaskCreatePinnedToCoreWithCaps(
        TouchPollTask, "touch_poll", kTaskStackBytes, nullptr, kTaskPriority, nullptr, 0,
        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (ok != pdPASS) {
        ESP_LOGE(TAG, "触摸轮询任务创建失败（internal free=%u psram free=%u）",
                 static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
                 static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)));
        return false;
    }
    ESP_LOGI(TAG, "触摸输入层就绪（CST836U @0x15 轮询 %d/%dms prio=%u，手势→键语义映射见 "
                  "touch_gesture_model.h）",
             TouchPollPolicy::kIdlePollPeriodMs,
             TouchPollPolicy::kActivePollPeriodMs,
             static_cast<unsigned>(kTaskPriority));
    return true;
}

}  // namespace host
}  // namespace rlcd_ui

#else  // !CONFIG_RLCD_BOARD_HAS_TOUCH

namespace rlcd_ui {
namespace host {

// A 板空壳：caps.touch=false 时板级构造期不会调用（if constexpr 剔除），
// 本桩仅为链接完整性存在（零调用零开销）。
bool InitializeTouchInput(i2c_master_bus_handle_t bus,
                          std::function<void()> notify_user_activity) {
    (void)bus;
    (void)notify_user_activity;
    return false;
}

}  // namespace host
}  // namespace rlcd_ui

#endif  // CONFIG_RLCD_BOARD_HAS_TOUCH
