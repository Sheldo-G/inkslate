#ifndef __DECODER_REGISTRY_H__
#define __DECODER_REGISTRY_H__

// 全局默认解码器登记 seam（工单 62 / 审计 D-01）。
//
// 背景（审计 D-01，High confidence）：music_player.cc 与 pomodoro_manager.cc 各自
// 对全局默认解码器库做 register/unregister（music 任务级一次、pomodoro 每轮
// 文件一次），互不协调——重复登记（库若非计数则第二次失败）、抢先反注册
//（一方退出把另一方正在使用的登记拆掉 → 悬空）。
//
// 修复（工单 62 裁决：引用计数 + 锁）：底层登记动作抽成 DecoderRegistryHooks
// 接口（宿主注入 fake 驱动并发交错断言；设备侧 EspDecoderRegistryHooks 绑定
// esp_audio_dec_register_default / esp_audio_simple_dec_register_default 与
// 对应 unregister，见 yielding_playback.h），共享注册器做引用计数 + 互斥：
// 首个 Acquire 落底层登记，最后一个 Release 落底层反注册；期间的
// Acquire/Release 只动计数——任一源先退出不会拆掉另一源正在使用的登记。
//
// 使用方（设备侧两任务）各持一份计数，Acquire/Release 与原有
// register/unregister 调用点 1:1 对位（错误路径语义不变：Acquire 失败 =
// 原"注册失败"分支）。注意：任务以 vTaskDeleteWithCaps 结束不回栈，
// Release 必须显式成对调用（不能依赖 RAII 析构）。
#include <mutex>

namespace rlcd_media {

// 底层全局解码器登记动作（设备 = esp_audio_* 四函数；宿主 = fake 计数取证）
class DecoderRegistryHooks {
public:
    virtual ~DecoderRegistryHooks() = default;
    virtual bool RegisterDefault() = 0;  // true = 底层登记成功
    virtual void UnregisterDefault() = 0;
};

// 共享解码器注册（引用计数 + 互斥；进程级单实例见 yielding_playback.h
// SharedDecoderRegistrationInstance）。线程安全：music/pomodoro 两任务并发
// Acquire/Release 经内部锁串行化。
class SharedDecoderRegistration {
public:
    explicit SharedDecoderRegistration(DecoderRegistryHooks& hooks) : hooks_(hooks) {}

    SharedDecoderRegistration(const SharedDecoderRegistration&) = delete;
    SharedDecoderRegistration& operator=(const SharedDecoderRegistration&) = delete;

    // 取得一份登记（首个持有者执行底层登记；底层失败不计入、返回 false，
    // 调用方按各自原有错误路径处理）。
    bool Acquire() {
        std::lock_guard<std::mutex> lk(mu_);
        if (refs_ > 0) {
            ++refs_;  // 已有登记在位：只动计数，不重复登记
            return true;
        }
        if (!hooks_.RegisterDefault()) {
            return false;  // 底层登记失败：不计入（与原"注册失败"错误路径同语义）
        }
        refs_ = 1;
        return true;
    }

    // 归还一份登记（最后一个持有者执行底层反注册；无持有时防御性忽略——
    // 重复 Release 不再打到全局库，消除审计 D-01 的重复反注册形态）。
    void Release() {
        std::lock_guard<std::mutex> lk(mu_);
        if (refs_ == 0) {
            return;
        }
        if (--refs_ == 0) {
            hooks_.UnregisterDefault();
        }
    }

    // 当前持有计数（观测/断言用）。
    int ref_count() const {
        std::lock_guard<std::mutex> lk(mu_);
        return refs_;
    }

private:
    DecoderRegistryHooks& hooks_;
    mutable std::mutex mu_;
    int refs_ = 0;
};

}  // namespace rlcd_media

#endif  // __DECODER_REGISTRY_H__
