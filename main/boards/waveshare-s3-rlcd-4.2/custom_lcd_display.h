#ifndef __CUSTOM_LCD_DISPLAY_H__
#define __CUSTOM_LCD_DISPLAY_H__

#include <atomic>
#include "lcd_display.h"
#include "rlcd_driver.h"

// App 化 UI 框架宿主显示（400x300, 1-bit 单色 RLCD）
//
// 工单 15 contract：legacy 页面全部清零（天气站工单 14 拆除、旧音乐页本票
// 以框架音乐 App 原位替换），开机默认 = 框架主菜单（ui_host 注册 11 个页面，
// 见 ui/README.md）。
//
// 屏幕上现存两层：
// - 框架页面（ui/apps/*）：挂在 ui_host 建立的全屏 root 容器下，
//   页面显隐由 UiRouter 生命周期驱动（当前页之外全部 HIDDEN）；
// - 兼容占位层（compat_ui.cc）：基类 LcdDisplay/LvglDisplay 成员控件的
//   隐藏占位（SetStatus/ShowNotification 等基类方法防空指针）+ 全局
//   低电量弹窗（挂屏幕根层，置顶浮于框架页面之上）。
//
// AI 推流音乐（application.cc PlayMusicFromUrl 链路）不再拥有专属控件：
// SetMusicInfo/SetMusicLyric/SetMusicProgress 桥接进 MusicFeed 缓存
//（ui/host/device_services.cc），由框架音乐页推流视图轮询呈现；
// SwitchToMusicPage/SwitchToWeatherPage 走统一路由（NavigateTo/GoBack）。
//
// 代码拆分为多个文件：
//   rlcd_driver.h/cc       - RLCD 硬件驱动层（SPI、像素映射、初始化命令）
//   compat_ui.cc           - 基类占位控件 + 低电量弹窗（SetupCompatUI）
//   data_update_task.cc    - 后台数据更新任务（NTP/时间/电池/日程提醒/
//                            框架重绘心跳/低电量弹窗）
//   custom_lcd_display.cc  - 核心类（构造/析构/AI 适配/基类重写/flush 回调）
class CustomLcdDisplay : public LcdDisplay {
private:
    // RLCD 硬件驱动（独立模块，负责 SPI 通信和像素操作）
    RlcdDriver *rlcd_ = nullptr;

    // 基类占位容器（compat_ui.cc）：永久隐藏的父容器，基类占位控件全部挂其下
    lv_obj_t *compat_root_ = nullptr;

    // 数据更新任务句柄
    TaskHandle_t update_task_handle_ = nullptr;

    // 省电模式：5 分钟无活动后降低刷新频率（1秒 → 5秒）
    std::atomic<bool> power_saving_{false};     // 是否处于省电模式
    uint32_t last_activity_ms_ = 0;             // 上次用户活动的时间（tick 毫秒）
    static const uint32_t IDLE_TIMEOUT_MS = 5 * 60 * 1000;  // 5 分钟无活动进入省电
    static const int NORMAL_REFRESH_MS = 1000;  // 正常刷新间隔 1 秒
    static const int SAVING_REFRESH_MS = 5000;  // 省电刷新间隔 5 秒

    // 上次更新的值（用于避免不必要的 UI 刷新）
    int last_min_ = -1;
    time_t last_valid_epoch_ = 0;  // NTP 同步后记录正确的 epoch，用于检测时间被外部篡改

    // LVGL flush 回调（将 RGB565 转换为 1-bit 并刷新到 RLCD）
    static void Lvgl_flush_cb(lv_display_t * disp, const lv_area_t * area, uint8_t * color_p);

    // ===== 1-bit 刷新实测统计（工单 05：LVGL 单色性能优化） =====
    // LVGL 一帧可能拆成多次脏区 flush；RLCD 只有全刷能力（RLCD_Display 整帧 SPI）。
    // 优化前每次 flush 都触发一次整屏推送（动画期间一帧多次推送 → 卡顿）；
    // 优化后按帧批处理（lv_display_flush_is_last），每帧只推送一次。
    // 计数供串口 `status` 读取做实测对比；-DRLCD_FLUSH_BATCH=OFF 可回退基线做 A/B。
    // 注意：写者唯一（lvgl_port 任务），读者（ui_console 的 status）容忍良性竞争；
    // **不用 64 位原子**——S3 上 64 位原子是 flash 侧 libcall，flush 回调若撞上
    // 另一核 NVS 写关 cache 窗口会静默崩溃（工单 05 真机观察项，见 issue Comments）。
    struct FlushStats {
        uint32_t flush_calls = 0;        // Lvgl_flush_cb 调用次数（脏区数）
        uint32_t panel_refreshes = 0;    // RLCD_Display 整屏推送次数
        uint32_t last_frame_flushes = 0; // 最近一帧的 flush 次数
        uint32_t max_frame_flushes = 0;  // 历史单帧 flush 峰值
        uint32_t panel_us_total = 0;     // RLCD_Display 累计耗时（µs，~71min 回绕，验收窗口内无影响）
        uint32_t last_frame_gap_ms = 0;  // 最近两帧间隔（ms）
    };
    FlushStats flush_stats_;

    // UI 创建（实现在 compat_ui.cc）
    void SetupCompatUI();

    // 数据更新任务（实现在 data_update_task.cc）
    static void DataUpdateTask(void *arg);

public:
    CustomLcdDisplay(esp_lcd_panel_io_handle_t panel_io, esp_lcd_panel_handle_t panel,
                  int width, int height, int offset_x, int offset_y,
                  bool mirror_x, bool mirror_y, bool swap_xy, spi_display_config_t spiconfig, spi_host_device_t spi_host = SPI3_HOST);
    ~CustomLcdDisplay();

    // 获取 RLCD 驱动（供外部调用硬件方法，如对比度调节）
    RlcdDriver* rlcd() const { return rlcd_; }

    // 省电模式：记录用户活动，唤醒省电模式
    void NotifyUserActivity();
    bool IsPowerSaving() const { return power_saving_; }

    // 重写小智的 AI 显示方法：桥接进框架对话页数据流（ChatFeed），
    // 不再持有任何 legacy 控件（工单 15 后旧音乐页已拆除）。
    virtual void SetChatMessage(const char* role, const char* content) override;
    virtual void SetEmotion(const char* emotion) override;
    virtual void ClearChatMessages() override;

    // 重写状态栏更新（本板不用基类 Font Awesome 文字状态栏）
    virtual void UpdateStatusBar(bool update_all = false) override;

    // 重写主题切换（RLCD 单色屏不需要主题切换，避免基类操作不存在的控件导致崩溃）
    virtual void SetTheme(Theme* theme) override;

    // AI 推流音乐（工单 15）：桥接进框架音乐页数据流（MusicFeed），
    // 本类不再持有音乐控件——SetMusic* 写 MusicFeedBridge 缓存，音乐页轮询呈现。
    virtual void SetMusicInfo(const char* title, const char* artist) override;
    virtual void SetMusicLyric(const char* lyric) override;
    virtual void SetMusicProgress(uint32_t current_ms, uint32_t total_ms) override;
    // application.cc 音乐推流链路的进出入口：
    // SwitchToMusicPage = 路由导航到框架音乐页 "music"（推流歌词视图）；
    // SwitchToWeatherPage = 正停留在音乐页则返回上一页（返回栈空回主菜单）。
    virtual void SwitchToMusicPage() override;
    virtual void SwitchToWeatherPage() override;

    // 启动数据更新任务（需要在网络连接后调用）
    void StartDataUpdateTask();

    // 1-bit 刷新实测统计（工单 05 性能优化验收数据源，串口 status 读取）
    const FlushStats& GetFlushStats() const { return flush_stats_; }
};

#endif
