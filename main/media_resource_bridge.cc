// 媒体共享资源桥实现（工单 62 微轮 #2）：函数指针表 + 互斥。设计契约见头注释
//（main/media_resource_bridge.h）——安装状态启动期一次写入、终生不变；读取侧
// 仍加锁拷贝指针后在锁外调用（安装/读取理论并发安全，回调内不再进本锁）。
#include "media_resource_bridge.h"

#include <mutex>

namespace rlcd_media_shared {
namespace {

std::mutex& BridgeMutex() {
    static std::mutex mu;
    return mu;
}

DecoderRegistrationHooks g_dec_hooks{};
OutputLeaseHooks g_lease_hooks{};

}  // namespace

void InstallDecoderRegistrationHooks(const DecoderRegistrationHooks& hooks) {
    std::lock_guard<std::mutex> lk(BridgeMutex());
    // 成员含 null = 视为卸载（半安装状态不可表达，取得/归还必须成对生效）
    if (hooks.acquire != nullptr && hooks.release != nullptr) {
        g_dec_hooks = hooks;
    } else {
        g_dec_hooks = DecoderRegistrationHooks{};
    }
}

void InstallOutputLeaseHooks(const OutputLeaseHooks& hooks) {
    std::lock_guard<std::mutex> lk(BridgeMutex());
    if (hooks.acquire != nullptr && hooks.release != nullptr &&
        hooks.refresh_if_held != nullptr) {
        g_lease_hooks = hooks;
    } else {
        g_lease_hooks = OutputLeaseHooks{};
    }
}

int BridgeAcquireDecoderRegistration() {
    bool (*acquire)() = nullptr;
    {
        std::lock_guard<std::mutex> lk(BridgeMutex());
        acquire = g_dec_hooks.acquire;
    }
    if (acquire == nullptr) {
        return -1;  // 未安装：调用方回落原直通
    }
    return acquire() ? 1 : 0;
}

bool BridgeReleaseDecoderRegistration() {
    void (*release)() = nullptr;
    {
        std::lock_guard<std::mutex> lk(BridgeMutex());
        release = g_dec_hooks.release;
    }
    if (release == nullptr) {
        return false;
    }
    release();
    return true;
}

bool BridgeAcquireOutputLease() {
    void (*acquire)() = nullptr;
    {
        std::lock_guard<std::mutex> lk(BridgeMutex());
        acquire = g_lease_hooks.acquire;
    }
    if (acquire == nullptr) {
        return false;
    }
    acquire();
    return true;
}

bool BridgeReleaseOutputLease() {
    void (*release)() = nullptr;
    {
        std::lock_guard<std::mutex> lk(BridgeMutex());
        release = g_lease_hooks.release;
    }
    if (release == nullptr) {
        return false;
    }
    release();
    return true;
}

bool BridgeRefreshOutputIfHeld() {
    void (*refresh)() = nullptr;
    {
        std::lock_guard<std::mutex> lk(BridgeMutex());
        refresh = g_lease_hooks.refresh_if_held;
    }
    if (refresh == nullptr) {
        return false;
    }
    refresh();
    return true;
}

}  // namespace rlcd_media_shared
