#ifndef __LIFECYCLE_HANDOFF_H__
#define __LIFECYCLE_HANDOFF_H__

// 生命周期交接 seam（工单 62 / 审计 D-03）。
//
// 背景（审计 D-03，Medium-High）：录音/回放任务收尾先暴露 IDLE、任务稍后
// 才清句柄（recorder_manager.cc FinalizeInTask 先 state_.store(IDLE)，
// WriterTask 尾段才 writer_task_=nullptr）；startRecording 只据状态重建
// buffer/FILE*/任务。另一 UI/串口入口在窗口内进入 → 替换成员 → 旧任务
// 收尾无条件清句柄 → 新会话句柄丢失（stopRecording 等待即刻穿透、新任务
// 脱管）。playRecording/PlaybackTask 同构。
//
// 修复（工单 62 裁决：状态提交与资源取走同锁 + 所有权转移）：
// - TryStart 在同一临界区内检查「状态==idle 且 句柄已归还」——句柄未归还
//   = 旧任务未完全退出 = 窗口关闭（启动先取得旧任务所有权：要么句柄已在
//   收尾临界区内归还，要么拒绝进入）；
// - CommitStart 在调用者持有的同一锁内落定状态+句柄（先句柄后状态：无锁
//   读者见到 busy 时句柄必已写入）；
// - Finalize/FinalizeLocked 在同一临界区内提交 idle + 取走句柄，且带所有权
//   比对（own_handle 与在位句柄一致才收——陈旧任务的迟到收尾不得误清
//   新会话句柄）；扩展收尾（文件/ring/tap/租约等资源取走）经 Lock() +
//   FinalizeLocked 与状态提交同临界区完成。
//
// 热路径纪律：state() 为无锁原子读（tap 回调/UI 轮询用，与改造前同价）；
// handle()/snapshot() 加锁读（停止等待轮询/压力观测用，低频）。
// 宿主可测：纯 std 件零 ESP 依赖（test_framework §30 + stress S3；设备侧
// own_handle = xTaskGetCurrentTaskHandle()，宿主 = fake 指针值）。
#include <atomic>
#include <cassert>
#include <mutex>

namespace rlcd_media {

// 单状态机 + 单任务句柄槽的生命周期交接（录音 writer / 回放 playback 经
// 同一 state 互斥 = 共享一个槽位；busy 值由调用方传入区分）。
class LifecycleHandoff {
public:
    explicit LifecycleHandoff(int idle_state) : idle_(idle_state), state_(idle_state) {}

    LifecycleHandoff(const LifecycleHandoff&) = delete;
    LifecycleHandoff& operator=(const LifecycleHandoff&) = delete;

    // 同锁一致快照（状态+句柄；压力观测/断言用——无锁分别读会跨过渡窗口）
    struct Snapshot {
        int state;
        void* handle;
    };

    // 无锁热路径读（tap 回调 / UI 轮询 / 消息分派前置判定）
    int state() const { return state_.load(); }

    // 加锁读（停止等待轮询等低频路径）
    void* handle() const {
        std::lock_guard<std::mutex> lk(mu_);
        return handle_;
    }

    Snapshot snapshot() const {
        std::lock_guard<std::mutex> lk(mu_);
        return Snapshot{state_.load(), handle_};
    }

    // 启动窗口：同锁检查「idle 且句柄已归还」。成功 = 返回持锁的
    // unique_lock（调用者持锁完成资源构建/旧成员取走，然后 CommitStart；
    // 失败路径直接 return/rollback = 解锁即放弃，状态不动）；
    // 失败 = 返回未持锁的 unique_lock（owns_lock()==false）。
    std::unique_lock<std::mutex> TryStart() {
        std::unique_lock<std::mutex> lk(mu_);
        if (state_.load() != idle_ || handle_ != nullptr) {
            lk.unlock();
        }
        return lk;
    }

    // 提交启动（契约：持 TryStart 返回的锁）：句柄先落、状态后落（同临界区
    // 内完成——无锁读者见 busy 时句柄必已在位）。
    void CommitStart(const std::unique_lock<std::mutex>& lk, int busy_state,
                     void* task_handle) {
        assert(lk.owns_lock() && lk.mutex() == &mu_ && "CommitStart 须持 TryStart 锁");
        (void)lk;
        handle_ = task_handle;
        state_.store(busy_state);
    }

    // 任务收尾（独立形态）：idle 提交 + 句柄取走同锁 + 所有权比对。
    // 返回 false = own_handle 非在位所有者（陈旧任务迟到收尾），不动共享状态。
    bool Finalize(void* own_handle) {
        std::lock_guard<std::mutex> lk(mu_);
        return FinalizeCritical(own_handle);
    }

    // 收尾扩展入口：调用者在同一临界区清理更多成员（文件/租约/tap/ring/
    // 回放进度等）——Lock() 持锁 → 资源取走 → FinalizeLocked → 解锁。
    std::unique_lock<std::mutex> Lock() { return std::unique_lock<std::mutex>(mu_); }

    bool FinalizeLocked(const std::unique_lock<std::mutex>& lk, void* own_handle) {
        assert(lk.owns_lock() && lk.mutex() == &mu_ && "FinalizeLocked 须持 Lock() 锁");
        (void)lk;
        return FinalizeCritical(own_handle);
    }

private:
    // 临界区内收尾核心：所有权比对 → 句柄取走 → idle 提交（先句柄后状态，
    // 与 CommitStart 对称：无锁读者见 idle 时句柄必已归还）。
    bool FinalizeCritical(void* own_handle) {
        if (handle_ != own_handle) {
            return false;
        }
        handle_ = nullptr;
        state_.store(idle_);
        return true;
    }

    const int idle_;
    mutable std::mutex mu_;
    std::atomic<int> state_;
    void* handle_ = nullptr;  // 锁保护（TryStart/Commit/Finalize/snapshot/handle）
};

}  // namespace rlcd_media

#endif  // __LIFECYCLE_HANDOFF_H__
