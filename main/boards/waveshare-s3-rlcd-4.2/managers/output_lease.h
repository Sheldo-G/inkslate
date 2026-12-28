#ifndef __OUTPUT_LEASE_H__
#define __OUTPUT_LEASE_H__

// 共享输出租约 seam（工单 62 / 审计 D-02）。
//
// 背景（审计 D-02，High confidence）：让路播放的输出门（原 yielding_playback.h
// PlaybackOutputGate）持有位是对象私有——music/白噪音/录音回放各实例各自
// on_ 直接驱动 codec_.EnableOutput 与 audio_.SetExternalPlaybackActive
//（audio_codec.cc:75-81 翻的是共享 output_enabled_ 位）。两条源共用同一
// codec 时，一个源结束/让路会关闭另一源仍在输出（或录音链路仍在用）的
// 共享输出 → 掉声/串音。
//
// 修复（工单 62 裁决：输出租约 refcount）：OutputLeaseRegistry 以引用计数
// +互斥管理共享输出——首个取得者开输出并置 external，**最后释放者**才停
// codec 并清 external；各 PlaybackOutputGate 实例的 held_ 只表示"本门是否
// 参与租约"，不再直接决定共享输出开关。
//
// 形态 A–F 与原三站点调用的映射（t34 提取纪律的具名方法保留；工单 62 把
// "持有位语义"重构为"租约参与"）：
//   A Acquire         = 取得租约（未持有时）+ external 无条件刷新（原形态保留）
//   B AcquireIfOff    = 仅未持有时取得租约
//   C PokeExternalActive = 仅置 external（不取租约；F 收尾负责不泄漏）
//   D EnsureOutputOn  = 未持有即取得租约（原"未开则开+置位"扩展为"输出中
//                       必持租约"——他源已开输出时本门也入册，正是 D-02 修复点）
//   E Release         = 持有时归还租约（最后归还者停 codec+清 external）
//   F ReleaseForced   = 归还租约；未持有但 poke 过 → 仅在无人持有时收 external
//                       （原"无条件 SetActive(false)"收敛为最后释放者语义，
//                       不再误踩其他活跃源——票面裁决）
//
// 宿主可测性：IOutputControl 为共享输出控制 seam（设备侧 CodecOutputControl
// 绑定 AudioService+AudioCodec，见 yielding_playback.h；宿主注入 fake 驱动
// 双源交错断言，见 test_framework.cc §29 与 test/host/concurrency S2）。
#include <mutex>

namespace rlcd_media {

// 共享输出控制 seam（= AudioService::SetExternalPlaybackActive +
// AudioCodec::output_enabled/EnableOutput 的抽象）
class IOutputControl {
public:
    virtual ~IOutputControl() = default;
    virtual void SetExternalPlaybackActive(bool active) = 0;
    virtual bool output_enabled() const = 0;
    virtual void EnableOutput(bool enable) = 0;
};

// 共享输出租约注册表（引用计数 + 互斥；进程级单实例见 yielding_playback.h
// SharedOutputLease——三让路站点共用同一 codec/输出路径）。
class OutputLeaseRegistry {
public:
    explicit OutputLeaseRegistry(IOutputControl& ctl) : ctl_(ctl) {}

    OutputLeaseRegistry(const OutputLeaseRegistry&) = delete;
    OutputLeaseRegistry& operator=(const OutputLeaseRegistry&) = delete;

    // 取得一份租约：external 无条件刷新（原 A/B 形态的 SetActive(true)），
    // 首个持有者负责补开输出。
    void Acquire() {
        std::lock_guard<std::mutex> lk(mu_);
        ctl_.SetExternalPlaybackActive(true);
        if (holders_ == 0 && !ctl_.output_enabled()) {
            ctl_.EnableOutput(true);
        }
        ++holders_;
    }

    // 归还一份租约：最后持有者停 codec + 清 external（票面裁决语义）。
    // 无持有时防御性忽略（多余 Release 不动共享输出）。
    void Release() {
        std::lock_guard<std::mutex> lk(mu_);
        if (holders_ == 0) {
            return;
        }
        if (--holders_ == 0) {
            ctl_.SetExternalPlaybackActive(false);
            if (ctl_.output_enabled()) {
                ctl_.EnableOutput(false);
            }
        }
    }

    // 形态 C：仅置 external（防省电定时器关输出），不参与租约计数。
    void PokeExternal() {
        std::lock_guard<std::mutex> lk(mu_);
        ctl_.SetExternalPlaybackActive(true);
    }

    // 持有租约期间的防御性输出刷新（工单 62 微轮 #2：推流解码环内"手动保持
    // 功放开启"原语义的租约化对位）：输出被外部行为者（省电定时器/语音路径
    // 竞态）关闭时补开；无人持有时 no-op（非持有者不得越过租约踩共享输出）。
    void RefreshOutputIfHeld() {
        std::lock_guard<std::mutex> lk(mu_);
        if (holders_ > 0 && !ctl_.output_enabled()) {
            ctl_.EnableOutput(true);
        }
    }

    // 形态 F 的 poke 收尾：仅在无人持有租约时清 external（不泄漏、不踩他源）。
    void ClearExternalIfUnheld() {
        std::lock_guard<std::mutex> lk(mu_);
        if (holders_ == 0) {
            ctl_.SetExternalPlaybackActive(false);
        }
    }

    // 当前租约持有数（观测/断言用）。
    int holders() const {
        std::lock_guard<std::mutex> lk(mu_);
        return holders_;
    }

private:
    IOutputControl& ctl_;
    mutable std::mutex mu_;
    int holders_ = 0;
};

// 让路输出门（三站点各持一实例；held_ = 本门参与租约，poked_ = 未持租约时
// 的 C 形态 external 置位记账）。方法形态 A–F 与调用点的对位见文件头注释。
class PlaybackOutputGate {
public:
    explicit PlaybackOutputGate(OutputLeaseRegistry& lease) : lease_(lease) {}

    PlaybackOutputGate(const PlaybackOutputGate&) = delete;
    PlaybackOutputGate& operator=(const PlaybackOutputGate&) = delete;

    // 形态 A（recorder 回放任务开头）：取得租约 + external 无条件刷新。
    void Acquire() {
        if (held_) {
            lease_.PokeExternal();  // 原 A 的 SetActive(true) 无条件形态保留
        } else {
            lease_.Acquire();
            held_ = true;
            poked_ = false;
        }
    }

    // 形态 B（三处让路恢复分支 / music 停止态外的统一取得）：仅未持有时取得。
    void AcquireIfOff() {
        if (!held_) {
            lease_.Acquire();
            held_ = true;
            poked_ = false;
        }
    }

    // 形态 C（pomodoro 每轮文件循环开头）：仅置 external，不动租约。
    void PokeExternalActive() {
        lease_.PokeExternal();
        if (!held_) {
            poked_ = true;
        }
    }

    // 形态 D（pomodoro 解码环内输出前补开）：输出中必持租约（D-02 修复点——
    // 他源已开输出时本门也入册，任一源释放不再误关共享输出）。
    void EnsureOutputOn() {
        if (!held_) {
            lease_.Acquire();
            held_ = true;
            poked_ = false;
        }
    }

    // 形态 E（三处让路分支 / music 停止态与退出清理）：持有时归还租约。
    void Release() {
        if (held_) {
            lease_.Release();
            held_ = false;
        }
    }

    // 形态 F（pomodoro/recorder 退出清理）：归还租约；未持有但 poke 过 →
    // 仅无人持有时收 external（原无条件 SetActive(false) 的收敛，见文件头）。
    void ReleaseForced() {
        if (held_) {
            lease_.Release();
            held_ = false;
        } else if (poked_) {
            lease_.ClearExternalIfUnheld();
        }
        poked_ = false;
    }

    bool on() const { return held_; }

private:
    OutputLeaseRegistry& lease_;
    bool held_ = false;   // 本门是否持有共享输出租约（原私有 on_ 位的替代）
    bool poked_ = false;  // C 形态置 external 的收尾记账（F 不泄漏）
};

}  // namespace rlcd_media

#endif  // __OUTPUT_LEASE_H__
