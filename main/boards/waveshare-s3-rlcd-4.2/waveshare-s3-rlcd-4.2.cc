#include <esp_lcd_panel_vendor.h>
#include <driver/i2c_master.h>
#include <driver/spi_common.h>
#include <esp_log.h>
#include <esp_system.h>
#include <cJSON.h>
#include <cmath>
#include <string>
#include <mutex>
#include <soc/rtc.h>
#include "custom_lcd_display.h"
#include "wifi_board.h"
#include "application.h"
#include "button.h"
#include "config.h"
#include "codecs/box_audio_codec.h"
#include "wifi_station.h"
#include "mcp_server.h"
#include "lvgl.h"
#include "managers/sensor_manager.h"
#include "managers/sdcard_manager.h"
#include "managers/media_resource_bridge_board.h"  // 工单 62 微轮 #2：推流第三源桥安装
#include "managers/pomodoro_manager.h"
#include "board_caps.h"  // 工单 63：板能力 caps（Kconfig 派生单一事实源，family 共享头）
#include "ui/host/touch_input.h"  // 工单 63：触摸输入层（caps.touch 板型）
#include "ui/apps/pomodoro_page.h"      // 番茄钟页 id（工单 13：工具显示路由到框架页）
#include "ui/apps/music_page.h"         // 音乐页 id（工单 15：真音乐 App，self.disp.switch 走框架路由）
#include "ui/apps/weather_model.h"      // WeatherCityOr（设备状态 JSON 汇报配置城市，v1.5 缺陷 #2）
#include "ui/apps/weather_page.h"       // 天气页 id（工单 14：self.disp.switch 走框架路由）
#include "ui/framework/ui_router.h"     // UiRouter 完整类型（host::Router() 返回指针）
#include "ui/host/device_services.h"    // LogHeapProbe（工单 25 基线归因打点）
#include "ui/host/ui_host.h"  // App 化 UI 框架：按键分发入口（工单 02）
#include "ui/host/web_config_server.h"  // WebConfig 运行期维持 WiFi 高性能档

#define TAG "waveshare_rlcd_4_2"

// 工单 63：caps = Kconfig 派生单一事实源（board_caps.h 头注释记录了首轮
// per-variant 手写 caps 被 quoted-include 同目录优先规则遮蔽的教训——
// B 板矩阵编译 static_assert 当场抓住后重构为单一来源，漂移结构性不可能）。

class CustomBoard : public WifiBoard {
private:
    i2c_master_bus_handle_t i2c_bus_;
    Button boot_button_;
    Button user_button_;  // GPIO18 用户按键
    CustomLcdDisplay *display_;
    adc_oneshot_unit_handle_t adc1_handle;
    adc_cali_handle_t cali_handle;
    std::mutex battery_mutex_;  // 串行化 ADC 读取与静态 EMA 状态（batt_cache/MCP/legacy 并发调用）

    void InitializeI2c() {
        // I2C 总线初始化
        // 这条 I2C 总线被多个设备共享：
        // - ES8311 音频解码器
        // - ES7210 音频编码器
        // - SHTC3 温湿度传感器
        // - PCF85063 RTC 时钟
        i2c_master_bus_config_t i2c_bus_cfg = {};
        i2c_bus_cfg.i2c_port = ESP32_I2C_HOST;
        i2c_bus_cfg.sda_io_num = AUDIO_CODEC_I2C_SDA_PIN;
        i2c_bus_cfg.scl_io_num = AUDIO_CODEC_I2C_SCL_PIN;
        i2c_bus_cfg.clk_source = I2C_CLK_SRC_DEFAULT;
        i2c_bus_cfg.glitch_ignore_cnt = 7;
        i2c_bus_cfg.intr_priority = 0;
        i2c_bus_cfg.trans_queue_depth = 0;
        i2c_bus_cfg.flags.enable_internal_pullup = 1;
        ESP_ERROR_CHECK(i2c_new_master_bus(&i2c_bus_cfg, &i2c_bus_));
    }

    void InitializeSensors() {
        // 初始化传感器（使用同一条 I2C 总线）
        SensorManager::getInstance().init(i2c_bus_);
        ESP_LOGI(TAG, "传感器初始化完成");
    }

    void InitializeSdcard() {
        // 初始化 SD 卡（SDMMC 模式，板载 SD 卡槽默认引脚）
        bool ok = SdcardManager::getInstance().init();
        if (ok) {
            ESP_LOGI(TAG, "SD 卡初始化成功");
        } else {
            ESP_LOGW(TAG, "SD 卡初始化失败（可能未插卡），白噪音功能不可用");
        }
    }

    void InitializeButtons() {
        // ===== 板级按键 → UI 框架单路径分发（工单 02 建立，工单 04 同源状态机，
        // 工单 14 contract：legacy 语义回调双路径已拆除）=====
        // 只把原始按下/松开喂 rlcd_ui::host::PostRawKey → KeyStateMachine
        // （ui/framework，与模拟器同一份实现：松手短按 / 双键统一 550ms 长按
        // 长按 / 400ms 双击窗口）→ 语义事件投给框架路由：当前页 OnKey →
        // 未消费走全局兜底（BOOT 长按=回主菜单，BOOT 双击=开始/停止 AI 对话）。
        // 开机默认即主菜单、框架常驻激活，语义事件唯一来源 = 状态机，
        // 不再存在 legacy 动作分支（旧 USER 键切页/刷新/系统信息滚动已随
        // 天气站拆除；重新配网走设置页/Web 配置页/self.disp.network，
        // 系统信息走设置页 sysinfo/self.system.info，天气刷新走语音/串口/天气页）。
        // 用户活动打点挂在按下沿：任何按键交互都会唤醒省电模式。

        // BOOT 按钮（GPIO0）- 主交互键
        boot_button_.OnPressDown([this]() {
            if (display_) display_->NotifyUserActivity();  // 记录用户活动
            rlcd_ui::host::PostRawKey(rlcd_ui::Key::kBoot, /*pressed=*/true);
        });
        boot_button_.OnPressUp([]() {
            rlcd_ui::host::PostRawKey(rlcd_ui::Key::kBoot, /*pressed=*/false);
        });

        // USER 按钮（GPIO18）- 辅助功能键
        user_button_.OnPressDown([this]() {
            if (display_) display_->NotifyUserActivity();  // 记录用户活动
            rlcd_ui::host::PostRawKey(rlcd_ui::Key::kUser, /*pressed=*/true);
        });
        user_button_.OnPressUp([]() {
            rlcd_ui::host::PostRawKey(rlcd_ui::Key::kUser, /*pressed=*/false);
        });
    }

    void InitializeTouch() {
        // 工单 63：触摸输入层（caps 查询单点——A 板 kCaps.touch=false 时本
        // 分支编译期整体剔除 = 零开销零行为变化）。共享板级 I2C0 总线句柄；
        // 失败仅日志降级（按键主链路不受影响）。
        if constexpr (rlcd_board::kCaps.touch) {
            if (!rlcd_ui::host::InitializeTouchInput(i2c_bus_, [this]() {
                    if (display_) display_->NotifyUserActivity();
                })) {
                ESP_LOGW(TAG, "触摸输入层初始化失败（按键链路不受影响）");
            }
        }
    }
    void InitializeTools() {
        auto& mcp_server = McpServer::GetInstance();
        
        // ===== 系统信息工具 =====
        mcp_server.AddTool("self.system.info",
            "Get device system information (CPU, memory, battery, WiFi status).\n"
            "Use when user asks: '系统信息', 'CPU频率', '内存使用情况', '电量多少', 'system status', 'how much RAM'",
            PropertyList(),
            [this](const PropertyList&) -> ReturnValue {
                // 收集系统信息
                size_t free_heap = esp_get_free_heap_size();
                size_t total_heap = heap_caps_get_total_size(MALLOC_CAP_8BIT);
                size_t free_psram = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
                size_t total_psram = heap_caps_get_total_size(MALLOC_CAP_SPIRAM);
                
                rtc_cpu_freq_config_t cpu_freq_conf;
                rtc_clk_cpu_freq_get_config(&cpu_freq_conf);
                uint32_t cpu_freq_mhz = cpu_freq_conf.freq_mhz;
                
                int battery_level = 0;
                bool charging = false, discharging = false;
                GetBatteryLevel(battery_level, charging, discharging);
                
                auto& app = Application::GetInstance();
                const char* wifi_status = "未连接";
                if (app.GetDeviceState() != kDeviceStateStarting && 
                    app.GetDeviceState() != kDeviceStateWifiConfiguring) {
                    wifi_status = "已连接";
                }
                
                uint64_t uptime_sec = esp_timer_get_time() / 1000000;
                uint32_t uptime_hours = uptime_sec / 3600;
                uint32_t uptime_mins = (uptime_sec % 3600) / 60;
                
                int heap_percent = (int)(((total_heap - free_heap) * 100.0f) / total_heap);
                int psram_percent = total_psram > 0 ? 
                                   (int)(((total_psram - free_psram) * 100.0f) / total_psram) : 0;
                
                // 格式化为自然语言（AI 容易读出来）
                char info[512];
                snprintf(info, sizeof(info),
                         "系统运行正常。CPU频率%luMHz，已运行%lu小时%lu分钟。"
                         "内存方面，SRAM使用了%dKB，占总量%dKB的%d%%；"
                         "PSRAM使用了%dMB，占总量%dMB的%d%%。"
                         "电池电量%d%%，当前%s。WiFi%s。",
                         cpu_freq_mhz, uptime_hours, uptime_mins,
                         (total_heap - free_heap) / 1024, total_heap / 1024, heap_percent,
                         (total_psram - free_psram) / 1024 / 1024, total_psram / 1024 / 1024, psram_percent,
                         battery_level, charging ? "正在充电" : "使用电池供电",
                         wifi_status);
                
                ESP_LOGI(TAG, "AI查询系统信息");
                return std::string(info);
            });

        // ===== 天气工具（工单 12 起统一收口 ui/host/control_plane.cc） =====
        // self.weather.update / refresh / set_city 在控制面 RegisterMcpTools 注册，
        // 与串口 weather 命令同分发（spec 用户故事 43 三通道一致）。

        // ===== 配网工具 =====
        mcp_server.AddTool("self.disp.network", "重新配网", PropertyList(),
        [this](const PropertyList&) -> ReturnValue {
            EnterWifiConfigMode();
            return true;
        });

        // ===== 屏幕切换工具（语音可调用；工单 14 contract：legacy 轮换已拆除，
        // 全部经框架路由导航，与 self.ui.navigate/串口 screen 同一分发）=====
        mcp_server.AddTool(
            "self.disp.switch",
            "Switch display page to the music player, weather, or pomodoro app.\n"
            "Use when user says: '切到音乐页', '打开天气页', '切换屏幕', '打开番茄钟页面', 'switch screen'.\n"
            "Prefer self.ui.navigate for general page navigation.\n"
            "Args:\n"
            "  `mode`: 'music' | 'weather' | 'pomodoro'",
            PropertyList({
                Property("mode", kPropertyTypeString, std::string("music"))
            }),
            [this](const PropertyList& properties) -> ReturnValue {
                auto* router = rlcd_ui::host::Router();
                if (router == nullptr) {
                    return std::string("UI 框架未初始化，无法切换页面");
                }

                auto mode = properties["mode"].value<std::string>();

                // 统一小写判断
                for (auto& ch : mode) {
                    if (ch >= 'A' && ch <= 'Z') {
                        ch = static_cast<char>(ch - 'A' + 'a');
                    }
                }

                if (display_) {
                    display_->NotifyUserActivity();
                }

                // 音乐页 = 工单 15 真音乐 App（双源：本地 SD + AI 推流歌词；
                // 槽位 id "music" 不变，AI/串口无感知）
                if (mode == "music") {
                    router->NavigateTo(rlcd_ui::MusicPage::kPageId);
                    return std::string("已切换到音乐页");
                }
                if (mode == "weather") {
                    router->NavigateTo(rlcd_ui::WeatherPage::kPageId);
                    return std::string("已切换到天气页");
                }
                if (mode == "pomodoro") {
                    router->NavigateTo(rlcd_ui::PomodoroPage::kPageId);
                    return std::string("已切换到番茄钟页");
                }
                return std::string("参数 mode 无效，请使用 music/weather/pomodoro");
            }
        );

        // ===== 番茄钟工具 =====
        mcp_server.AddTool("self.pomodoro.start",
            "Start a countdown timer with optional white noise from SD card.\n"
            "Use when user says: '开始番茄钟', '专注25分钟', '倒计时10分钟', 'start pomodoro', '番茄工作法'\n"
            "Args:\n"
            "  `minutes`: Countdown duration in minutes (default 25, range 1-120)\n"
            "  `white_noise`: Whether to play white noise from SD card (default true)",
            PropertyList({
                Property("minutes", kPropertyTypeInteger, 1, 120),
                Property("white_noise", kPropertyTypeBoolean)
            }),
            [this](const PropertyList& properties) -> ReturnValue {
                int minutes = 25;
                bool noise = true;
                
                // 安全获取参数（带默认值）
                try { minutes = properties["minutes"].value<int>(); } catch (...) { minutes = 25; }
                try { noise = properties["white_noise"].value<bool>(); } catch (...) { noise = true; }

                if (minutes < 1) minutes = 1;
                if (minutes > 120) minutes = 120;

                auto& pomo = PomodoroManager::getInstance();
                bool ok = pomo.start(minutes, noise);
                
                // 自动跳转到番茄钟页（工单 13 决策：与旧 SwitchToPomodoroPage 行为对齐）。
                // 走 UiRouter 投递入口（协议线程 → UI 线程执行），
                // 屏幕最终呈现的就是框架番茄钟页。
                if (ok) {
                    if (display_) {
                        display_->NotifyUserActivity();
                    }
                    auto* router = rlcd_ui::host::Router();
                    if (router) {
                        router->NavigateTo(rlcd_ui::PomodoroPage::kPageId);
                    }
                }

                if (ok) {
                    char buf[128];
                    snprintf(buf, sizeof(buf), 
                             "番茄钟已启动：%d 分钟倒计时，白噪音%s",
                             minutes, noise ? "已开启" : "已关闭");
                    return std::string(buf);
                }
                return std::string("番茄钟启动失败");
            });

        mcp_server.AddTool("self.pomodoro.stop",
            "Stop the current Pomodoro timer and white noise.\n"
            "Use when user says: '停止番茄钟', '结束专注', 'stop pomodoro', '不专注了'",
            PropertyList(),
            [](const PropertyList&) -> ReturnValue {
                auto& pomo = PomodoroManager::getInstance();
                if (pomo.getState() == PomodoroManager::IDLE) {
                    return std::string("番茄钟当前没有在运行");
                }
                pomo.stop();
                
                // 工单 13 决策：若用户正停留在框架番茄钟页 → 返回上一页
                //（工单 14 起返回栈为空时宿主回调自动回主菜单）；
                // 不在番茄钟页则不打扰当前画面。
                auto* router = rlcd_ui::host::Router();
                if (router && std::string(router->GetCurrentPageId()) ==
                                  rlcd_ui::PomodoroPage::kPageId) {
                    router->GoBack();
                }
                return std::string("番茄钟已停止");
            });

        mcp_server.AddTool("self.pomodoro.status",
            "Get current Pomodoro timer status.\n"
            "Use when user asks: '番茄钟状态', '还剩多少时间', '专注了多久', 'pomodoro status'",
            PropertyList(),
            [](const PropertyList&) -> ReturnValue {
                auto& pomo = PomodoroManager::getInstance();
                auto state = pomo.getState();
                if (state == PomodoroManager::IDLE) {
                    return std::string("番茄钟当前未运行。你可以说「开始番茄钟」来启动。");
                }

                char buf[256];
                snprintf(buf, sizeof(buf),
                         "番茄钟状态：%s，剩余 %s，共设定 %d 分钟",
                         pomo.getStateText().c_str(),
                         pomo.getRemainingTimeStr().c_str(),
                         pomo.getMinutes());
                return std::string(buf);
            });

        mcp_server.AddTool("self.pomodoro.pause",
            "Pause or resume the current Pomodoro timer.\n"
            "Use when user says: '暂停番茄钟', '继续番茄钟', 'pause pomodoro', 'resume'",
            PropertyList(),
            [](const PropertyList&) -> ReturnValue {
                auto& pomo = PomodoroManager::getInstance();
                auto state = pomo.getState();
                if (state == PomodoroManager::IDLE) {
                    return std::string("番茄钟当前未运行，无法暂停");
                }
                pomo.togglePause();
                return pomo.getState() == PomodoroManager::PAUSED 
                    ? std::string("番茄钟已暂停") 
                    : std::string("番茄钟已恢复");
            });

    }

    void InitializeLcdDisplay() {
        spi_display_config_t spi_config = {};
        spi_config.mosi = RLCD_MOSI_PIN;
        spi_config.scl = RLCD_SCK_PIN;
        spi_config.dc = RLCD_DC_PIN;
        spi_config.cs = RLCD_CS_PIN;
        spi_config.rst = RLCD_RST_PIN;
        display_ = new CustomLcdDisplay(NULL, NULL, RLCD_WIDTH, RLCD_HEIGHT,
            DISPLAY_OFFSET_X, DISPLAY_OFFSET_Y,
            DISPLAY_MIRROR_X, DISPLAY_MIRROR_Y, DISPLAY_SWAP_XY, spi_config);
        
        // 启动后台数据更新任务（框架重绘心跳/NTP/日程提醒/音乐页数据，
        // 见 data_update_task.cc 头注释）
        display_->StartDataUpdateTask();
    }

    // 电池 ADC 懒初始化 + 单次读取（返回 true 才写出有效 *mv）。
    // 工单 35 round5：全程互斥串行化。DataUpdateTask 首循环与主菜单状态栏首刷
    // （UI 线程）会在开机 ~4s 窗口并发进入：无锁时两任务对同一 function-static
    // handle 并发 adc_oneshot_new_unit/curve-fitting cali/read → 真机实测挂死
    // （menu Build 卡 statusbar 段）。
    // 工单 51（审计 D-04）：每步错误检查——初始化期任一步失败即释放已取得资源
    // 并永久置败（旧实现校准失败时每次调用重复 new_unit 泄漏资源）；读取期
    // 任一步失败返回 false，无效读数不再以 0 进 EMA（假低电量根因）。
    bool BatteryReadVoltageMv(int* mv) {
        static std::mutex adc_mtx;
        std::lock_guard<std::mutex> adc_lk(adc_mtx);
        static bool initialized = false;
        static bool init_failed = false;
        static adc_oneshot_unit_handle_t adc_handle = NULL;
        static adc_cali_handle_t cali_handle = NULL;
        if (!initialized && !init_failed) {
            adc_oneshot_unit_init_cfg_t init_config = {
                .unit_id = ADC_UNIT_1,
            };
            esp_err_t err = adc_oneshot_new_unit(&init_config, &adc_handle);
            if (err == ESP_OK) {
                adc_oneshot_chan_cfg_t ch_config = {
                    .atten = ADC_ATTEN_DB_12,
                    .bitwidth = ADC_BITWIDTH_12,
                };
                err = adc_oneshot_config_channel(adc_handle, ADC_CHANNEL_3, &ch_config);
            }
            if (err == ESP_OK) {
                adc_cali_curve_fitting_config_t cali_config = {
                    .unit_id = ADC_UNIT_1,
                    .atten = ADC_ATTEN_DB_12,
                    .bitwidth = ADC_BITWIDTH_12,
                };
                err = adc_cali_create_scheme_curve_fitting(&cali_config, &cali_handle);
            }
            if (err == ESP_OK) {
                initialized = true;
            } else {
                ESP_LOGE(TAG, "电池 ADC 初始化失败: %s（不再重试）", esp_err_to_name(err));
                if (cali_handle != NULL) {
                    adc_cali_delete_scheme_curve_fitting(cali_handle);
                    cali_handle = NULL;
                }
                if (adc_handle != NULL) {
                    adc_oneshot_del_unit(adc_handle);
                    adc_handle = NULL;
                }
                init_failed = true;
            }
        }
        if (!initialized) {
            return false;
        }
        int raw_value = 0;
        int raw_voltage = 0;
        if (adc_oneshot_read(adc_handle, ADC_CHANNEL_3, &raw_value) != ESP_OK) {
            return false;
        }
        if (adc_cali_raw_to_voltage(cali_handle, raw_value, &raw_voltage) != ESP_OK) {
            return false;
        }
        *mv = raw_voltage * 3;  // 分压电阻比例
        return true;
    }

    uint8_t BatterygetPercent() {
        std::lock_guard<std::mutex> lock(battery_mutex_);
        // 静态变量用于指数移动平均（EMA）滤波，消除 ADC 噪声导致的电量漂移
        static float ema_voltage = 0.0f;    // 平滑后的电压值
        static bool ema_initialized = false;
        static int last_percent = 0;        // 工单 51：采样全失败期间保持上次值
        const float alpha = 0.1f;           // 平滑系数：越小越平滑（0.1 ≈ 约 10 次采样才能跟上真实变化）

        // 采样 10 次，仅对有效读数取平均（减少瞬时噪声；失败读数不进平均）
        long sum = 0;
        int valid_count = 0;
        for (uint8_t i = 0; i < 10; i++) {
            int mv = 0;
            if (BatteryReadVoltageMv(&mv)) {
                sum += mv;
                ++valid_count;
            }
        }
        if (valid_count > 0) {
            const int voltage = static_cast<int>(sum / valid_count);
            // EMA 滤波：new_value = alpha * 当前值 + (1-alpha) * 历史值
            if (!ema_initialized) {
                ema_voltage = (float)voltage;
                ema_initialized = true;
            } else {
                ema_voltage = alpha * (float)voltage + (1.0f - alpha) * ema_voltage;
            }

            int smoothed = (int)(ema_voltage + 0.5f);  // 四舍五入
            // 电压→百分比映射（抛物线拟合）
            int percent = (-1 * smoothed * smoothed + 9016 * smoothed - 19189000) / 10000;
            percent = (percent > 100) ? 100 : (percent < 0) ? 0 : percent;
            last_percent = percent;
        }
        return (uint8_t)last_percent;
    }

public:
    CustomBoard() : boot_button_(BOOT_BUTTON_GPIO), user_button_(USER_BUTTON_GPIO) {    
        // 工单 25：boot 基线归因打点（HeapProbe 系列日志，做差=各阶段稳态增量）
        rlcd_ui::host::LogHeapProbe("board_ctor_begin");
        // 工单 62 微轮 #2：推流第三源桥安装（纯函数指针写入，惰性解析单例，
        // 早于任何播放路径；未安装时 application.cc 回落原直通 = 其他板零回归）
        rlcd_media_shared::InstallBoardMediaBridges();
        InitializeI2c();
        InitializeSensors();  // 在 I2C 初始化后立即初始化传感器
        InitializeSdcard();   // SD 卡初始化（白噪音播放需要）
        InitializeButtons();     
        InitializeTouch();  // 工单 63：触摸输入层（caps.touch 板型；A 板编译期剔除）
        rlcd_ui::host::LogHeapProbe("board_hw_done");
        InitializeTools();
        rlcd_ui::host::LogHeapProbe("board_mcp_tools_done");
        InitializeLcdDisplay();
        rlcd_ui::host::LogHeapProbe("board_display_ui_done");
    }

    virtual AudioCodec* GetAudioCodec() override {
        static BoxAudioCodec audio_codec(
            i2c_bus_, 
            AUDIO_INPUT_SAMPLE_RATE, 
            AUDIO_OUTPUT_SAMPLE_RATE,
            AUDIO_I2S_GPIO_MCLK, 
            AUDIO_I2S_GPIO_BCLK, 
            AUDIO_I2S_GPIO_WS, 
            AUDIO_I2S_GPIO_DOUT, 
            AUDIO_I2S_GPIO_DIN,
            AUDIO_CODEC_PA_PIN, 
            AUDIO_CODEC_ES8311_ADDR, 
            AUDIO_CODEC_ES7210_ADDR, 
            AUDIO_INPUT_REFERENCE);
        return &audio_codec;
    }

    virtual Display* GetDisplay() override {
        return display_;
    }

    virtual bool GetBatteryLevel(int &level, bool& charging, bool& discharging) override {
        charging = false;
        discharging = !charging;
        level = (int)BatterygetPercent();
        return true;
    }

    // WebConfig HTTP 服务运行期保持 WiFi PERFORMANCE，避免语音结束/空闲切换
    // 回 LOW_POWER（1024ms listen_interval）导致手机刷新配置页卡顿。
    virtual void SetPowerSaveLevel(PowerSaveLevel level) override {
        if (level != PowerSaveLevel::PERFORMANCE &&
            rlcd_ui::host::WebConfigServer::Instance().IsRunning()) {
            level = PowerSaveLevel::PERFORMANCE;
        }
        WifiBoard::SetPowerSaveLevel(level);
    }

    // v1.5 缺陷 #2：在设备状态 JSON 中透出用户配置的天气城市与当前实况摘要，
    // 让云端 LLM 在调用 self.get_device_status 时即可知晓配置城市（配合
    // self.weather.get MCP 工具形成双保险，避免城市漂移回默认/历史城市）。
    virtual std::string GetDeviceStatusJson() override {
        std::string base = WifiBoard::GetDeviceStatusJson();
        cJSON* root = cJSON_Parse(base.c_str());
        if (root == nullptr) {
            return base;
        }
        const std::string city = rlcd_ui::WeatherCityOr(rlcd_ui::host::DeviceSettings());
        cJSON* weather = cJSON_CreateObject();
        cJSON_AddStringToObject(weather, "city", city.c_str());
        const rlcd_ui::WeatherNow now = rlcd_ui::host::DeviceWeather()->GetNow();
        if (now.valid && (now.city.empty() || now.city == city)) {
            if (!now.text.empty()) {
                cJSON_AddStringToObject(weather, "text", now.text.c_str());
            }
            if (!std::isnan(now.temp_c)) {
                cJSON_AddNumberToObject(weather, "temperature",
                                        static_cast<int>(std::lroundf(now.temp_c)));
            }
        }
        cJSON_AddItemToObject(root, "weather", weather);
        char* str = cJSON_PrintUnformatted(root);
        std::string result = (str != nullptr) ? std::string(str) : base;
        if (str != nullptr) {
            cJSON_free(str);
        }
        cJSON_Delete(root);
        return result;
    }
};

DECLARE_BOARD(CustomBoard);
