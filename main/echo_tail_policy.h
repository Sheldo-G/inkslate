#ifndef ECHO_TAIL_POLICY_H
#define ECHO_TAIL_POLICY_H

// TTS 尾回声掩蔽窗纯策略（工单 71，零 ESP-IDF 依赖，仅 <cstdint>——
// 设备 main/application.cc 与宿主断言测试 test_framework.cc §35 同源）。
//
// 背景（Phase 2 方 5-b）：
// - CONFIG_USE_DEVICE_AEC=y 时语音会话跑在 kListeningModeRealtime，speaking 期间
//   audio_processor_ 不停、HandleStateChangedEvent 跳过 WaitForPlaybackQueueEmpty()。
// - 服务端发出 tts stop 时，decode/playback 队列 + I2S TX DMA 仍在播最后几百毫秒
//   尾音，叠加房间混响与 AFE/Opus 管线延迟，高音量（vol 80+）下尾音残留随
//   MAIN_EVENT_SEND_AUDIO 立刻上传并被服务端 ASR 误转写为幻听短轮次。
//
// 策略语义：
// 1. 仅在自然 speaking → listening（!aborted）且 mask_ms > 0 时激活；
//    speaking 期实时 barge-in 与 aborted=true 的用户主动打断完全不掩蔽（零延迟）。
// 2. 只要播放链仍活跃（playback_active=true，即队列非空或 I2S 写帧在途），持续掩蔽；
//    一旦播放链排空（首次见 playback_active=false），从此刻起精确计时 mask_ms。
// 3. 安全硬上限 kMaxEchoTailTotalMs（3000ms）：即使播放状态异常卡滞也不会永久静音。
// 4. 调用方在 ShouldMask()==true 时仍须 PopPacketFromSendQueue() 排空发送队列，
//    只跳过 protocol->SendAudio()——严守工单 42 零背压不变量，绝不阻塞编码/AFE 链。
#include <cstdint>

constexpr uint32_t kDefaultEchoTailMaskMs = 600;
constexpr uint32_t kMaxEchoTailMaskMs = 2000;
constexpr int64_t kMaxEchoTailTotalMs = 3000;

// 唤醒词 Opus 突发包节拍（v1.5 缺陷 #1）：
// ContinueWakeWordInvoke 连发 35 包 UDP 时不让出 CPU 会打爆 LwIP 内部发送缓冲
// （实测 EspUdp errno=12 / ENOMEM + SRAM 瞬间跌到 13.5KB），每发 4 包让出 10ms
// 即可在 ~80ms 内平滑发完且零丢包。
constexpr uint32_t kWakeWordBurstPacingEvery = 4;

inline bool ShouldPaceWakeWordBurst(uint32_t sent_packets) {
    return sent_packets > 0 && (sent_packets % kWakeWordBurstPacingEvery) == 0;
}

inline uint32_t ClampEchoTailMaskMs(int32_t ms) {
    if (ms <= 0) {
        return 0;
    }
    if (static_cast<uint32_t>(ms) > kMaxEchoTailMaskMs) {
        return kMaxEchoTailMaskMs;
    }
    return static_cast<uint32_t>(ms);
}

class EchoTailMask {
public:
    void OnSpeakingToListening(int64_t now_ms, uint32_t mask_ms, bool aborted) {
        if (aborted || mask_ms == 0) {
            Reset();
            return;
        }
        active_ = true;
        drained_ = false;
        start_ms_ = now_ms;
        drain_ms_ = now_ms;
        mask_ms_ = (mask_ms > kMaxEchoTailMaskMs) ? kMaxEchoTailMaskMs : mask_ms;
        window_dropped_ = 0;
    }

    void Reset() {
        active_ = false;
        drained_ = false;
    }

    // 返回 true = 本帧应丢弃（仍在掩蔽窗内）；返回 false = 透传上传。
    // 当窗口自然结束时自动将 active_ 置 false（调用方可据此输出单次窗口汇总日志）。
    bool ShouldMask(int64_t now_ms, bool playback_active) {
        if (!active_) {
            return false;
        }
        if (now_ms < start_ms_) {
            active_ = false;
            drained_ = false;
            return false;
        }
        if ((now_ms - start_ms_) >= kMaxEchoTailTotalMs) {
            active_ = false;
            drained_ = false;
            return false;
        }
        if (playback_active) {
            drained_ = false;
            ++window_dropped_;
            ++total_dropped_;
            return true;
        }
        if (!drained_) {
            drained_ = true;
            drain_ms_ = now_ms;
        }
        if ((now_ms - drain_ms_) < static_cast<int64_t>(mask_ms_)) {
            ++window_dropped_;
            ++total_dropped_;
            return true;
        }
        active_ = false;
        return false;
    }

    bool active() const { return active_; }
    uint32_t window_dropped() const { return window_dropped_; }
    uint32_t total_dropped() const { return total_dropped_; }
    int64_t window_elapsed_ms(int64_t now_ms) const {
        return now_ms > start_ms_ ? (now_ms - start_ms_) : 0;
    }

private:
    bool active_ = false;
    bool drained_ = false;
    int64_t start_ms_ = 0;
    int64_t drain_ms_ = 0;
    uint32_t mask_ms_ = kDefaultEchoTailMaskMs;
    uint32_t window_dropped_ = 0;
    uint32_t total_dropped_ = 0;
};

#endif  // ECHO_TAIL_POLICY_H
