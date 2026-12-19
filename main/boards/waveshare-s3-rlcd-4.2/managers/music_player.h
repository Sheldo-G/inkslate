#ifndef __MUSIC_PLAYER_H__
#define __MUSIC_PLAYER_H__

#include <atomic>
#include <mutex>
#include <string>
#include <vector>

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "ui/apps/music_model.h"  // MusicEngine / LocalMusicSnapshot / MusicPlayMode

// 本地音乐播放器（单例，工单 15）——SD 卡 /sdcard/music 目录 mp3/wav 离线播放。
//
// 架构（与番茄钟白噪音同一先例，pomodoro_manager.cc WhiteNoiseTask）：
// - 状态机 = rlcd_ui::MusicEngine（ui/apps/music_model.h，纯逻辑宿主可测）：
//   列表/选中位/播放暂停/让路/模式循环全在引擎，本类只加"锁 + 任务 + 文件 IO"；
// - 播放路径：SD 文件 → mp3 经 esp_audio_simple_dec / wav 直接读 PCM16 →
//   声道转换 → esp_ae_rate_cvt 重采样到 codec->output_sample_rate()（24kHz）→
//   codec->OutputData() 直写（不走 AudioService 播放队列，与推流音乐互不排队）；
// - 缓冲纪律（工单 15 内存红线）：文件读缓冲/解码输出/声道转换/重采样输出全部
//   heap_caps_malloc(MALLOC_CAP_SPIRAM)；仅交给 codec 的最终块用复用的
//   std::vector<int16_t>（OutputData 接口约束，容量一次预留、任务期常驻）；
// - 互斥让路（spec 用户故事 32）：解码循环每帧检查 Application 设备态——
//   Connecting/Listening/Speaking 或推流播放中（IsMusicPlaying）→
//   SetExternalPlaybackActive(false) + EnableOutput(false) 让出 I2S +
//   engine.SetYielded(true)（UI 显示"会话中 · 自动暂停"），会话结束自动恢复。
//
// 线程模型：控制面（PlayAt/TogglePause/Next/Stop/DeleteAt/Rescan）任意线程可调
// （UI 线程按键 / ui_console 串口任务），内部 mutex_ 串行化；解码任务读同一把锁
// 下的引擎快照与 generation（换曲/停止 → 关文件重开）。Stop/DeleteAt 等待任务
// 退出（≤3s，白噪音 stopWhiteNoise 同款）。
class MusicPlayer {
public:
    static MusicPlayer& getInstance() {
        static MusicPlayer instance;
        return instance;
    }

    // ===== MusicSource 桥接面（ui/host/device_services.cc DeviceMusic 转发） =====
    rlcd_ui::LocalMusicSnapshot GetSnapshot();
    // 重扫 /sdcard/music（.mp3/.wav，名字升序）并同步引擎；返回完整路径列表。
    std::vector<std::string> Rescan();
    bool SdReady();
    void PlayAt(size_t index);   // 越界忽略；自动拉起解码任务
    void TogglePause();
    void Next();
    void Stop();                 // 停止并回收任务（阻塞 ≤3s 等任务退出）
    void MoveSelection(int delta);
    rlcd_ui::MusicPlayMode GetMode();
    void SetMode(rlcd_ui::MusicPlayMode mode);  // 仅运行时；NVS 持久化归页面/串口层
    bool DeleteAt(size_t index); // 删文件 + 引擎同步；正在播放曲目先停播

private:
    MusicPlayer() = default;
    ~MusicPlayer();
    MusicPlayer(const MusicPlayer&) = delete;
    MusicPlayer& operator=(const MusicPlayer&) = delete;

    static void PlayTask(void* arg);
    void StartTaskLocked();   // 调用方持 mutex_：任务未运行则创建
    void JoinTaskLocked();    // 调用方持 mutex_：请求退出并等待（≤3s）
    std::vector<std::string> ScanDirLocked();

    static constexpr const char* TAG = "MusicPlayer";
    static constexpr const char* MUSIC_DIR = "/sdcard/music";  // spec 用户故事 30
    // 任务参数：栈 8KB（白噪音同款量级；工单 38 起栈落 PSRAM——WithCaps 创建，
    // 内部 RAM 只出 TCB，稳态 internal free ~8.5KB 下不再创建失败），
    // 优先级 2（低于推流 music_playback=3，高于白噪音=1），核 0
    static constexpr uint32_t kTaskStack = 8 * 1024;
    static constexpr UBaseType_t kTaskPriority = 2;

    std::mutex mutex_;
    rlcd_ui::MusicEngine engine_;      // 唯一状态源（锁保护）
    TaskHandle_t task_handle_ = nullptr;
    std::atomic<bool> task_stop_{false};  // 任务退出请求（Stop/析构）
};

#endif  // __MUSIC_PLAYER_H__
