#ifndef OTA_GUARD_POLICY_H
#define OTA_GUARD_POLICY_H

// OTA 调用守护状态机（工单 55，纯判定段——设备 application.cc
// RunGuardedOtaCall 与宿主断言测试同一事实来源；activation_retry_policy.h
// 姊妹件，零依赖仅 <cstdint>）。
//
// 守护模型：常驻唯一 worker 任务执行阻塞 OTA 调用（CheckVersion/Activate），
// 主调方 EventGroup 限时等待 kActivationCallBudgetMs；超时 → worker 标记
// Abandoned（僵尸，等组件自然返回后自清理），主调方按 ESP_ERR_TIMEOUT 进
// 退避记账。**worker 唯一 → 僵尸至多 1 个，零堆积泄漏**（45s 预算 × 10 轮
// 若每轮新建任务会堆积 10 个挂起任务 ≈ 数十 KB 栈 + TLS 上下文，不可接受）。
//
// 状态迁移全表（3 态 4 迁移，宿主断言穷举）：
//   Idle      + post        → Busy       （投递新调用）
//   Busy      + timeout     → Abandoned  （预算耗尽，僵尸化）
//   Busy      + done        → Idle       （正常返回）
//   Abandoned + worker_done → Idle       （迟到自清理，结果丢弃）
// 拒绝迁移（判定函数返回 false / 状态不变）：
//   Busy/Abandoned + post   → 拒绝（CanPost=false：上一轮仍挂起 → 本轮直接
//                              计失败，零新调用零泄漏增长）
//   Idle + timeout/done     → 非法（不可能：无在途调用）
//   Abandoned + timeout     → 非法（已放弃的调用不再重复判超时）
//
// 竞态注记（设备侧实现按此纪律）：
// - worker 迟到返回：先写 result、再迁状态（Abandoned→Idle）、后置 done 位；
//   若此刻主调方已投递新轮（状态 Busy），worker 侧迁移**不成立**（迁移函数
//   对 Busy+worker_done 无定义——设备实现用 CAS Abandoned→Idle，失败即说明
//   新轮已在途，属异常序，断言不可达：新轮投递前提是状态 Idle）。
// - 残留 done 位：主调方投递前 Clear-before-post 覆盖（迟到 worker 置位时
//   主调方已不在等待，位残留无害）。

#include <cstdint>

enum OtaGuardState : int {
    kOtaGuardIdle = 0,       // worker 空闲等待投递
    kOtaGuardBusy = 1,       // 调用在途（主调方限时等待中）
    kOtaGuardAbandoned = 2,  // 预算耗尽，worker 僵尸化等待组件自然返回
};

// 能否投递新调用（仅 Idle 可投递；Busy/Abandoned = 上一轮仍挂起 → 跳过）
inline bool OtaGuardCanPost(int state) {
    return state == kOtaGuardIdle;
}

// 投递成功后的状态（Idle → Busy；非法态原样返回）
inline int OtaGuardOnPost(int state) {
    return state == kOtaGuardIdle ? kOtaGuardBusy : state;
}

// 主调方预算超时（Busy → Abandoned；其余非法原样返回）
inline int OtaGuardOnTimeout(int state) {
    return state == kOtaGuardBusy ? kOtaGuardAbandoned : state;
}

// worker 完成（正常 Busy→Idle；迟到 Abandoned→Idle 结果丢弃；Idle 非法原样）
inline int OtaGuardOnWorkerDone(int state) {
    return state == kOtaGuardIdle ? state : kOtaGuardIdle;
}

// 僵尸判定（Abandoned = worker 未归，ota_ 等共享对象不可释放——
// ActivationTask 尾部 ota_.reset() 的守卫条件，防迟到 worker 访问悬垂指针）
inline bool OtaGuardHasZombie(int state) {
    return state == kOtaGuardAbandoned;
}

#endif  // OTA_GUARD_POLICY_H
