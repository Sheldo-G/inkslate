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
// - SetExternalPlaybackActive/EnableOutput 的调用位置与条件逐处映射到
//   PlaybackOutputGate 的具名方法（Acquire/AcquireIfOff/PokeExternalActive/
//   EnsureOutputOn/Release/ReleaseForced），每个方法 = 原三处某一形态的
//   逐调用等价体，注释标注来源。
// - 工单 62（审计 D-02）：PlaybackOutputGate 的持有位从对象私有重构为共享
//   输出租约引用计数（managers/output_lease.h，最后释放者停 codec + 清
//   external）——形态 A–F 的方法名与调用点位置不变，语义映射见 output_lease.h
//   头注释；三站点经 SharedOutputLease 共用同一注册表。
//
// 同形段范围（本头收敛的全部内容）：
// 1. InVoiceSession —— 语音链路占用判定（三处逐字相同）；
// 2. PlaybackOutputGate —— 让路输出门（共享租约版，定义在 output_lease.h；
//    本头提供设备侧 CodecOutputControl 绑定 + SharedOutputLease 单实例）；
// 3. PcmRateConverter —— esp_ae_rate_cvt 重采样器 RAII 封装（建毁/参数变重开）；
// 4. StereoToMono/MonoToStereo —— 声道转换（模板保留各站点向量类型；混音算式
//    (int32+int32)/2 三处同值，recorder 原隐式提升写法结果逐样本位等）。
#include <cstddef>
#include <cstdint>

#include <esp_ae_rate_cvt.h>
#include <esp_audio_dec_default.h>           // 工单 62：设备侧解码器登记 hooks
#include <esp_audio_simple_dec_default.h>    // 工单 62：设备侧解码器登记 hooks

#include "application.h"    // DeviceState / kDeviceState*
#include "audio_codec.h"    // AudioCodec::output_enabled/EnableOutput
#include "audio_service.h"  // AudioService::SetExternalPlaybackActive
#include "decoder_registry.h"  // 工单 62 / 审计 D-01：共享解码器登记（引用计数+锁）
#include "output_lease.h"      // 工单 62 / 审计 D-02：共享输出租约（refcount）
#include "pcm_resample_guard.h"  // v1.5 缺陷 #5：缩块防溢出守卫 + EOF 裁切

namespace rlcd_media {

// 设备侧底层登记 hooks（工单 62 / 审计 D-01）：绑定 esp_audio_* 全局默认解码器
// 四函数。RegisterDefault 内两步任一失败即回滚已成步（与 pomodoro_manager 原
// 错误路径的清理语义一致），返回 false 走调用方原有"注册失败"分支。
class EspDecoderRegistryHooks : public DecoderRegistryHooks {
public:
    bool RegisterDefault() override {
        if (esp_audio_dec_register_default() != ESP_AUDIO_ERR_OK) {
            return false;
        }
        if (esp_audio_simple_dec_register_default() != ESP_AUDIO_ERR_OK) {
            esp_audio_dec_unregister_default();
            return false;
        }
        return true;
    }
    void UnregisterDefault() override {
        esp_audio_simple_dec_unregister_default();
        esp_audio_dec_unregister_default();
    }
};

// 进程级共享解码器注册（music 本地播放任务 × pomodoro 白噪音任务两源共用；
// 首个 Acquire 落底层登记、最后一个 Release 落底层反注册）。函数级 static =
// C++11 魔静态，并发首调线程安全。注意 main/application.cc 推流播放路径
// （板级无关的上游代码）仍直接 register/unregister 同一全局库——第三源
// 协调留后续票（工单 62 票面范围 = 两管理器，见票 Comments）。
inline SharedDecoderRegistration& SharedDecoderRegistrationInstance() {
    static EspDecoderRegistryHooks hooks;
    static SharedDecoderRegistration registration(hooks);
    return registration;
}

// 语音链路占用期间（连接/聆听/播报）判定——三处让路轮询的同款谓词。
// music_player 的 `|| app.IsMusicPlaying()` 扩展条件留在其调用点（让路策略差异）。
inline bool InVoiceSession(DeviceState state) {
    return state == kDeviceStateConnecting || state == kDeviceStateListening ||
           state == kDeviceStateSpeaking;
}

// 设备侧共享输出控制（工单 62 / 审计 D-02）：绑定 AudioService::
// SetExternalPlaybackActive 与 AudioCodec::output_enabled/EnableOutput
//（audio_codec.cc:75-81 的共享位翻转语义；宿主 fake 见 test_framework §29）。
class CodecOutputControl : public IOutputControl {
public:
    CodecOutputControl(AudioService& audio, AudioCodec& codec)
        : audio_(audio), codec_(codec) {}

    void SetExternalPlaybackActive(bool active) override {
        audio_.SetExternalPlaybackActive(active);
    }
    bool output_enabled() const override { return codec_.output_enabled(); }
    void EnableOutput(bool enable) override { codec_.EnableOutput(enable); }

private:
    AudioService& audio_;
    AudioCodec& codec_;
};

// 进程级共享输出租约注册表：三让路站点（music 本地播放 / pomodoro 白噪音 /
// recorder 回放）共用同一 codec 输出路径 = 同一租约注册表，最后释放者停
// codec + 清 external（审计 D-02 裁决，原对象私有 on_ 位废除）。函数级
// static = C++11 魔静态，并发首调线程安全；首调即绑定板级单例（Board::
// GetInstance 的 audio/codec 唯一实例，三站点传参恒同）。
inline OutputLeaseRegistry& SharedOutputLease(AudioService& audio, AudioCodec& codec) {
    static CodecOutputControl ctl(audio, codec);
    static OutputLeaseRegistry lease(ctl);
    return lease;
}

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
        src_rate_ = 0;
        dest_rate_ = 0;
        channels_ = 0;
        chunk_guard_.OnReset();
    }

    // 确保以 src_rate→dest_rate/channels 打开；参数变化时先关后开（music 原策略）。
    // 失败返回 false 且 handle 置空（调用点各自降级：music/pomodoro 跳过重采样，
    // recorder 打 WARN 按原率直出——降级行为留调用点，与原实现一致）。
    bool Ensure(int src_rate, int dest_rate, int channels) {
        if (handle_ != nullptr &&
            (src_rate_ != src_rate || dest_rate_ != dest_rate || channels_ != channels)) {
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
            dest_rate_ = dest_rate;
            channels_ = channels;
            chunk_guard_.OnReset();
        }
        return true;
    }

    bool ready() const { return handle_ != nullptr; }

    // 输出容量上界（样本帧数×声道 的乘法留调用点，与原实现同式）。
    uint32_t MaxOutSamples(uint32_t in_samples) const {
        if (handle_ == nullptr || in_samples == 0) {
            return 0;
        }
        uint32_t max_out = 0;
        esp_ae_rate_cvt_get_max_out_sample_num(handle_, in_samples, &max_out);
        return max_out;
    }

    // 处理并返回实际输出样本帧数（out_capacity_samples = 调用点按 MaxOutSamples
    // 预分配的容量；语义 = 原 actual_out 出入参）。
    // v1.5 缺陷 #5：esp_audio_effects v1.2.1 `fa_resample_process` 在输入块长度小于
    // 历史最大块长度时会堆越界写爆下游缓冲并踩坏内部 `coef_table`，遇缩块时自动
    // 重开同参句柄并检查返回码 + 夹紧输出长度。
    uint32_t Process(int16_t* in, uint32_t in_samples, int16_t* out,
                     uint32_t out_capacity_samples) {
        if (handle_ == nullptr || in == nullptr || out == nullptr ||
            in_samples == 0 || out_capacity_samples == 0) {
            return 0;
        }
        if (chunk_guard_.ShouldReopenForChunk(in_samples)) {
            const int saved_src = src_rate_;
            const int saved_dest = dest_rate_;
            const int saved_ch = channels_;
            Close();
            if (!Ensure(saved_src, saved_dest, saved_ch)) {
                return 0;
            }
        }
        uint32_t actual = out_capacity_samples;
        const esp_ae_err_t ret =
            esp_ae_rate_cvt_process(handle_, reinterpret_cast<esp_ae_sample_t>(in), in_samples,
                                    reinterpret_cast<esp_ae_sample_t>(out), &actual);
        if (ret == ESP_AE_ERR_OK) {
            chunk_guard_.OnProcessed(in_samples);
        }
        return PcmResampleChunkGuard::ClampActualOut(ret == ESP_AE_ERR_OK, actual,
                                                     out_capacity_samples);
    }

private:
    esp_ae_rate_cvt_handle_t handle_ = nullptr;
    int src_rate_ = 0;
    int dest_rate_ = 0;
    int channels_ = 0;
    PcmResampleChunkGuard chunk_guard_;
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
