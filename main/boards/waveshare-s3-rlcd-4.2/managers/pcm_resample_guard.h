#ifndef RLCD_MANAGERS_PCM_RESAMPLE_GUARD_H
#define RLCD_MANAGERS_PCM_RESAMPLE_GUARD_H

// esp_ae_rate_cvt 重采样缩块防溢出 + EOF 零填充裁切纯逻辑（v1.5 缺陷 #5，
// 零 ESP-IDF 依赖，仅 <cstdint>——设备 yielding_playback.h / recorder_manager.cc
// 与宿主断言测试 test_framework.cc §36 同源）。
//
// 根因取证（espressif__esp_audio_effects v1.2.1 `fa_resample_process`）：
// - 重采样句柄在首次处理 N 帧块（如 1600 帧）时建立内部多相步进状态；当后续某块
//   `in_samples < high_water`（典型如 WAV EOF 残帧 512 < 1600），`fa_resample_process`
//   按新 `in_samples` 缩算 `period_in`/`period_out` 却未在输出循环检查
//   `cur_out >= period_out`，导致向调用方 `resampled` 缓冲后越界多写数 KB PCM，
//   覆写紧邻堆块内的 `coef_table` 指针（真机崩溃取证 A3=0x00000000 / 0x000b0009，
//   随后在 `fir_filtering_inc` 解引用触发 LoadProhibited Panic）。
//
// 双层防护：
// 1. PcmRateConverter 层（保护 recorder/music/pomodoro 全部三处调用点）：
//    用 `PcmResampleChunkGuard` 跟踪该句柄已处理过的最大 `in_samples`；遇到缩块时
//    先 `Close()` 再按同参数 `Ensure()` 重开干净句柄；同时检查返回错误码并按
//    `out_capacity` 夹紧 `actual`。
// 2. RecorderManager::PlaybackTask 层：对 EOF 残帧零填充到满块 `kSamplesPerRead`
//    再喂重采样（避免最后 100ms 切句柄引入滤波器启动瞬态），随后用
//    `TrimPaddedResampleOutput` 按 `valid_in / padded_in` 比例裁回真实长度。
#include <cstdint>

namespace rlcd_media {

class PcmResampleChunkGuard {
public:
    bool ShouldReopenForChunk(uint32_t in_samples) const {
        return in_samples > 0 && high_water_in_samples_ > 0 &&
               in_samples < high_water_in_samples_;
    }

    void OnProcessed(uint32_t in_samples) {
        if (in_samples > high_water_in_samples_) {
            high_water_in_samples_ = in_samples;
        }
    }

    void OnReset() { high_water_in_samples_ = 0; }

    uint32_t high_water_in_samples() const { return high_water_in_samples_; }

    static uint32_t ClampActualOut(bool ok, uint32_t actual, uint32_t out_capacity) {
        if (!ok) {
            return 0;
        }
        return actual > out_capacity ? out_capacity : actual;
    }

private:
    uint32_t high_water_in_samples_ = 0;
};

inline uint32_t TrimPaddedResampleOutput(uint32_t out_frames,
                                         uint32_t valid_in_frames,
                                         uint32_t padded_in_frames) {
    if (out_frames == 0 || valid_in_frames == 0 || padded_in_frames == 0) {
        return 0;
    }
    if (valid_in_frames >= padded_in_frames) {
        return out_frames;
    }
    const uint64_t num =
        static_cast<uint64_t>(out_frames) * static_cast<uint64_t>(valid_in_frames) +
        static_cast<uint64_t>(padded_in_frames / 2);
    const uint64_t trimmed = num / static_cast<uint64_t>(padded_in_frames);
    return trimmed > out_frames ? out_frames : static_cast<uint32_t>(trimmed);
}

}  // namespace rlcd_media

#endif  // RLCD_MANAGERS_PCM_RESAMPLE_GUARD_H
