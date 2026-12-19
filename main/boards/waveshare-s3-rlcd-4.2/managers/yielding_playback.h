#ifndef __YIELDING_PLAYBACK_H__
#define __YIELDING_PLAYBACK_H__

// 让路播放任务共享组件（工单 34②：pomodoro 白噪音 / music_player 本地播放 /
// recorder 回放三处同形段的提取，差异对照表见 evidence/t34/yielding_task_diff_table.md）。
//
// 提取纪律（33/37/38 既成基线，逐处保留，禁止"顺手统一"）：
// - 任务栈位置/规格、优先级、任务名、配对删除（xTaskCreatePinnedToCoreWithCaps /
//   vTaskDeleteWithCaps）留在各管理器调用点，本头不涉及；
// - PCM 向量类型与分配模式（pomodoro 每帧新建 PsramVector / music 三缓冲复用 /
//   recorder std::vector 内部 RAM）由调用点持有，模板/裸指针接口不改变分配行为；
// - 让路策略差异（music 额外判 IsMusicPlaying + SetYielded 标志）留在调用点；
// - SetExternalPlaybackActive/EnableOutput 的调用位置与条件逐处映射到本组件的
//   具名方法（Acquire/AcquireIfOff/PokeExternalActive/EnsureOutputOn/Release/
//   ReleaseForced），每个方法 = 原三处某一形态的逐调用等价体，注释标注来源。
//
// 同形段范围（本头收敛的全部内容）：
// 1. InVoiceSession —— 语音链路占用判定（三处逐字相同）；
// 2. PlaybackOutputGate —— 让路输出门（ExternalPlaybackActive + EnableOutput
//    状态迁移，防省电定时器关输出）；
// 3. PcmRateConverter —— esp_ae_rate_cvt 重采样器 RAII 封装（建毁/参数变重开）；
// 4. StereoToMono/MonoToStereo —— 声道转换（模板保留各站点向量类型；混音算式
//    (int32+int32)/2 三处同值，recorder 原隐式提升写法结果逐样本位等）。
#include <cstddef>
#include <cstdint>

#include <esp_ae_rate_cvt.h>

#include "application.h"    // DeviceState / kDeviceState*
#include "audio_codec.h"    // AudioCodec::output_enabled/EnableOutput
#include "audio_service.h"  // AudioService::SetExternalPlaybackActive

namespace rlcd_media {

// 语音链路占用期间（连接/聆听/播报）判定——三处让路轮询的同款谓词。
// music_player 的 `|| app.IsMusicPlaying()` 扩展条件留在其调用点（让路策略差异）。
inline bool InVoiceSession(DeviceState state) {
    return state == kDeviceStateConnecting || state == kDeviceStateListening ||
           state == kDeviceStateSpeaking;
}

// 让路输出门：ExternalPlaybackActive（防省电定时器关输出）+ EnableOutput 的
// 成对迁移。on_ = 原三处的 noise_output_enabled / output_on / output_enabled_here
// 标志。方法与原形态一一对应（注释标源），不新增/合并任何调用。
class PlaybackOutputGate {
public:
    PlaybackOutputGate(AudioService& audio, AudioCodec& codec)
        : audio_(audio), codec_(codec) {}

    PlaybackOutputGate(const PlaybackOutputGate&) = delete;
    PlaybackOutputGate& operator=(const PlaybackOutputGate&) = delete;

    // 形态 A（recorder 任务开头）：SetActive(true) 无条件 + 未开则开 + 置位。
    void Acquire() {
        audio_.SetExternalPlaybackActive(true);
        if (!codec_.output_enabled()) {
            codec_.EnableOutput(true);
        }
        on_ = true;
    }

    // 形态 B（三处让路恢复分支 / music 停止态外的统一取得）：仅未持有时代开。
    void AcquireIfOff() {
        if (!on_) {
            audio_.SetExternalPlaybackActive(true);
            if (!codec_.output_enabled()) {
                codec_.EnableOutput(true);
            }
            on_ = true;
        }
    }

    // 形态 C（pomodoro 每轮文件循环开头）：仅 SetActive(true)，不动输出/标志。
    void PokeExternalActive() {
        audio_.SetExternalPlaybackActive(true);
    }

    // 形态 D（pomodoro 解码环内输出前补开）：未开则开并置位；不开则不动标志
    //（与原实现一致——输出已开时标志保持原值，该历史行为逐字保留）。
    void EnsureOutputOn() {
        if (!codec_.output_enabled()) {
            codec_.EnableOutput(true);
            on_ = true;
        }
    }

    // 形态 E（三处让路分支 / music 停止态与退出清理）：持有时成对让出。
    void Release() {
        if (on_) {
            audio_.SetExternalPlaybackActive(false);
            if (codec_.output_enabled()) {
                codec_.EnableOutput(false);
            }
            on_ = false;
        }
    }

    // 形态 F（pomodoro/recorder 退出清理）：SetActive(false) 无条件 +
    // 持有且输出开着才关输出（与两处原实现的清理段逐调用一致）。
    void ReleaseForced() {
        audio_.SetExternalPlaybackActive(false);
        if (on_ && codec_.output_enabled()) {
            codec_.EnableOutput(false);
        }
        on_ = false;
    }

    bool on() const { return on_; }

private:
    AudioService& audio_;
    AudioCodec& codec_;
    bool on_ = false;  // 语义 = 原三处各自的 output 标志位
};

// esp_ae_rate_cvt 重采样器 RAII 封装。cfg 参数（complexity=2 / PERF_SPEED /
// BIT16）= 三处原配置逐字段一致；Ensure 的"参数变才重开"= music 策略（超集：
// pomodoro 每轮文件 Close 后重开、recorder 任务级一次 open 均映射为特例）。
// 缓冲所有权留调用点（MaxOutSamples/Process 裸指针接口），不改变各站点
// PsramVector/std::vector 的分配模式（33 内存布局红线）。
class PcmRateConverter {
public:
    PcmRateConverter() = default;
    ~PcmRateConverter() { Close(); }

    PcmRateConverter(const PcmRateConverter&) = delete;
    PcmRateConverter& operator=(const PcmRateConverter&) = delete;

    void Close() {
        if (handle_ != nullptr) {
            esp_ae_rate_cvt_close(handle_);
            handle_ = nullptr;
        }
    }

    // 确保以 src_rate→dest_rate/channels 打开；参数变化时先关后开（music 原策略）。
    // 失败返回 false 且 handle 置空（调用点各自降级：music/pomodoro 跳过重采样，
    // recorder 打 WARN 按原率直出——降级行为留调用点，与原实现一致）。
    bool Ensure(int src_rate, int dest_rate, int channels) {
        if (handle_ != nullptr && (src_rate_ != src_rate || channels_ != channels)) {
            Close();
        }
        if (handle_ == nullptr) {
            esp_ae_rate_cvt_cfg_t cfg = {
                .src_rate = static_cast<uint32_t>(src_rate),
                .dest_rate = static_cast<uint32_t>(dest_rate),
                .channel = static_cast<uint8_t>(channels),
                .bits_per_sample = ESP_AUDIO_BIT16,
                .complexity = 2,
                .perf_type = ESP_AE_RATE_CVT_PERF_TYPE_SPEED,
            };
            if (esp_ae_rate_cvt_open(&cfg, &handle_) != ESP_AE_ERR_OK) {
                handle_ = nullptr;
                return false;
            }
            src_rate_ = src_rate;
            channels_ = channels;
        }
        return true;
    }

    bool ready() const { return handle_ != nullptr; }

    // 输出容量上界（样本帧数×声道 的乘法留调用点，与原实现同式）。
    uint32_t MaxOutSamples(uint32_t in_samples) const {
        uint32_t max_out = 0;
        esp_ae_rate_cvt_get_max_out_sample_num(handle_, in_samples, &max_out);
        return max_out;
    }

    // 处理并返回实际输出样本帧数（out_capacity_samples = 调用点按 MaxOutSamples
    // 预分配的容量；语义 = 原 actual_out 出入参）。
    uint32_t Process(int16_t* in, uint32_t in_samples, int16_t* out,
                     uint32_t out_capacity_samples) {
        uint32_t actual = out_capacity_samples;
        esp_ae_rate_cvt_process(handle_, reinterpret_cast<esp_ae_sample_t>(in), in_samples,
                                reinterpret_cast<esp_ae_sample_t>(out), &actual);
        return actual;
    }

private:
    esp_ae_rate_cvt_handle_t handle_ = nullptr;
    int src_rate_ = 0;
    int channels_ = 0;
};

// 声道转换（模板参数 = 各站点向量类型：PsramVector/std::vector 分配模式不变）。
// 混音算式 (int32(a)+int32(b))/2 与三处原实现逐样本位等（recorder 原式第二项
// 靠整型提升到 int32，同值）。resize 语义 = 原"构造定长+下标写"（music 复用
// 缓冲 resize 同容量零分配；pomodoro/recorder 新建向量 resize 即原构造分配）。
template <typename Vec>
void StereoToMono(const Vec& in, Vec& out) {
    out.resize(in.size() / 2);
    for (size_t i = 0, j = 0; i < out.size(); ++i, j += 2) {
        out[i] = static_cast<int16_t>(
            (static_cast<int32_t>(in[j]) + static_cast<int32_t>(in[j + 1])) / 2);
    }
}

template <typename Vec>
void MonoToStereo(const Vec& in, Vec& out) {
    out.resize(in.size() * 2);
    for (size_t i = 0; i < in.size(); ++i) {
        out[i * 2] = in[i];
        out[i * 2 + 1] = in[i];
    }
}

}  // namespace rlcd_media

#endif  // __YIELDING_PLAYBACK_H__
