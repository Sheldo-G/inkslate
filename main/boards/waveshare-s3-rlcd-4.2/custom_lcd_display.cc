// CustomLcdDisplay 核心类
//
// 负责：
// - 构造/析构（初始化 RLCD 驱动 + LVGL + 兼容占位层 + UI 框架）
// - LVGL flush 回调（RGB565 → 1-bit 转换，按帧批处理整屏推送）
// - AI 消息适配（重写小智的 SetChatMessage / SetEmotion / ClearChatMessages：
//   桥接进框架对话页数据流 ChatFeed，工单 15 起无 legacy 控件消费者）
// - AI 推流音乐适配（SetMusicInfo/SetMusicLyric/SetMusicProgress → MusicFeed
//   桥接缓存，框架音乐页推流视图轮询呈现，工单 15）
// - 音乐推流进出（SwitchToMusicPage / SwitchToWeatherPage → 统一路由）
// - 基类方法重写（UpdateStatusBar / SetTheme）
//
// 其他功能拆分到独立文件：
//   rlcd_driver.cc        - RLCD 硬件驱动
//   compat_ui.cc          - 基类占位控件 + 全局低电量弹窗
//   data_update_task.cc   - 后台数据更新任务

#include <vector>
#include <string>
#include <cstring>
#include <ctime>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <esp_log.h>
#include <esp_err.h>
#include <esp_timer.h>
#include "custom_lcd_display.h"
#include "lcd_display.h"
#include "esp_lvgl_port.h"
#include "settings.h"
#include "config.h"
#include "board.h"
#include "application.h"
#include "lvgl_theme.h"
#include "ui/apps/chat_model.h"           // 情绪中文映射（与对话页同一契约实现）
#include "ui/apps/music_page.h"           // 音乐页 kPageId/视图查询（推流进出路由，工单 15）
#include "ui/framework/page_registry.h"
#include "ui/framework/ui_router.h"       // UiRouter 完整类型（host::Router() 返回指针）
#include "ui/host/device_services.h"      // DeviceCalendar()（开机迁移预热）+ ChatFeedOn*/MusicFeedOn*（工单 06/15）
#include "ui/host/ui_host.h"

static const char *TAG = "CustomDisplay";

// ===== LVGL flush 回调 =====

void CustomLcdDisplay::Lvgl_flush_cb(lv_display_t * disp, const lv_area_t * area, uint8_t * color_p)
{
    assert(disp != NULL);
    CustomLcdDisplay *self = (CustomLcdDisplay *)lv_display_get_user_data(disp);
    RlcdDriver *rlcd = self->rlcd_;
    FlushStats &st = self->flush_stats_;
    st.flush_calls += 1;

    // 帧内 flush 计数（lvgl_port 任务单线程跑 flush，函数内静态量安全）
    static uint32_t flushes_in_frame = 0;
    static int64_t last_frame_end_us = 0;
    ++flushes_in_frame;

    uint16_t *buffer = (uint16_t *)color_p;
    for(int y = area->y1; y <= area->y2; y++)
    {
        for(int x = area->x1; x <= area->x2; x++)
        {
            uint8_t color = (*buffer < 0x7fff) ? ColorBlack : ColorWhite;
            rlcd->RLCD_SetPixel(x, y, color);
            buffer++;
        }
    }
    // 工单 05 性能优化：RLCD 只有全刷能力，LVGL 一帧的多次脏区 flush 若各推一次
    // 整屏（优化前行为），动画期间 SPI 推送量翻倍且 ST7305 反复刷新 → 可见卡顿。
    // 按帧批处理：像素先累积进 DispBuffer，帧末（flush_is_last）一次性整屏推送。
    // -DRLCD_FLUSH_BATCH=OFF 回退"每 flush 一推"基线做 A/B 实测。
    const bool frame_last = lv_display_flush_is_last(disp);
#ifndef RLCD_FLUSH_NO_BATCH
    if (frame_last)
#endif
    {
        const int64_t t0 = esp_timer_get_time();
        rlcd->RLCD_Display();
        st.panel_us_total += static_cast<uint32_t>(esp_timer_get_time() - t0);
        st.panel_refreshes += 1;
    }
    if (frame_last) {
        st.last_frame_flushes = flushes_in_frame;
        if (flushes_in_frame > st.max_frame_flushes) {
            st.max_frame_flushes = flushes_in_frame;
        }
        const int64_t now = esp_timer_get_time();
        if (last_frame_end_us != 0) {
            st.last_frame_gap_ms = static_cast<uint32_t>((now - last_frame_end_us) / 1000);
        }
        last_frame_end_us = now;
        flushes_in_frame = 0;
    }
    lv_disp_flush_ready(disp);
}

// ===== 构造 / 析构 =====

CustomLcdDisplay::CustomLcdDisplay(esp_lcd_panel_io_handle_t panel_io,
    esp_lcd_panel_handle_t panel,
    int width, int height, int offset_x, int offset_y,
    bool mirror_x, bool mirror_y, bool swap_xy,
    spi_display_config_t spiconfig,
    spi_host_device_t spi_host) : LcdDisplay(panel_io, panel, width, height)
{
    // 1. 初始化 RLCD 硬件驱动
    rlcd_ = new RlcdDriver(spiconfig, width, height, spi_host);

    // 2. 初始化 LVGL
    ESP_LOGI(TAG, "初始化 LVGL");
    lv_init();
    lvgl_port_cfg_t port_cfg = ESP_LVGL_PORT_INIT_CONFIG();
    port_cfg.task_priority = 2;
    port_cfg.timer_period_ms = 50;
    // 工单 26：LVGL 任务栈 7168 → 8192。heapstat 实测高水位仅余 560B（用量 92%，
    // 远低于工单 25 的 25% 余量健康线），且分块刷屏在 flush 路径新增同步等待深度。
    port_cfg.task_stack = 8192;
    lvgl_port_init(&port_cfg);
    lvgl_port_lock(0);

    int transfer = width * height;
    display_ = lv_display_create(width, height);
    lv_display_set_flush_cb(display_, Lvgl_flush_cb);
    lv_display_set_user_data(display_, this);
    size_t lvgl_buffer_size = LV_COLOR_FORMAT_GET_SIZE(LV_COLOR_FORMAT_RGB565) * transfer;
    uint8_t *lvgl_buffer1 = (uint8_t *)heap_caps_malloc(lvgl_buffer_size, MALLOC_CAP_SPIRAM);
    assert(lvgl_buffer1);
    lv_display_set_buffers(display_, lvgl_buffer1, NULL, lvgl_buffer_size, LV_DISPLAY_RENDER_MODE_PARTIAL);

    // 3. 初始化 RLCD 屏幕
    ESP_LOGI(TAG, "初始化 RLCD 屏幕");
    rlcd_->RLCD_Init();

    lvgl_port_unlock();
    if (display_ == nullptr) {
        ESP_LOGE(TAG, "显示初始化失败");
        return;
    }

    // 4. 基类占位层（工单 15 contract：legacy 页面全部清零，旧音乐页已拆除）
    SetupCompatUI();
    // 告诉显示框架：当前自定义 UI 已经初始化完成
    // 否则基类的 SetStatus/ShowNotification 会一直误判为“UI 未准备好”
    setup_ui_called_ = true;

    // 5. 开机预热日程存储（首访触发旧 memo 一次性迁移，见 device_services.cc
    //    NvsCalendarStore；迁移语义承接自已拆除的 legacy 日程卡片加载）
    rlcd_ui::host::DeviceCalendar()->List();

    // 6. 初始化 App 化 UI 框架（工单 02 建立，工单 14 起开机默认激活主菜单）：
    //    注入真机服务、注册页面（含工单 15 音乐 App，legacy 页面已全清零）、
    //    创建 root 容器、开机导航到主菜单、启动控制面。
    rlcd_ui::host::Initialize(this);

    // 7. 低电量弹窗置顶：弹窗先于框架 root 建立（z 序在下），提为屏幕最顶层
    //    子对象后才能浮于全部框架页面之上（compat_ui.cc 头注释，工单 14 决策）。
    {
        DisplayLockGuard lock(this);
        if (low_battery_popup_ != nullptr) {
            lv_obj_move_foreground(low_battery_popup_);
        }
    }
}

CustomLcdDisplay::~CustomLcdDisplay() {
    if (update_task_handle_) {
        vTaskDelete(update_task_handle_);
    }
    delete rlcd_;
}

// ===== AI 消息适配（重写小智的方法）=====
//
// 工单 15 contract：legacy 控件消费者全部清零，本组方法只做"桥接进框架数据流"：
// ChatFeed 缓存（框架对话页数据源，对话激活时 chat flow 自动进对话页呈现；
// 开机激活码/配网指引等 Alert 文案同样经此可见，见 device_services.cc
// ChatFeedBridge::GetState 的状态映射）。不碰任何 LVGL 对象、不持显示锁。

void CustomLcdDisplay::SetChatMessage(const char* role, const char* content) {
    if (!content || strlen(content) == 0) return;

    // 桥接进框架对话页数据流（ChatFeed 缓存，任意线程安全）
    rlcd_ui::host::ChatFeedOnMessage(role, content);
}

void CustomLcdDisplay::SetEmotion(const char* emotion) {
    // 桥接进框架对话页数据流（情绪名 + "思考中"派生态判定源 + 表情图查询）
    rlcd_ui::host::ChatFeedOnEmotion(emotion);
}

void CustomLcdDisplay::ClearChatMessages() {
    // 桥接：框架对话页转录同步清空（回 idle 时 Application 调用此处）
    rlcd_ui::host::ChatFeedOnClear();
}

// ===== 重写状态栏更新（禁用基类的 Font Awesome 文字更新）=====

void CustomLcdDisplay::UpdateStatusBar(bool update_all) {
    // 不调用基类实现！
    // 基类会尝试用 lv_label_set_text 更新 network_label_ 和 battery_label_，
    // 但那些是隐藏的占位标签。本板的状态图标由 DataUpdateTask 管理（音乐页），
    // 框架页面的状态呈现归各页面自身。
}

// ===== 重写主题切换 =====

void CustomLcdDisplay::SetTheme(Theme* theme) {
    // RLCD 是 1-bit 单色屏，只有黑白两色，不需要主题切换。
    // 基类的 SetTheme 会操作 container_、content_、top_bar_ 等控件，
    // 本板 UI 没有创建这些，直接跳过避免崩溃。

    // 但需要保存 theme 指针，SetEmotion 需要用它来加载 emoji 图片
    current_theme_ = theme;
    ESP_LOGI(TAG, "RLCD 单色屏，跳过主题切换（已保存 theme 指针）");
}

// ===== AI 推流音乐（工单 15：桥接进 MusicFeed，页面轮询呈现；不再持有控件）=====
//
// application.cc PlayMusicFromUrl / MusicPlaybackTask 链路调这三个 SetMusic*，
// 全部转为写 MusicFeedBridge 缓存（互斥保护、任意线程安全、不碰 LVGL）。
// 框架音乐页推流视图 250ms 轮询 GetStream() 快照上屏。active 标志由桥接层
// 直读 Application::IsMusicPlaying()，不经这里（推流生命周期唯一事实源）。

void CustomLcdDisplay::SetMusicInfo(const char* title, const char* artist) {
    rlcd_ui::host::MusicFeedOnInfo(title, artist);
}

void CustomLcdDisplay::SetMusicLyric(const char* lyric) {
    rlcd_ui::host::MusicFeedOnLyric(lyric);
}

void CustomLcdDisplay::SetMusicProgress(uint32_t current_ms, uint32_t total_ms) {
    rlcd_ui::host::MusicFeedOnProgress(current_ms, total_ms);
}

void CustomLcdDisplay::SwitchToMusicPage() {
    // 工单 15：AI 推流音乐经统一路由导航到框架音乐页 "music"（推流歌词视图）——
    // 压返回栈、按键全局兜底（BOOT 长按=回主菜单，工单 30）与其它 App 完全一致。
    // 页面 OnEnter/ArbitrateViews 检测 stream.active → 自动切歌词视图。
    auto* router = rlcd_ui::host::Router();
    if (router != nullptr) {
        router->NavigateTo(rlcd_ui::MusicPage::kPageId);
        ESP_LOGI(TAG, "音乐推流：导航到框架音乐页");
    }
}

void CustomLcdDisplay::SwitchToWeatherPage() {
    // 工单 15：本虚函数仅由 application.cc 在音乐推流结束/失败时调用，语义 =
    // "离开音乐页"：正停留在音乐页则返回拉起前页面（返回栈空时宿主回调回主菜单），
    // 否则不打扰当前画面（用户可能已手动切走到其它 App）。
    auto* router = rlcd_ui::host::Router();
    if (router != nullptr &&
        std::string(router->GetCurrentPageId()) == rlcd_ui::MusicPage::kPageId) {
        router->GoBack();
        ESP_LOGI(TAG, "音乐结束：离开音乐页返回上一页");
    }
}

// ===== 省电模式 =====

void CustomLcdDisplay::NotifyUserActivity() {
    last_activity_ms_ = xTaskGetTickCount() * portTICK_PERIOD_MS;
    if (power_saving_) {
        power_saving_ = false;
        ESP_LOGI(TAG, "用户活动检测到，退出省电模式");
    }
}
