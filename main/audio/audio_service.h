#ifndef AUDIO_SERVICE_H
#define AUDIO_SERVICE_H

#include <memory>
#include <deque>
#include <condition_variable>
#include <chrono>
#include <mutex>
#include <atomic>

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/event_groups.h>
#include <esp_timer.h>
#include <model_path.h>
#include "esp_audio_enc.h"
#include "esp_opus_enc.h"
#include "esp_opus_dec.h"
#include "esp_ae_rate_cvt.h"
#include "esp_audio_types.h"

#include "audio_codec.h"
#include "audio_processor.h"
#include "processors/audio_debugger.h"
#include "wake_word.h"
#include "protocol.h"


/*
 * There are two types of audio data flow:
 * 1. (MIC) -> [Processors] -> {Encode Queue} -> [Opus Encoder] -> {Send Queue} -> (Server)
 * 2. (Server) -> {Decode Queue} -> [Opus Decoder] -> {Playback Queue} -> (Speaker)
 *
 * We use one task for MIC / Speaker / Processors, and one task for Opus Encoder / Opus Decoder.
 * 
 * Decode Queue and Send Queue are the main queues, because Opus packets are quite smaller than PCM packets.
 * 
 */

#define OPUS_FRAME_DURATION_MS 60
// 工单 42：encode 队列 2→16（~1s 缓冲）。根因：realtime 模式 TTS 播报期 opus_codec
// 同时做 TTS 解码 + 麦克风编码，其 24K 栈在 PSRAM（工单 33 为守内存红线不可回退内部，
// 否则 boot min ~9K/推流 ~7K 双双击穿）。PSRAM 栈 cache miss 使编码间歇变慢，而 encode
// 队列仅 2 深且 PushTaskToEncodeQueue 满时阻塞（audio_service.cc:574）→ audio_communication
// 的 output_callback 阻塞 → 停排空 VC-AFE rb_out → rb_in 背压 → audio_input(prio8) feed
// 阻塞 → I2S RX DMA 溢出丢帧 → AEC mic/ref 不连续 → 收敛劣化 → 自身 TTS 泄漏进 STT
// （长 TTS 自触发）。加深 encode 队列吸收编码抖动，使 audio_communication 不阻塞，断开
// 级联。缓冲为 PsramVector（PSRAM 堆），零内部内存成本，t33 四红线与平台期收益全保。
// 播放队列保持 2（加深会增 barge-in 播放延迟，且 I2S TX DMA 已吸收播放侧抖动）。
#define MAX_ENCODE_TASKS_IN_QUEUE 16
#define MAX_PLAYBACK_TASKS_IN_QUEUE 2
#define MAX_DECODE_PACKETS_IN_QUEUE (2400 / OPUS_FRAME_DURATION_MS)
#define MAX_SEND_PACKETS_IN_QUEUE (2400 / OPUS_FRAME_DURATION_MS)
#define AUDIO_TESTING_MAX_DURATION_MS 10000
#define MAX_TIMESTAMPS_IN_QUEUE 3

#define AUDIO_POWER_TIMEOUT_MS 15000
#define AUDIO_POWER_CHECK_INTERVAL_MS 1000

#define AS_EVENT_AUDIO_TESTING_RUNNING      (1 << 0)
#define AS_EVENT_WAKE_WORD_RUNNING          (1 << 1)
#define AS_EVENT_AUDIO_PROCESSOR_RUNNING    (1 << 2)
#define AS_EVENT_PLAYBACK_NOT_EMPTY         (1 << 3)

#define AS_OPUS_GET_FRAME_DRU_ENUM(duration_ms)                   \
    ((duration_ms) == 5 ? ESP_OPUS_ENC_FRAME_DURATION_5_MS :      \
     (duration_ms) == 10 ? ESP_OPUS_ENC_FRAME_DURATION_10_MS :    \
     (duration_ms) == 20 ? ESP_OPUS_ENC_FRAME_DURATION_20_MS :    \
     (duration_ms) == 40 ? ESP_OPUS_ENC_FRAME_DURATION_40_MS :    \
     (duration_ms) == 60 ? ESP_OPUS_ENC_FRAME_DURATION_60_MS :    \
     (duration_ms) == 80 ? ESP_OPUS_ENC_FRAME_DURATION_80_MS :    \
     (duration_ms) == 100 ? ESP_OPUS_ENC_FRAME_DURATION_100_MS :  \
     (duration_ms) == 120 ? ESP_OPUS_ENC_FRAME_DURATION_120_MS : -1)

#define AS_OPUS_ENC_CONFIG() {                                                                                    \
        .sample_rate        = ESP_AUDIO_SAMPLE_RATE_16K,                                                          \
        .channel            = ESP_AUDIO_MONO,                                                                     \
        .bits_per_sample    = ESP_AUDIO_BIT16,                                                                    \
        .bitrate            = ESP_OPUS_BITRATE_AUTO,                                                              \
        .frame_duration     = (esp_opus_enc_frame_duration_t)AS_OPUS_GET_FRAME_DRU_ENUM(OPUS_FRAME_DURATION_MS),  \
        .application_mode   = ESP_OPUS_ENC_APPLICATION_AUDIO,                                                     \
        .complexity         = 0,                                                                                  \
        .enable_fec         = false,                                                                              \
        .enable_dtx         = true,                                                                               \
        .enable_vbr         = true,                                                                               \
    }

struct AudioServiceCallbacks {
    std::function<void(void)> on_send_queue_available;
    std::function<void(const std::string&)> on_wake_word_detected;
    std::function<void(bool)> on_vad_change;
    std::function<void(void)> on_audio_testing_queue_full;
};


enum AudioTaskType {
    kAudioTaskTypeEncodeToSendQueue,
    kAudioTaskTypeEncodeToTestingQueue,
    kAudioTaskTypeDecodeToPlaybackQueue,
};

struct AudioTask {
    AudioTaskType type;
    // 工单 26：PCM 缓冲走 PSRAM——encode 队列帧（960 样本 =1920B <2048 阈值）
    // 原本全部默认落内部 RAM；playback 帧（2880B）本已达阈值走 PSRAM。
    // opus 编解码/I2S 写均为 CPU 拷贝路径（codec 驱动内部自带 DMA 缓冲），无硬约束。
    PsramVector<int16_t> pcm;
    uint32_t timestamp;
};

struct DebugStatistics {
    uint32_t input_count = 0;
    uint32_t decode_count = 0;
    uint32_t encode_count = 0;
    uint32_t playback_count = 0;
};

struct AudioQueuePressureStats {
    size_t decode_queue_size = 0;
    size_t send_queue_size = 0;
    size_t encode_queue_size = 0;
    size_t playback_queue_size = 0;
    uint32_t decode_push_total = 0;
    uint32_t decode_drop_total = 0;
};

class AudioService {
public:
    AudioService();
    ~AudioService();

    void Initialize(AudioCodec* codec);
    void Start();
    void Stop();
    void EncodeWakeWord();
    std::unique_ptr<AudioStreamPacket> PopWakeWordPacket();
    const std::string& GetLastWakeWord() const;
    bool IsVoiceDetected() const { return voice_detected_; }
    bool IsIdle();
    // 工单 71：播放链（解码队列/播放队列/在途解码/在途 I2S 输出）是否仍活跃，
    // 供 TTS 尾回声掩蔽窗判定"播完真正起算点"。
    bool IsPlaybackActive();
    void WaitForPlaybackQueueEmpty();
    bool IsWakeWordRunning() const { return xEventGroupGetBits(event_group_) & AS_EVENT_WAKE_WORD_RUNNING; }
    bool IsAudioProcessorRunning() const { return xEventGroupGetBits(event_group_) & AS_EVENT_AUDIO_PROCESSOR_RUNNING; }
    bool IsAfeWakeWord();

    void EnableWakeWordDetection(bool enable);
    void EnableVoiceProcessing(bool enable);
    // 工单 72：会话回 Idle 时停机并销毁语音处理器（AfeAudioProcessor）及陈旧上行队列，
    // 回收内部 SRAM，供 WebConfig httpd / 推流 / 长期运行复用；下次会话按需重建。
    void ReleaseVoiceProcessor();
    void EnableAudioTesting(bool enable);
    void EnableDeviceAec(bool enable);

    void SetCallbacks(AudioServiceCallbacks& callbacks);

    bool PushPacketToDecodeQueue(std::unique_ptr<AudioStreamPacket> packet, bool wait = false);
    std::unique_ptr<AudioStreamPacket> PopPacketFromSendQueue();
    void PlaySound(const std::string_view& sound);
    bool ReadAudioData(std::vector<int16_t>& data, int sample_rate, int samples);
    void ResetDecoder();
    void SetModelsList(srmodel_list_t* models_list);
    void SetExternalPlaybackActive(bool active);
    AudioQueuePressureStats GetQueuePressureStats();
    size_t GetQueuePayloadBytes();  // 工单 26：队列 payload 字节数（qstat 观测）

    // ===== 麦克风旁路 tap（工单 16：录音机 App） =====
    // ReadAudioData 内把 16kHz PCM 复制给回调——与 CONFIG_USE_AUDIO_DEBUGGER
    // 旁路同一观测点模式：纯旁路（tap 在 wake_word_/audio_processor_ Feed 之前
    // 只读复制），不抢占、不改变唤醒词/处理器的数据供给（工单 16 硬验收：
    // 录音全程唤醒词仍可用）。回调运行在 audio_input 任务（高优先级），实现
    // 必须轻量（memcpy 级，禁止文件/网络 IO）。channels = codec 输入声道数；
    // 本板 input_reference 双声道时 data 为 [mic,ref] 交错，取偶数下标 = 麦克风。
    // SetInputTap(nullptr) 注销；注销返回后保证不再有新回调进入（互斥保护，
    // 与执行中的回调串行），调用方可安全释放回调捕获的缓冲。任意线程可调。
    using InputTapCallback = std::function<void(const std::vector<int16_t>& data, int channels)>;
    void SetInputTap(InputTapCallback tap);

private:
    AudioCodec* codec_ = nullptr;
    AudioServiceCallbacks callbacks_;
    std::unique_ptr<AudioProcessor> audio_processor_;
    std::unique_ptr<WakeWord> wake_word_;
    std::unique_ptr<AudioDebugger> audio_debugger_;
    void* opus_encoder_ = nullptr;
    void* opus_decoder_ = nullptr;
    std::mutex decoder_mutex_;
    std::mutex input_resampler_mutex_;
    esp_ae_rate_cvt_handle_t input_resampler_ = nullptr;
    esp_ae_rate_cvt_handle_t output_resampler_ = nullptr;
    
    // Encoder/Decoder state
    int encoder_sample_rate_ = 16000;
    int encoder_duration_ms_ = OPUS_FRAME_DURATION_MS;
    int encoder_frame_size_ = 0;
    int encoder_outbuf_size_ = 0;
    int decoder_sample_rate_ = 0;
    int decoder_duration_ms_ = OPUS_FRAME_DURATION_MS;
    int decoder_frame_size_ = 0;
    DebugStatistics debug_statistics_;
    srmodel_list_t* models_list_ = nullptr;

    EventGroupHandle_t event_group_;

    // Audio encode / decode
    TaskHandle_t audio_input_task_handle_ = nullptr;
    TaskHandle_t audio_output_task_handle_ = nullptr;
    TaskHandle_t opus_codec_task_handle_ = nullptr;
    std::mutex audio_queue_mutex_;
    std::condition_variable audio_queue_cv_;
    std::deque<std::unique_ptr<AudioStreamPacket>> audio_decode_queue_;
    std::deque<std::unique_ptr<AudioStreamPacket>> audio_send_queue_;
    std::deque<std::unique_ptr<AudioStreamPacket>> audio_testing_queue_;
    std::deque<std::unique_ptr<AudioTask>> audio_encode_queue_;
    std::deque<std::unique_ptr<AudioTask>> audio_playback_queue_;
    // For server AEC
    std::deque<uint32_t> timestamp_queue_;

    bool wake_word_initialized_ = false;
    bool audio_processor_initialized_ = false;
    bool voice_detected_ = false;
    bool service_stopped_ = true;
    bool audio_input_need_warmup_ = false;
    // 工单 51（审计 D-04）：播放任务（SetExternalPlaybackActive）与省电定时器
    // 回调（CheckAndUpdateAudioPowerState）跨线程读写——普通 bool 是数据竞争
    // （UB）。改 std::atomic<bool>：该标志只做功率决策判据，无排序依赖，
    // 默认 seq_cst 即可（开销可忽略，10s 级读写频率）。
    std::atomic<bool> external_playback_active_{false};
    // 工单 71：解码/输出任务在途帧状态（配 audio_queue_mutex_ 下置位，消除
    // Pop→Push 之间与 OutputData 阻塞期间 IsPlaybackActive() 的瞬态误判）。
    std::atomic<bool> decode_busy_{false};
    std::atomic<bool> output_busy_{false};
    // 工单 33：output/opus 任务栈是否落 PSRAM（xTaskCreateWithCaps 成功与否；
    // 退出路径据此配对 vTaskDeleteWithCaps / vTaskDelete）
    bool output_task_ext_stack_ = false;
    bool opus_task_ext_stack_ = false;
    uint32_t decode_push_total_ = 0;
    uint32_t decode_drop_total_ = 0;

    esp_timer_handle_t audio_power_timer_ = nullptr;
    std::chrono::steady_clock::time_point last_input_time_;
    std::chrono::steady_clock::time_point last_output_time_;

    // 工单 16：麦克风旁路 tap（录音机 App；语义见 SetInputTap 注释）
    std::mutex input_tap_mutex_;
    InputTapCallback input_tap_;

    void AudioInputTask();
    void AudioOutputTask();
    void OpusCodecTask();
    void PushTaskToEncodeQueue(AudioTaskType type, PsramVector<int16_t>&& pcm);
    void SetDecodeSampleRate(int sample_rate, int frame_duration);
    void CheckAndUpdateAudioPowerState();
};

#endif