// 工单 62：并发与生命周期所有权定向压力脚本（宿主可跑部分；真机轮留 R2）。
//
// 覆盖表（票面"定向压力脚本"三组合，均经工单 62 三个 seam 驱动）：
//   S1 三源播放/停止交错（审计 D-01；微轮 #2 扩推流第三源 + 失败注入）：
//      music 任务级持有 × pomodoro 每轮文件 register/open/close/unregister
//      循环 × 推流会话形态（Acquire 失败即放弃不归还 = MusicPlaybackTask
//      :1497 错误路径对位），三线程随机交错 + 观察者取证——底层登记不得
//      重复/悬空/重复反注册（decoder_registry.h 引用计数+锁）。
//   S2 双源输出租约交错（审计 D-02）：两让路播放源共享同一输出控制
//      （output_lease.h OutputLeaseRegistry），随机 yield/resume/stop 交错——
//      任一源释放不得关闭另一源仍在用的共享输出（最后释放者才停）。
//   S3 窗口重入 + 录音中 SD 租约冲突组合（审计 D-03）：启动/收尾两线程
//      竞态（lifecycle_handoff.h），会话期持 fake SD 租约、remount 线程
//      穿插——状态提交与句柄取走同锁不变量 + 租约互斥不变量。
//      冲突覆盖 = **确定性注入**（t62-flaky 加固，55 R1 门禁并发跑 flaky 1 次
//      的根治）：会合状态机把 remount 尝试严格导演进"持租约窗口"、租约
//      Acquire 严格导演进"重挂载窗口"，拒绝计数断言 = 确定性期望值（==注入
//      轮数）；自由交错阶段的自然冲突计数降级为辅助观测（不参与 PASS）。
//
// 断言口径（全脚本统一，t62-flaky 复查落档）：所有 PASS 条件均为"恒零违例 /
// 收支平衡 / 终态静默 / 确定性注入期望值"四类——绿实现下由结构保证，与线程
// 交错密度无关；无任何"赌自然交错命中率"的 >0 型断言（S1/S2 复查结论：
// 同款免疫，见各段注释）。
//
// 运行：test/host/concurrency/build_and_run.ps1（check_all.ps1 conc 段）。
// 红跑取证（修复前必红）：evidence/t62/round1/red_stress_*.log。
// 确定性：固定种子；迭代量按"本机 <2s"整定，违例计数为零硬断言。
#include <atomic>
#include <chrono>
#include <cstdio>
#include <mutex>
#include <random>
#include <thread>

#include "managers/decoder_registry.h"
#include "managers/lifecycle_handoff.h"
#include "managers/output_lease.h"

namespace {

int g_checks = 0;
int g_failures = 0;

#define CHECK(cond)                                                     \
    do {                                                                \
        ++g_checks;                                                     \
        if (!(cond)) {                                                  \
            ++g_failures;                                               \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        }                                                               \
    } while (0)

// ==================== S1 三源播放/停止交错（D-01；微轮 #2 扩推流第三源） ====================

// 线程安全 fake 底层库（Open/Close 由三源线程直调，需自锁）。
// 微轮 #2：登记失败注入——每第 7 次首取尝试失败（推流 :1497 / music / pomodoro
// 三源共用的"注册失败"错误路径覆盖；命中线程分布随调度浮动 = 观测不入 PASS）。
struct StressDecoderLibrary : rlcd_media::DecoderRegistryHooks {
    std::mutex mu;
    int register_calls = 0;         // 成功登记计数（注入失败不计）
    int unregister_calls = 0;
    int first_acquire_attempts = 0; // 首取尝试计数（refs==0 时 hooks 被调 = 首取）
    bool registered = false;
    int active_users = 0;
    int double_register_violations = 0;
    int unregister_while_used = 0;
    int double_unregister_violations = 0;
    int open_while_unregistered = 0;

    bool RegisterDefault() override {
        std::lock_guard<std::mutex> lk(mu);
        if (++first_acquire_attempts % 7 == 0) {
            return false;  // 确定性注入：每第 7 次首取失败（固定节拍，种子无关）
        }
        ++register_calls;
        if (registered) ++double_register_violations;
        registered = true;
        return true;
    }
    void UnregisterDefault() override {
        std::lock_guard<std::mutex> lk(mu);
        ++unregister_calls;
        if (!registered) ++double_unregister_violations;
        if (active_users > 0) ++unregister_while_used;
        registered = false;
    }
    bool OpenDecoder() {
        std::lock_guard<std::mutex> lk(mu);
        if (!registered) {
            ++open_while_unregistered;
            return false;
        }
        ++active_users;
        return true;
    }
    void CloseDecoder() {
        std::lock_guard<std::mutex> lk(mu);
        --active_users;
    }
};

void StressS1DecoderThreeSource() {
    std::printf("-- S1 三源播放/停止交错（D-01 共享解码器登记 × 推流第三源 + 失败注入）--\n");
    // t62-flaky 调度敏感性复查：本段断言全部为"恒零违例 / 收支平衡 / 终态"型
    // ——绿实现（引用计数+锁）下结构性成立，三源线程重叠与否、多密都不影响
    // PASS（重叠命中率/注入命中分布不入断言，仅尾行观测输出）。红跑取证依赖
    // 自然交错命中违规窗口（红日志已存档 evidence/t62/round1/red_stress_s1.log）。
    // 微轮 #2：第三源 = 推流会话形态（application.cc MusicPlaybackTask 对位：
    // Acquire 失败走原"注册失败"错误路径直接放弃、不归还——无取得不归还），
    // 失败注入 = fake 每第 7 次首取固定节拍失败（确定性注入风格沿微轮 #1）。
    StressDecoderLibrary lib;
    rlcd_media::SharedDecoderRegistration reg(lib);
    std::atomic<bool> stop{false};
    std::atomic<int> observer_violations{0};
    std::atomic<int> stream_acquired{0};
    std::atomic<int> stream_released{0};
    std::atomic<int> stream_aborts{0};  // 观测：登记失败注入命中数（不入 PASS）

    // M：music 任务形态——任务级登记一次，跨多曲 open/close，任务退出归还
    std::thread music([&] {
        std::mt19937 rng(6201);
        for (int task = 0; task < 120; ++task) {
            if (!reg.Acquire()) continue;
            for (int track = 0; track < 3; ++track) {
                if (lib.OpenDecoder()) {
                    if (rng() % 4 == 0) std::this_thread::yield();
                    lib.CloseDecoder();
                }
            }
            reg.Release();
            if (rng() % 3 == 0) std::this_thread::yield();
        }
    });
    // P：pomodoro 白噪音形态——每轮文件 登记→open→解码→close→归还
    std::thread noise([&] {
        std::mt19937 rng(6202);
        for (int round = 0; round < 400; ++round) {
            if (!reg.Acquire()) continue;
            if (lib.OpenDecoder()) {
                if (rng() % 4 == 0) std::this_thread::yield();
                lib.CloseDecoder();
            }
            reg.Release();
            if (rng() % 5 == 0) std::this_thread::yield();
        }
    });
    // T：推流会话形态（微轮 #2 第三源）——会话级取得；失败注入命中即放弃
    //（对位 MusicPlaybackTask :1497 登记失败 → playback_failed → 尾清理无归还）
    std::thread stream([&] {
        std::mt19937 rng(6203);
        for (int session = 0; session < 200; ++session) {
            if (!reg.Acquire()) {
                stream_aborts.fetch_add(1);
                continue;  // 失败路径：未取得不归还（收支恒等式保持）
            }
            stream_acquired.fetch_add(1);
            if (lib.OpenDecoder()) {
                if (rng() % 4 == 0) std::this_thread::yield();
                lib.CloseDecoder();
            }
            reg.Release();
            stream_released.fetch_add(1);
            if (rng() % 3 == 0) std::this_thread::yield();
        }
    });
    // 观察者：运行中周期取证违规计数（悬空/重复登记即时可见）
    std::thread observer([&] {
        while (!stop.load()) {
            std::lock_guard<std::mutex> lk(lib.mu);
            observer_violations += lib.double_register_violations + lib.unregister_while_used +
                                   lib.double_unregister_violations +
                                   lib.open_while_unregistered;
            // 观察后清零由最终断言统一核算：这里只累计"运行中曾出现"
            lib.double_register_violations = 0;
            lib.unregister_while_used = 0;
            lib.double_unregister_violations = 0;
            lib.open_while_unregistered = 0;
            std::this_thread::yield();
        }
    });
    music.join();
    noise.join();
    stream.join();
    stop.store(true);
    observer.join();

    CHECK(observer_violations.load() == 0);  // 运行中零违规（悬空/重复形态）
    CHECK(stream_acquired.load() == stream_released.load());  // 第三源取得/归还恒等
    std::lock_guard<std::mutex> lk(lib.mu);
    CHECK(lib.register_calls == lib.unregister_calls);  // 登记/反注册收支平衡
    CHECK(!lib.registered);                             // 终态：登记已释放
    CHECK(lib.active_users == 0);                       // 终态：使用方收支平衡
    CHECK(reg.ref_count() == 0);
    std::printf("   S1 观测：register=%d unregister=%d 推流取得=%d 归还=%d 失败注入放弃=%d"
                "（收支平衡即断言，数值不入 PASS）\n",
                lib.register_calls, lib.unregister_calls, stream_acquired.load(),
                stream_released.load(), stream_aborts.load());
}

// ==================== S2 双源输出租约交错（D-02） ====================

// 线程安全 fake 共享输出控制（原子位 = audio_codec.cc 共享 output_enabled_ /
// audio_service external_playback_active_ 的宿主等价体；consumers = 压力侧
// 记账的"仍在输出的源数"，取得后置位/释放前先撤，违例计数即掉声取证点）
struct StressOutputControl : rlcd_media::IOutputControl {
    std::atomic<bool> external_active{false};
    std::atomic<bool> enabled{false};
    std::atomic<int> consumers{0};
    std::atomic<int> disable_output_while_consumer{0};
    std::atomic<int> clear_external_while_consumer{0};

    void SetExternalPlaybackActive(bool active) override {
        if (!active && consumers.load() > 0) clear_external_while_consumer.fetch_add(1);
        external_active.store(active);
    }
    bool output_enabled() const override { return enabled.load(); }
    void EnableOutput(bool enable) override {
        if (!enable && consumers.load() > 0) disable_output_while_consumer.fetch_add(1);
        enabled.store(enable);
    }
};

void StressS2OutputLeaseInterleave() {
    std::printf("-- S2 双源输出租约交错（D-02 最后释放者才停共享 codec）--\n");
    // t62-flaky 调度敏感性复查：本段断言全部为"恒零违例 / 收支平衡 / 终态"型。
    // 绿实现（租约 refcount）下违例结构性不可能：consumers 记账纪律（取得成功
    // 后 +1、释放动作前 -1）保证"关输出必在 consumers==0"，无假阳性；两源
    // 重叠密度只影响红跑取证命中率（红日志已存档 red_stress_s2.log），不影响
    // 绿的 PASS。50-150µs 播放窗保证高重叠（观测），非断言前提。免疫。
    StressOutputControl ctl;
    rlcd_media::OutputLeaseRegistry reg(ctl);
    std::atomic<bool> stop{false};
    std::atomic<int> observer_violations{0};

    // 源线程：取得（A/B/C+D 随机形态）→ 随机让路(E)/恢复(B) → 收尾(F)。
    // consumers 记账纪律：取得成功后 +1、释放动作前 -1（保证 green 实现下
    // "关输出必在 consumers==0"，红实现的私有位关闭则必被抓）。
    auto source = [&](uint32_t seed, int iters) {
        rlcd_media::PlaybackOutputGate gate(reg);
        std::mt19937 rng(seed);
        bool active = false;
        for (int i = 0; i < iters; ++i) {
            const uint32_t r = rng();
            if (!active) {
                if (r % 7 == 0) gate.PokeExternalActive();  // pomodoro 轮首 C 形态
                if (r % 3 == 0) {
                    gate.Acquire();
                } else if (r % 3 == 1) {
                    gate.EnsureOutputOn();
                } else {
                    gate.AcquireIfOff();
                }
                active = true;
                ctl.consumers.fetch_add(1);
            }
            // "播放中"窗口（拉宽双源重叠概率——纯 CPU 迭代窗口过窄，交错
            // 抓不到违规；50-150µs × 400 轮 ≈ 40ms/源，压力段仍 <1s）
            std::this_thread::sleep_for(std::chrono::microseconds(50 + r % 100));
            if (r % 4 == 0 && active) {  // 语音会话让路（形态 E）→ 稍后恢复（B）
                ctl.consumers.fetch_sub(1);
                gate.Release();
                active = false;
                if (r % 8 == 0) std::this_thread::yield();
                gate.AcquireIfOff();
                active = true;
                ctl.consumers.fetch_add(1);
            }
            if (r % 5 == 0) std::this_thread::yield();
            // 迭代尾随机收尾一轮（F），下轮重新取得——制造双源持有交替归零窗口
            if (r % 3 == 0 && active) {
                ctl.consumers.fetch_sub(1);
                gate.ReleaseForced();
                active = false;
            }
        }
        if (active) {
            ctl.consumers.fetch_sub(1);
            gate.ReleaseForced();
        }
    };
    std::thread src1(source, 6211, 400);  // music 本地播放源
    std::thread src2(source, 6212, 400);  // 白噪音/录音回放源
    std::thread observer([&] {
        while (!stop.load()) {
            observer_violations += ctl.disable_output_while_consumer.exchange(0);
            observer_violations += ctl.clear_external_while_consumer.exchange(0);
            std::this_thread::yield();
        }
    });
    src1.join();
    src2.join();
    stop.store(true);
    observer.join();
    observer_violations += ctl.disable_output_while_consumer.exchange(0);
    observer_violations += ctl.clear_external_while_consumer.exchange(0);

    CHECK(observer_violations.load() == 0);     // 全程零"关输出/清 external 踩活跃源"
    CHECK(ctl.consumers.load() == 0);           // 源记账收支平衡
    CHECK(reg.holders() == 0);                  // 租约收支平衡
    CHECK(!ctl.enabled.load());                 // 终态：共享输出已停（最后释放者）
    CHECK(!ctl.external_active.load());         // 终态：external 已清
}

// ==================== S3 窗口重入 + 录音中 SD 租约冲突组合（D-03） ====================

// fake SD 租约/重挂载（= SdcardManager IoLease + remount 互斥语义的宿主等价体：
// 存在租约持有者时 TryRemount 拒绝；remounting 期间 Acquire 失败返回 false，
// 会话侧据此放弃本次启动 = startRecording 的租约失败路径）
struct StressSdLeases {
    std::mutex mu;
    int lease_count = 0;
    bool remounting = false;
    int remount_ok_while_leased = 0;    // 防御性违规计数（fake 构造上必 0）
    int acquire_rejected_by_remount = 0;  // 重挂载中拒绝租约（合法拒绝，覆盖计数）
    int remount_rejected_by_lease = 0;    // 录音中拒绝重挂载（合法拒绝，覆盖计数）

    bool Acquire() {
        std::lock_guard<std::mutex> lk(mu);
        if (remounting) {
            ++acquire_rejected_by_remount;
            return false;
        }
        ++lease_count;
        return true;
    }
    void Release() {
        std::lock_guard<std::mutex> lk(mu);
        if (lease_count > 0) --lease_count;
    }
    int count() {
        std::lock_guard<std::mutex> lk(mu);
        return lease_count;
    }
    bool TryRemount() {
        std::lock_guard<std::mutex> lk(mu);
        if (lease_count > 0) {
            ++remount_rejected_by_lease;
            return false;
        }
        if (lease_count > 0) ++remount_ok_while_leased;  // 不可达（防御）
        remounting = true;
        return true;
    }
    void EndRemount() {
        std::lock_guard<std::mutex> lk(mu);
        remounting = false;
    }
};

void StressS3LifecycleWindowAndSdLease() {
    std::printf("-- S3 窗口重入 + 录音中 SD 租约冲突组合（D-03 同锁交接）--\n");
    constexpr int kIdle = 0;
    constexpr int kRecording = 1;
    rlcd_media::LifecycleHandoff h(kIdle);
    StressSdLeases sd;
    static int fake_handles[2] = {0, 0};
    static int stale_handle = 0;

    std::atomic<int> active_sessions{0};   // 已提交且未收尾的会话数（绿≤1）
    std::atomic<int> max_active_seen{0};   // 观察者采样峰值（V6：双会话=窗口重入）
    std::atomic<int> started{0};
    std::atomic<int> finalized_ok{0};
    std::atomic<int> session_finalize_failed{0};  // 自家 Finalize 被拒 = 句柄被干扰
    std::atomic<int> stale_finalize_succeeded{0}; // 陈旧 own 收尾竟成功 = 无所有权比对
    std::atomic<int> window_snapshots{0};         // (idle, 句柄未归还) 中间态采样
    std::atomic<bool> stop{false};
    // 起跑屏障：五个线程全部就绪后同时开跑——否则会话线程可能在对抗线程
    // 被调度前就跑完（Windows 线程启动延迟 ms 级 > 会话工作段 µs 级），
    // 覆盖计数全零（首轮实测教训：会话 500/500 零冲突 = 伪覆盖）。
    std::atomic<int> ready{0};
    std::atomic<bool> go{false};
    auto wait_go = [&] {
        ready.fetch_add(1);
        while (!go.load()) std::this_thread::yield();
    };
    // 工作段下限自旋（Windows sleep_for µs 粒度不可靠，可能被取整为 0；
    // 自旋保证持锁窗口 ≥ 数 µs，对抗线程有稳定采样目标）
    auto burn = [](int n) {
        volatile int v = 0;
        for (int i = 0; i < n; ++i) v += i;
        (void)v;
    };

    // ======== 阶段一：确定性冲突注入（t62-flaky 加固，票面裁决口径：断言从
    // "赌交错"改"导演交错"）========
    // 背景：R1 版 S3 的 remount_rejected_by_lease>0 / acquire_rejected_by_remount>0
    // 两条覆盖断言依赖自由线程交错命中冲突窗——55 R1 门禁与设备构建并发跑时
    // flaky 1 次（无并发重跑 ×3 全绿）。本阶段以会合状态机把冲突**导演**成
    // 必然事件：注入 A = remount 尝试严格落在"会话持租约窗口"内（必被拒），
    // 注入 B = 租约 Acquire 严格落在"重挂载窗口"内（必被拒）；拒绝计数断言
    // = 确定性期望值（== 注入轮数）。自由交错阶段（阶段二）的自然冲突计数
    // 降级为辅助观测，不再参与 PASS。
    constexpr int kInjectRounds = 8;
    std::atomic<int> inj_step{0};            // 会合状态机（步进定义见下）
    std::atomic<int> inj_remount_rejected{0}; // 注入 A：持租约窗口内 TryRemount 被拒次数
    std::atomic<int> inj_acquire_rejected{0}; // 注入 B：重挂载窗口内 Acquire 被拒次数
    std::atomic<int> inj_protocol_violations{0}; // 会合超时 / 窗口内意外返回值
    // 状态机（每轮）：0 初始 → 1 持租约会话已提交 → 2 remount 已尝试
    //   → 3 会话已收尾还租约 → 4 remounting 进行中 → 5 Acquire 已尝试
    //   → 6 remount 已结束（进入下一轮）。
    // 有界自旋等待（协议 bug 时记违规退出而非挂死 CI）。
    auto wait_step = [](std::atomic<int>& step, int expected) {
        for (long i = 0; i < 30000000L; ++i) {
            if (step.load() == expected) return true;
            std::this_thread::yield();
        }
        return false;
    };
    // 注入会话方（= startRecording/FinalizeInTask 的宿主等价体，单线程导演期）
    std::thread inj_session([&] {
        void* const own = &fake_handles[0];
        for (int r = 0; r < kInjectRounds; ++r) {
            // 注入 A：建立持租约的已提交会话（导演期无竞争，两步必成功）
            auto lk = h.TryStart();
            if (!lk.owns_lock() || !sd.Acquire()) {
                inj_protocol_violations.fetch_add(1);
                return;
            }
            h.CommitStart(lk, kRecording, own);
            lk.unlock();
            inj_step.store(1);  // 持租约窗口开启：请 remount 方尝试
            if (!wait_step(inj_step, 2)) {
                inj_protocol_violations.fetch_add(1);
                return;
            }
            // 收尾：还租约 + 句柄归还同临界区（FinalizeInTask 同构）
            {
                auto lk2 = h.Lock();
                sd.Release();
                if (!h.FinalizeLocked(lk2, own)) inj_protocol_violations.fetch_add(1);
            }
            inj_step.store(3);  // 租约已归还：允许 remount 方进入注入 B 窗口
            if (!wait_step(inj_step, 4)) {
                inj_protocol_violations.fetch_add(1);
                return;
            }
            // 注入 B：重挂载窗口内启动 → Acquire 必被拒 → 放弃启动（状态不提交）
            {
                auto lk3 = h.TryStart();
                if (!lk3.owns_lock()) {
                    inj_protocol_violations.fetch_add(1);
                    return;
                }
                if (sd.Acquire()) {
                    inj_protocol_violations.fetch_add(1);  // 重挂载中竟取得租约
                    sd.Release();
                } else {
                    inj_acquire_rejected.fetch_add(1);     // 期望路径：被拒
                }
                // 放弃启动 = AbortStart（lk3 析构解锁，状态保持 idle）
            }
            inj_step.store(5);
            if (!wait_step(inj_step, 6)) {
                inj_protocol_violations.fetch_add(1);
                return;
            }
        }
    });
    // 注入重挂载方（= remount() 的宿主等价体）
    std::thread inj_remount([&] {
        for (int r = 0; r < kInjectRounds; ++r) {
            if (!wait_step(inj_step, 1)) {
                inj_protocol_violations.fetch_add(1);
                return;
            }
            // 注入 A：持租约窗口内 TryRemount → 必被拒（录音中重挂载拒绝语义）
            if (sd.TryRemount()) {
                inj_protocol_violations.fetch_add(1);  // 持租约竟重挂载成功
                sd.EndRemount();
            } else {
                inj_remount_rejected.fetch_add(1);     // 期望路径：被拒
            }
            inj_step.store(2);
            if (!wait_step(inj_step, 3)) {
                inj_protocol_violations.fetch_add(1);
                return;
            }
            // 注入 B：静默期（租约已还）→ 重挂载必成功；持窗口等会话方 Acquire
            if (!sd.TryRemount()) inj_protocol_violations.fetch_add(1);
            inj_step.store(4);
            if (!wait_step(inj_step, 5)) {
                inj_protocol_violations.fetch_add(1);
                sd.EndRemount();
                return;
            }
            sd.EndRemount();
            inj_step.store(6);
        }
    });
    inj_session.join();
    inj_remount.join();
    CHECK(inj_remount_rejected.load() == kInjectRounds);  // 确定性：录音中重挂载逐次被拒
    CHECK(inj_acquire_rejected.load() == kInjectRounds);  // 确定性：重挂载中启动逐次被拒
    CHECK(inj_protocol_violations.load() == 0);           // 会合协议/窗口期望零违例
    std::printf("   S3 注入：remount被拒=%d/%d 租约被拒=%d/%d（确定性期望值断言）\n",
                inj_remount_rejected.load(), kInjectRounds,
                inj_acquire_rejected.load(), kInjectRounds);

    // ======== 阶段二：自由交错浸泡（恒零违例型断言，交错密度不参与 PASS）========

    // 会话线程（= startRecording → 录音工作 → FinalizeInTask 的宿主等价体；
    // 目标提交数 + 尝试上限：失败尝试快速重试不耗尽迭代预算——首轮实测
    // remounter 高占空下 300 次尝试只成交 2 单，覆盖退化）
    auto session = [&](int idx, uint32_t seed, int target_committed) {
        std::mt19937 rng(seed);
        void* const own = &fake_handles[idx];
        wait_go();
        int committed = 0;
        for (int attempt = 0; attempt < 20000 && committed < target_committed; ++attempt) {
            auto lk = h.TryStart();
            if (!lk.owns_lock()) {
                std::this_thread::yield();  // 忙/句柄未归还：拒绝重入（预期路径）
                continue;
            }
            if (!sd.Acquire()) {
                burn(200);  // 重挂载进行中：放弃本次启动（lk 解锁 = AbortStart）
                continue;
            }
            h.CommitStart(lk, kRecording, own);
            started.fetch_add(1);
            ++committed;
            active_sessions.fetch_add(1);  // 提交后、放锁前（与收尾侧对称，无采样偏差）
            lk.unlock();
            // 录音工作段（remount 线程此间尝试重挂载 → 必被租约拒绝）
            burn(3000 + static_cast<int>(rng() % 4000));
            // 收尾（= FinalizeInTask）：资源取走（还租约）+ 状态提交 + 句柄归还同临界区
            {
                auto lk2 = h.Lock();
                sd.Release();
                if (h.FinalizeLocked(lk2, own)) {
                    finalized_ok.fetch_add(1);
                } else {
                    session_finalize_failed.fetch_add(1);  // 句柄被陈旧收尾干扰（红信号）
                }
                active_sessions.fetch_sub(1);  // 收尾锁内递减（观察者峰值判定的对称点）
            }
        }
    };
    // 陈旧收尾注入线程（= 审计 D-03 场景：旧任务迟到收尾，own 已非在位句柄）
    std::thread stale_injector([&] {
        wait_go();
        while (!stop.load()) {
            if (h.Finalize(&stale_handle)) {
                stale_finalize_succeeded.fetch_add(1);  // 绿：所有权比对必拒 → 恒 0
            }
            burn(200);
        }
    });
    // 重挂载线程（录音中 SD 租约冲突组合的对抗方；成功重挂载后留出间隔——
    // 真实 remount 不连发，连发会把会话饿死导致覆盖退化）
    std::thread remounter([&] {
        wait_go();
        while (!stop.load()) {
            if (sd.TryRemount()) {
                burn(20000);  // 重挂载进行中（数十 µs 窗口：会话侧 Acquire 必有机会被拒）
                sd.EndRemount();
                burn(30000);  // 重挂载间歇（会话取得租约的窗口）
            } else {
                burn(2000);   // 被租约拒绝（录音中）——稍后重试，拒绝计数即覆盖证明
            }
        }
    });
    // 观察者：同锁快照采样中间态 + 会话峰值
    std::thread observer([&] {
        wait_go();
        while (!stop.load()) {
            const auto snap = h.snapshot();
            if (snap.state == kIdle && snap.handle != nullptr) {
                window_snapshots.fetch_add(1);  // (idle, 句柄未归还) = D-03 窗口暴露
            }
            int cur = active_sessions.load();
            int prev = max_active_seen.load();
            while (cur > prev && !max_active_seen.compare_exchange_weak(prev, cur)) {
            }
        }
    });
    std::thread s0(session, 0, 6301, 50);
    std::thread s1(session, 1, 6302, 50);
    while (ready.load() < 5) std::this_thread::yield();
    go.store(true);
    s0.join();
    s1.join();
    stop.store(true);
    stale_injector.join();
    remounter.join();
    observer.join();

    CHECK(window_snapshots.load() == 0);          // 窗口零暴露（状态提交+句柄归还同锁）
    CHECK(stale_finalize_succeeded.load() == 0);  // 陈旧收尾全拒（所有权比对）
    CHECK(session_finalize_failed.load() == 0);   // 自家收尾全成（句柄零干扰）
    CHECK(max_active_seen.load() <= 1);           // 单会话互斥（窗口重入根除）
    CHECK(started.load() == finalized_ok.load()); // 提交/收尾收支平衡
    CHECK(sd.remount_ok_while_leased == 0);       // 录音中重挂载零成功（防御性，构造上恒 0）
    CHECK(sd.count() == 0);                       // 终态：租约收支平衡
    CHECK(active_sessions.load() == 0);
    CHECK(h.state() == kIdle);                    // 终态静默
    CHECK(h.handle() == nullptr);
    // 自然交错冲突计数 = 辅助观测（t62-flaky：不再作 PASS 条件——覆盖证明由
    // 阶段一确定性注入承担；此值随调度波动，>0 常见但非必需）
    std::printf("   S3 覆盖：会话=%d 收尾=%d 峰值会话=%d | 自然交错观测(不入PASS)：重挂载被拒=%d 租约被拒=%d\n",
                started.load(), finalized_ok.load(), max_active_seen.load(),
                sd.remount_rejected_by_lease, sd.acquire_rejected_by_remount);
}

}  // namespace

int main() {
    std::printf("== 工单 62 并发/生命周期定向压力（宿主部分）==\n");
    StressS1DecoderThreeSource();
    StressS2OutputLeaseInterleave();
    StressS3LifecycleWindowAndSdLease();
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    if (g_failures == 0) {
        std::printf("ALL STRESS PASSED\n");
        return 0;
    }
    return 1;
}
