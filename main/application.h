#ifndef _APPLICATION_H_
#define _APPLICATION_H_

#include <freertos/FreeRTOS.h>
#include <freertos/event_groups.h>
#include <freertos/task.h>
#include <esp_timer.h>

#include <string>
#include <mutex>
#include <deque>
#include <map>
#include <memory>
#include <atomic>

#include "protocol.h"
#include "ota.h"
#include "audio_service.h"
#include "device_state.h"
#include "device_state_machine.h"
#include "echo_tail_policy.h"

// Main event bits
#define MAIN_EVENT_SCHEDULE             (1 << 0)
#define MAIN_EVENT_SEND_AUDIO           (1 << 1)
#define MAIN_EVENT_WAKE_WORD_DETECTED   (1 << 2)
#define MAIN_EVENT_VAD_CHANGE           (1 << 3)
#define MAIN_EVENT_ERROR                (1 << 4)
#define MAIN_EVENT_ACTIVATION_DONE      (1 << 5)
#define MAIN_EVENT_CLOCK_TICK           (1 << 6)
#define MAIN_EVENT_NETWORK_CONNECTED    (1 << 7)
#define MAIN_EVENT_NETWORK_DISCONNECTED (1 << 8)
#define MAIN_EVENT_TOGGLE_CHAT          (1 << 9)
#define MAIN_EVENT_START_LISTENING      (1 << 10)
#define MAIN_EVENT_STOP_LISTENING       (1 << 11)
#define MAIN_EVENT_STATE_CHANGED        (1 << 12)


enum AecMode {
    kAecOff,
    kAecOnDeviceSide,
    kAecOnServerSide,
};

class Application {
public:
    static Application& GetInstance() {
        static Application instance;
        return instance;
    }
    // Delete copy constructor and assignment operator
    Application(const Application&) = delete;
    Application& operator=(const Application&) = delete;

    /**
     * Initialize the application
     * This sets up display, audio, network callbacks, etc.
     * Network connection starts asynchronously.
     */
    void Initialize();

    /**
     * Run the main event loop
     * This function runs in the main task and never returns.
     * It handles all events including network, state changes, and user interactions.
     */
    void Run();

    DeviceState GetDeviceState() const { return state_machine_.GetState(); }
    bool IsVoiceDetected() const { return audio_service_.IsVoiceDetected(); }
    
    /**
     * Request state transition
     * Returns true if transition was successful
     */
    bool SetDeviceState(DeviceState state);

    /**
     * Schedule a callback to be executed in the main task
     */
    void Schedule(std::function<void()>&& callback);

    /**
     * Alert with status, message, emotion and optional sound
     */
    void Alert(const char* status, const char* message, const char* emotion = "", const std::string_view& sound = "");
    void DismissAlert();

    void AbortSpeaking(AbortReason reason);

    /**
     * Toggle chat state (event-based, thread-safe)
     * Sends MAIN_EVENT_TOGGLE_CHAT to be handled in Run()
     */
    void ToggleChatState();

    /**
     * Start listening (event-based, thread-safe)
     * Sends MAIN_EVENT_START_LISTENING to be handled in Run()
     */
    void StartListening();

    /**
     * Stop listening (event-based, thread-safe)
     * Sends MAIN_EVENT_STOP_LISTENING to be handled in Run()
     */
    void StopListening();

    void Reboot();
    void WakeWordInvoke(const std::string& wake_word);
    bool UpgradeFirmware(const std::string& url, const std::string& version = "");
    bool CanEnterSleepMode();
    void SendMcpMessage(const std::string& payload);
    void SetAecMode(AecMode mode);
    AecMode GetAecMode() const { return aec_mode_; }
    void PlaySound(const std::string_view& sound);
    bool PlayMusicFromUrl(const std::string& url, const std::string& title, const std::string& artist,
                          const std::string& lyric, const std::string& lyric_url = "");
    // 工单 65：timeout_ms > 0 = 等待播放任务退出的上界，超时放弃等待并返回
    // false（任务滞留由其收尾迟到自清理）；timeout_ms < 0 = 原无限等待语义
    // （既有调用位零回归）。弱网下推流任务收尾可被组件 3.6.3 EspSsl 阻塞
    // recv 挂起分钟级（TCP 重传超时量级）——无界等待会把调用线程一并挂死。
    bool StopMusicPlayback(bool clear_lyric = true, int32_t timeout_ms = -1);
    bool IsMusicPlaying() const { return music_playing_.load(); }
    uint32_t GetMusicProgressMs() const { return music_progress_ms_.load(); }
    uint32_t GetMusicTotalMs() const { return music_total_ms_.load(); }
    std::string GetCurrentMusicTitle() const { std::lock_guard<std::mutex> lock(const_cast<std::mutex&>(music_playback_mutex_)); return current_music_title_; }
    std::string GetCurrentMusicUrl() const { std::lock_guard<std::mutex> lock(const_cast<std::mutex&>(music_playback_mutex_)); return current_music_url_; }
    void UpdateMusicLyric(const std::string& lyric);
    AudioService& GetAudioService() { return audio_service_; }
    // 工单 71：TTS 尾回声掩蔽窗运行期调参/观测（串口 diag `echomask [ms]` 使用）
    void SetEchoTailMaskMs(uint32_t ms);
    uint32_t GetEchoTailMaskMs() const { return echo_tail_mask_ms_.load(); }
    uint32_t GetEchoTailDroppedCount() const;
    
    /**
     * Reset protocol resources (thread-safe)
     * Can be called from any task to release resources allocated after network connected
     * This includes closing audio channel, resetting protocol and ota objects
     */
    void ResetProtocol();

    // 工单 72：重型服务（WebConfig httpd / 音乐推流）启动前的统一语音会话拆解——
    // 停 TTS、关音频通道、回 Idle，并**同步**销毁 AfeAudioProcessor + 清陈旧上行
    // 队列（回收 ~12KB 内部 SRAM，先于重型服务分配任务栈/socket）。任意线程可调。
    void ExitVoiceSessionForHeavyService(const char* reason);
    // 工单 72：WebConfig 服务窗口期间压制唤醒词检测（suppressed=true 立即停检；
    // false 且处于 Idle 时恢复）。状态机 Idle 分支与唤醒恢复路径统一查询此标志，
    // 避免服务窗口内被异步状态事件重新打开检测。
    void SetWakeWordSuppressed(bool suppressed);

private:
    Application();
    ~Application();

    std::mutex mutex_;
    std::deque<std::function<void()>> main_tasks_;
    std::unique_ptr<Protocol> protocol_;
    EventGroupHandle_t event_group_ = nullptr;
    esp_timer_handle_t clock_timer_handle_ = nullptr;
    DeviceStateMachine state_machine_;
    ListeningMode listening_mode_ = kListeningModeAutoStop;
    AecMode aec_mode_ = kAecOff;
    std::string last_error_message_;
    AudioService audio_service_;
    std::unique_ptr<Ota> ota_;

    bool has_server_time_ = false;
    bool aborted_ = false;
    // 工单 71：TTS 自然结束（speaking → listening）尾回声掩蔽窗状态（仅 realtime 生效）
    mutable std::mutex echo_tail_mutex_;
    EchoTailMask echo_tail_mask_;
    std::atomic<uint32_t> echo_tail_mask_ms_{kDefaultEchoTailMaskMs};
    bool assets_version_checked_ = false;
    bool play_popup_on_listening_ = false;  // Flag to play popup sound after state changes to listening
    std::atomic<bool> music_playing_{false};
    std::atomic<bool> stop_music_playback_{false};
    // 工单 72：唤醒词检测压制标志（WebConfig 服务窗口）；EnableWakeWordDetection(true)
    // 的自动恢复路径（Idle 分支 / ContinueWakeWordInvoke 兜底）须先查询本标志。
    std::atomic<bool> wake_word_suppressed_{false};
    std::atomic<uint32_t> music_progress_ms_{0};  // 当前播放位置（毫秒），供 MCP 查询
    std::atomic<uint32_t> music_total_ms_{0};     // 歌曲总时长（毫秒，来自歌词末尾时间戳）
    TaskHandle_t music_playback_task_handle_ = nullptr;
    std::string current_music_title_;
    std::string current_music_url_;             // 当前播放的 URL（供 MCP 查询）
    std::string last_played_url_;               // 上一次播放的 URL（防重播用）
    int64_t last_play_finished_ms_ = 0;         // 上一次播放结束的时间戳（毫秒）
    std::mutex music_playback_mutex_;

    int clock_ticks_ = 0;
    TaskHandle_t activation_task_handle_ = nullptr;


    // Event handlers
    void HandleStateChangedEvent();
    void HandleToggleChatEvent();
    void HandleStartListeningEvent();
    void HandleStopListeningEvent();
    void HandleNetworkConnectedEvent();
    void HandleNetworkDisconnectedEvent();
    void HandleActivationDoneEvent();
    void HandleWakeWordDetectedEvent();
    void ContinueOpenAudioChannel(ListeningMode mode);
    void ContinueWakeWordInvoke(const std::string& wake_word);

    // Activation task (runs in background)
    void ActivationTask();

    // Helper methods
    void CheckAssetsVersion();
    void CheckNewVersion();
    // 工单 55：OTA 调用总预算守护——常驻唯一 worker 任务执行阻塞调用，
    // 限时 kActivationCallBudgetMs（45s）等待；超时按 ESP_ERR_TIMEOUT 返回
    // 进退避记账，worker 僵尸化等组件自然返回（唯一、零堆积泄漏）。策略纯
    // 判定段 activation_retry_policy.h / ota_guard_policy.h（宿主断言同源）。
    esp_err_t RunGuardedOtaCall(std::function<esp_err_t()> fn);
    void InitializeProtocol();
    void ShowActivationCode(const std::string& code, const std::string& message);
    void SetListeningMode(ListeningMode mode);
    void MusicPlaybackTask(std::string url, std::string title, std::string artist, std::string lyric_url = "");
    
    // State change handler called by state machine
    void OnStateChanged(DeviceState old_state, DeviceState new_state);
};


class TaskPriorityReset {
public:
    TaskPriorityReset(BaseType_t priority) {
        original_priority_ = uxTaskPriorityGet(NULL);
        vTaskPrioritySet(NULL, priority);
    }
    ~TaskPriorityReset() {
        vTaskPrioritySet(NULL, original_priority_);
    }

private:
    BaseType_t original_priority_;
};

#endif // _APPLICATION_H_
