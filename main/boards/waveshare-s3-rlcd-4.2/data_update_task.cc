// 数据更新后台任务（工单 15 contract：legacy 页面喂数路径全部拆除）
//
// 本任务是与页面无关的全局后台职责集合，周期性执行：
// - App 化 UI 框架重绘心跳（1Hz / 省电 0.2Hz 投递 OnRedraw，工单 02）
// - 时间同步触发（SNTP 执行/结果日志收敛在 managers/time_sync.h，工单 20）
//   + NTP 指数退避重试 + 时间跳变保护（篡改检测 → RTC 恢复）
// - 日程到点提醒（工单 10：Alert 弹窗+提示音，提醒后不删除条目）
// - 电池采样 + 全局低电量弹窗显隐 + 提示音（放电 <20% 弹出，回升 ≥25% 或充电隐藏）
// - AI 状态变化 → 用户活动打点（防语音会话期间误入省电模式）
// - 省电模式检测（5 分钟无活动 → 刷新降频 1s→5s）
//
// 框架页面的周期内容（时钟/倒计时/播放进度等）不经本任务写标签——只投递
// OnRedraw 心跳，页面在 OnRedraw 里自取数据自绘（Page↔Services 接缝契约）。

#include "custom_lcd_display.h"

#include <cmath>
#include <cstring>
#include <sys/time.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <esp_log.h>

#include "application.h"
#include "board.h"
#include "assets/lang_config.h"
#include "managers/sensor_manager.h"
#include "managers/time_sync.h"         // 时间同步单一职责点（工单 20）
#include "managers/timezone_config.h"  // 时区 NVS 优先应用（工单 07）
#include "ui/apps/calendar_model.h"    // 日程时间窗判定（工单 10，与月历页同一契约）
#include "ui/host/device_services.h"   // DeviceCalendar()（NVS JSON 日程存储）
#include "ui/host/ui_host.h"  // App 化 UI 框架：周期重绘投递（工单 02）

static const char *TAG = "DataUpdate";

void CustomLcdDisplay::StartDataUpdateTask() {
    // 天气直连由 QWeatherClient 后台任务自治（工单 12：30 分钟周期 + 手动
    // 触发，框架天气页经 WeatherProvider 读同一缓存）。

    // 工单 25：栈 8KB → 5KB。实测依据（heapstat 栈历史高水位，s2 会话覆盖
    // boot/月历进出/分钟 tick/NVS/Settings 全路径）：用量峰值 2144B、余量 6048B；
    // 5120 仍留 ≥2.9KB 余量（>58%）。历史：16KB → 8KB（工单 19 前）→ 5KB（本票）。
    // 工单 14：任务名随 legacy 天气站拆除更换为短名（旧名 17 字符超 FreeRTOS
    // configMAX_TASK_NAME_LEN=16 上限，曾让按名查任务的工具触发断言）。
    // 优先级保持较低，避免与语音收发实时链路抢占 CPU
    xTaskCreate(DataUpdateTask, "ui_data_update", 5120, this, 2, &update_task_handle_);
}

void CustomLcdDisplay::DataUpdateTask(void *arg) {
    CustomLcdDisplay *self = (CustomLcdDisplay *)arg;
    // 墙钟时间是否有效（NTP 真同步 / RTC 恢复 / server_time 回退任一来源，
    // 判据 = time_sync::IsWallClockValid，与改造前年份检查一致，工单 20）。
    // 注意语义不是"NTP 已同步"——真实 NTP 结果由 time_sync 职责点单点记录/输出。
    bool time_valid = false;

    // NTP 指数退避重试参数（退避序列常量收敛在 time_sync.h 纯判定段，宿主可测）
    int ntp_retry_count = 0;
    const int NTP_MAX_RETRIES = 5;            // 最多重试 5 次后放弃
    uint32_t ntp_retry_delay_ms = rlcd_board::time_sync::kInitialRetryBackoffMs;  // 1s 起每次翻倍
    uint32_t ntp_last_sync_ms = 0;            // 时间转有效的锚点（用于 24 小时周期重校准）
    const uint32_t NTP_RESYNC_INTERVAL = 24 * 60 * 60 * 1000;  // 24 小时（毫秒）

    // 电池电量变化很慢，降频采样可显著减轻 ADC 和 UI 刷新压力
    const uint32_t BATTERY_POLL_INTERVAL = 10 * 1000;           // 每 10 秒采样一次
    uint32_t last_battery_poll_ms = 0;
    int cached_battery_level = 0;
    bool cached_charging = false, cached_discharging = false;
    bool battery_cached = false;

    // 等待一会让系统启动完成
    vTaskDelay(pdMS_TO_TICKS(3000));

    // 记录进入 idle 的时刻，用于"连续 idle 足够久才发网络请求"的保护
    uint32_t idle_since_ms = 0;

    // 初始化活动时间（系统启动算一次活动）
    self->last_activity_ms_ = xTaskGetTickCount() * portTICK_PERIOD_MS;

    // 用于日程到点提醒检查的时间信息（在锁外使用）
    struct tm timeinfo;

    // 时区设置只需初始化一次，避免每秒 setenv/tzset 带来的系统开销。
    // 优先用户设置（NVS ui/timezone，设置页/MCP/串口可改，工单 07），
    // 未设置时回退编译期默认 TIMEZONE_STRING（行为与改造前一致）。
    rlcd_board::ApplyTimezoneEnv();

    while (1) {
        auto& app = Application::GetInstance();
        DeviceState ds = app.GetDeviceState();

        // 判断网络是否已连接（必须不是 starting、配网、未知等前期状态）
        bool network_connected = (ds != kDeviceStateStarting &&
                                  ds != kDeviceStateWifiConfiguring &&
                                  ds != kDeviceStateUnknown);

        uint32_t now_ms = xTaskGetTickCount() * portTICK_PERIOD_MS;
        const bool in_audio_session = (ds == kDeviceStateConnecting ||
                                       ds == kDeviceStateListening ||
                                       ds == kDeviceStateSpeaking);

        // App 化 UI 框架重绘心跳（工单 02）：投递 OnRedraw（经
        // Application::Schedule 回主循环持锁执行）；无活动页面时内部短路。
        rlcd_ui::host::RequestRedraw();

        // ===== 连续 idle 计时 =====
        // NTP / 天气等网络请求必须在"连续 idle 超过 N 秒"后才发，
        // 防止刚开机或刚结束对话就发 HTTPS 请求，和下一次唤醒撞车导致首句卡顿
        const uint32_t IDLE_GUARD_MS = 5000;  // 连续 idle 至少 5 秒才允许网络请求
        if (ds == kDeviceStateIdle) {
            if (idle_since_ms == 0) {
                idle_since_ms = now_ms;
            }
        } else {
            idle_since_ms = 0;  // 非 idle 立刻重置
        }
        bool idle_long_enough = (idle_since_ms > 0 && (now_ms - idle_since_ms >= IDLE_GUARD_MS));

        // ===== NTP 时间同步（执行与结果日志收敛在 time_sync 职责点，工单 20）=====
        // 仅在连续 idle 足够久后同步，避免与 AI 对话抢网络/内存
        if (network_connected && idle_long_enough) {
            bool should_sync = false;

            if (!time_valid && ntp_retry_count < NTP_MAX_RETRIES) {
                // 首次同步：时间尚未有效且未超过最大重试次数
                should_sync = true;
            } else if (time_valid && ntp_last_sync_ms > 0 &&
                       (now_ms - ntp_last_sync_ms > NTP_RESYNC_INTERVAL)) {
                // 定期校准：时间已有效但超过 24 小时，重新同步一次
                ESP_LOGI(TAG, "距上次时间校准已超过 24 小时，触发重同步...");
                should_sync = true;
            }

            if (should_sync) {
                // SNTP 全序列 + 结果日志（"NTP 同步成功/失败"）由 time_sync 单点
                // 输出，本层不再复述结果、不再产生矛盾日志（工单 19 观察 2）。
                // 与其它触发点并发时职责点内部串行化。
                rlcd_board::time_sync::SyncNow();

                // 重试与门控判据 = "时间是否有效"（与改造前年份检查同一判据，
                // 任一来源；语义上不再冒充"NTP 同步成功"——工单 22 观察 1）
                time_t now_check;
                struct tm check_info;
                time(&now_check);
                localtime_r(&now_check, &check_info);
                if (rlcd_board::time_sync::IsWallClockValid(check_info)) {
                    time_valid = true;
                    ntp_retry_count = 0;           // 重置重试计数
                    ntp_retry_delay_ms = rlcd_board::time_sync::kInitialRetryBackoffMs;
                    ntp_last_sync_ms = now_ms;     // 记录 24h 重校准锚点
                    self->last_min_ = -1;          // 强制刷新 UI
                    time(&self->last_valid_epoch_);
                } else {
                    ntp_retry_count++;
                    // 调度日志（下次何时重试）；同步结果本身见 TimeSync 职责点输出
                    ESP_LOGW(TAG, "时间仍无效（年份=%d），第 %d/%d 次，%d 秒后重试",
                             check_info.tm_year + 1900, ntp_retry_count, NTP_MAX_RETRIES,
                             (int)(ntp_retry_delay_ms / 1000));
                    // 指数退避等待后再继续循环
                    vTaskDelay(pdMS_TO_TICKS(ntp_retry_delay_ms));
                    ntp_retry_delay_ms =
                        rlcd_board::time_sync::NextRetryBackoffMs(ntp_retry_delay_ms);

                    if (ntp_retry_count >= NTP_MAX_RETRIES) {
                        ESP_LOGE(TAG, "重试 %d 次后时间仍无效，放弃重试（沿用 RTC/回退时间）", NTP_MAX_RETRIES);
                    }
                }
            }
        }

        // ===== 时间获取（在锁外也需要用，所以先获取）=====
        time_t now;
        time(&now);
        localtime_r(&now, &timeinfo);

        // 记录本轮是否分钟变了（日程到点提醒检查也要用）
        bool minute_changed = (timeinfo.tm_min != self->last_min_);

        // ===== 分钟锚点更新 + 时间跳变保护 =====
        {
            DisplayLockGuard lock(self);

            // 时间跳变保护：时间转有效后，如果系统 epoch 被外部改了（偏差>2小时），
            // 从硬件 RTC 恢复正确时间
            if (time_valid && self->last_valid_epoch_ > 0) {
                long drift = (long)(now - self->last_valid_epoch_);
                // 正常每秒循环 drift ≈ 1s，如果绝对值 > 7200s（2小时），肯定异常
                if (drift < -7200 || drift > 7200) {
                    ESP_LOGW(TAG, "系统时间被篡改（偏差 %ld 秒），从 RTC 恢复", drift);
                    // 工单 51（审计 D-04）：RTC 读取结果必查——失败不应用未初始化
                    // tm；RTC 固定存 UTC，还原用 TimegmUtc（旧 mktime 按当前用户
                    // 时区解释编译期默认时区的本地时间，非默认时区下恢复即偏移）
                    struct tm rtc_tm = {};
                    if (SensorManager::getInstance().getRtcTime(&rtc_tm)) {
                        time_t rtc_epoch = rlcd_board::time_sync::TimegmUtc(rtc_tm);
                        if (rtc_epoch > 1700000000) {
                            struct timeval tv = { .tv_sec = rtc_epoch, .tv_usec = 0 };
                            settimeofday(&tv, NULL);
                            time(&now);
                            localtime_r(&now, &timeinfo);
                            self->last_min_ = -1;
                            minute_changed = true;  // 时间恢复后强制触发
                            ESP_LOGI(TAG, "已从 RTC 恢复: %02d:%02d", timeinfo.tm_hour, timeinfo.tm_min);
                        }
                    } else {
                        ESP_LOGW(TAG, "RTC 读取失败（I2C），本次不恢复");
                    }
                }
                self->last_valid_epoch_ = now;
            }

            // 分钟锚点（legacy 音乐页时钟已随工单 15 拆除；框架页面的时钟由
            // 各页面 OnRedraw/tick 自绘，这里只维护 last_min_ 供日程提醒判分钟变化）
            if (minute_changed) {
                self->last_min_ = timeinfo.tm_min;
                ESP_LOGI(TAG, "时间已更新: %02d:%02d, %d日",
                         timeinfo.tm_hour, timeinfo.tm_min, timeinfo.tm_mday);
            }
        }  // DisplayLockGuard 自动释放

        // ===== 日程到点提醒（工单 10：替代旧备忘闹钟；锁外执行，避免长时间持锁）=====
        // 触发语义对齐旧 memo 闹钟：时间有效 + 每分钟匹配 HH:MM → Alert 弹窗+提示音。
        // 关键差异（工单 10 决策，Comments 记录）：日程是持久数据，提醒后**不删除**
        // 条目（旧 memo 是"提醒即删"的一次性闹钟语义）。
        // 本任务独立于 UI 页面框架：任意页面下提醒同样生效（声音 + Alert 文案
        // 经 ChatFeed 桥接进对话页；月历页底部条同时以反白显示该条目）。
        if (minute_changed && time_valid) {
            const rlcd_ui::CalendarNow cn = rlcd_ui::CalendarNow::FromTm(timeinfo);
            std::string due_text;
            for (const auto& ev : rlcd_ui::host::DeviceCalendar()->List()) {
                if (rlcd_ui::CalendarModel::IsDue(ev, cn)) {
                    if (!due_text.empty()) due_text += "；";
                    due_text += ev.content;
                }
            }
            if (!due_text.empty()) {
                // 时间跳变防重：同一绝对分钟只触发一次（NTP 回拨/循环重入不重复弹窗）
                static long long last_due_stamp = -1;
                const long long stamp =
                    static_cast<long long>(rlcd_ui::CalendarModel::ToMinutes(cn));
                if (stamp != last_due_stamp) {
                    last_due_stamp = stamp;
                    char alert_buf[192];
                    snprintf(alert_buf, sizeof(alert_buf), "日程提醒: %s", due_text.c_str());
                    ESP_LOGI(TAG, "🔔 %s", alert_buf);
                    app.Alert("提醒", alert_buf, "happy", Lang::Sounds::OGG_POPUP);
                }
            }
        }

        // ===== 电池采样 + 全局低电量弹窗 + AI 状态活动打点 =====
        // （legacy 音乐页的温湿度/电池图标/WiFi 图标/AI 文案喂数已随工单 15 拆除；
        //   框架页面的状态呈现归各页面自身，经 Page↔Services 接缝自取）
        {
            DisplayLockGuard lock(self);
            static uint32_t last_noncritical_ui_update_ms = 0;
            const bool allow_noncritical_update =
                !in_audio_session ||
                last_noncritical_ui_update_ms == 0 ||
                (now_ms - last_noncritical_ui_update_ms >= 5000);

            // 对话期间将非关键 UI/传感器刷新降频到 5 秒一次，避免与语音链路抢占 CPU
            if (allow_noncritical_update) {
                last_noncritical_ui_update_ms = now_ms;

                // 电池状态采样（降频 + 变化更新；低电量弹窗数据源）
                auto& board = Board::GetInstance();
                if (!battery_cached || last_battery_poll_ms == 0 ||
                    (now_ms - last_battery_poll_ms >= BATTERY_POLL_INTERVAL)) {
                    int level = 0;
                    bool charging = false, discharging = false;
                    if (board.GetBatteryLevel(level, charging, discharging)) {
                        cached_battery_level = level;
                        cached_charging = charging;
                        cached_discharging = discharging;
                        battery_cached = true;
                        last_battery_poll_ms = now_ms;
                    }
                }

                if (battery_cached) {
                    // 低电量提醒（全局弹窗，浮于框架页面之上，compat_ui.cc）：
                    // - 放电且低于 20% 时显示弹窗并播一次提示音
                    // - 回升到 25% 及以上（或进入充电）后隐藏，避免 19/20% 抖动反复闪烁
                    static bool low_battery_popup_visible = false;
                    const bool should_show_low_battery = (!cached_charging && cached_discharging && cached_battery_level < 20);
                    const bool should_hide_low_battery = (cached_charging || !cached_discharging || cached_battery_level >= 25);
                    if (self->low_battery_popup_) {
                        if (!low_battery_popup_visible && should_show_low_battery) {
                            lv_obj_remove_flag(self->low_battery_popup_, LV_OBJ_FLAG_HIDDEN);
                            app.PlaySound(Lang::Sounds::OGG_LOW_BATTERY);
                            low_battery_popup_visible = true;
                        } else if (low_battery_popup_visible && should_hide_low_battery) {
                            lv_obj_add_flag(self->low_battery_popup_, LV_OBJ_FLAG_HIDDEN);
                            low_battery_popup_visible = false;
                        }
                    }
                }
            }

            // AI 状态变化 → 用户活动打点（对话/聆听/播报期间不误入省电降频）
            static DeviceState last_ds = kDeviceStateUnknown;
            if (ds != last_ds) {
                if (ds == kDeviceStateListening || ds == kDeviceStateSpeaking ||
                    ds == kDeviceStateConnecting) {
                    self->NotifyUserActivity();
                }
                last_ds = ds;
            }
        }  // DisplayLockGuard 自动释放

        // ===== 省电模式检测 =====
        // 5 分钟无活动（无按钮、无 AI 对话）时进入省电模式，降低刷新频率
        // 注意：必须重新取当前时间，因为 NotifyUserActivity() 可能在本轮循环中
        // 被 AI 状态变化触发过，如果用循环开头的 now_ms 会导致 uint32 溢出
        {
            uint32_t check_ms = xTaskGetTickCount() * portTICK_PERIOD_MS;
            uint32_t activity_ms = self->last_activity_ms_;
            if (!self->power_saving_ && activity_ms > 0 && check_ms >= activity_ms) {
                if (check_ms - activity_ms > self->IDLE_TIMEOUT_MS) {
                    self->power_saving_ = true;
                    ESP_LOGI(TAG, "⚡ 5 分钟无活动，进入省电模式（刷新间隔 %d 秒 → %d 秒）",
                             self->NORMAL_REFRESH_MS / 1000, self->SAVING_REFRESH_MS / 1000);
                }
            }
        }

        // 动态刷新间隔：正常 1 秒，省电 5 秒
        int delay_ms = self->power_saving_ ? self->SAVING_REFRESH_MS : self->NORMAL_REFRESH_MS;
        vTaskDelay(pdMS_TO_TICKS(delay_ms));
    }
}
