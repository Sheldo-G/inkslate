#ifndef RLCD_MANAGERS_PLAYBACK_GAIN_H
#define RLCD_MANAGERS_PLAYBACK_GAIN_H

// 录音回放侧纯软件数字增益 + C¹ 有理软拐点限幅器（工单 70，零 ESP-IDF 依赖，
// 设备 recorder_manager.cc PlaybackTask 与宿主测试 test_framework.cc §34 同源）。
//
// 背景（2027-01-01 Phase 1/2 #4b 定性更正）：
// - ES7210 原始麦录制 WAV 正常说话距离下语音段 RMS 仅 -30.4 ~ -35.7 dBFS（A/C
//   全板一致）；硬件 mic PGA 必须保留防削顶余量以保 AEC 与唤醒词，不可抬高，
//   SD 卡 WAV 样本亦保持原始直录不破坏。
// - 云端归一化 TTS / 音乐约 -14 ~ -16 dBFS，比原始录音高 15~20 dB。
// - 仅在回放路径加固定数字补偿增益 + 软限幅（固定增益避免 AGC 空档底噪呼吸感，
//   软限幅避免近场大声说话削顶破音；对采集/AEC/唤醒词零影响）。
//
// 数学性质（纯 64 位定点整数，x86 宿主与 Xtensa 设备逐位一致）：
// - |x| <= knee：1:1 严格线性（零谐波失真）
// - |x| >  knee：y = knee + H * e / (e + H)，其中 e = |x| - knee、H = ceiling - knee
//   · e=0 处 f(0)=0、f'(0)=1（与线性段 C¹ 连续衔接，无拐点折角）
//   · 对所有 e>=0 严格单调递增且严格 < ceiling < 32767（永不 int16 溢出回绕）
//   · ceiling=30500 (-0.62 dBFS) 为下游 esp_ae_rate_cvt 多相重采样预留防过冲余量
#include <cstddef>
#include <cstdint>

namespace rlcd_media {

constexpr uint32_t kUnityGainQ8 = 256;    // 1.0x（直通阈值）
constexpr uint32_t kDefaultGainQ8 = 3072; // 12.0x（+21.58 dB：-30~-35 → -9~-14 dBFS，贴近云端 TTS 听感）
constexpr int32_t kDefaultKnee = 22500;   // -3.26 dBFS（原始 ±1875 / -24.8 dBFS 内纯线性）
constexpr int32_t kDefaultCeiling = 30500;  // -0.62 dBFS（为重采样滤波器预留余量）

struct PlaybackGainConfig {
    uint32_t gain_q8 = kDefaultGainQ8;
    int32_t knee = kDefaultKnee;
    int32_t ceiling = kDefaultCeiling;
};

inline int16_t ApplyPlaybackGainSample(int16_t sample,
                                       const PlaybackGainConfig& cfg = PlaybackGainConfig{}) {
    if (cfg.gain_q8 <= kUnityGainQ8 || sample == 0) {
        return sample;
    }
    const int64_t scaled =
        (static_cast<int64_t>(sample) * static_cast<int64_t>(cfg.gain_q8)) /
        static_cast<int64_t>(kUnityGainQ8);
    const bool neg = scaled < 0;
    const int64_t mag = neg ? -scaled : scaled;

    const int64_t ceiling =
        (cfg.ceiling > 0 && cfg.ceiling <= 32767) ? static_cast<int64_t>(cfg.ceiling) : 32767;
    const int64_t knee =
        (cfg.knee > 0 && cfg.knee < ceiling) ? static_cast<int64_t>(cfg.knee) : ceiling;

    int64_t limited = mag;
    if (mag > knee) {
        const int64_t headroom = ceiling - knee;
        if (headroom > 0) {
            const int64_t excess = mag - knee;
            limited = knee + (headroom * excess) / (excess + headroom);
        } else {
            limited = ceiling;
        }
    }
    if (limited > ceiling) {
        limited = ceiling;
    }
    return static_cast<int16_t>(neg ? -limited : limited);
}

inline void ApplyPlaybackGain(int16_t* samples, size_t count,
                              const PlaybackGainConfig& cfg = PlaybackGainConfig{}) {
    if (samples == nullptr || count == 0 || cfg.gain_q8 <= kUnityGainQ8) {
        return;
    }
    for (size_t i = 0; i < count; ++i) {
        samples[i] = ApplyPlaybackGainSample(samples[i], cfg);
    }
}

}  // namespace rlcd_media

#endif  // RLCD_MANAGERS_PLAYBACK_GAIN_H
