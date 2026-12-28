// 板级媒体共享资源桥实现（工单 62 微轮 #2：推流路径 = 第三源接线）。
// 协议/回落语义见 main/media_resource_bridge.h；共享实例见 yielding_playback.h。
#include "media_resource_bridge_board.h"

#include "application.h"  // Application::GetAudioService（回调期惰性解析）
#include "board.h"        // Board::GetAudioCodec（回调期惰性解析）
#include "media_resource_bridge.h"
#include "yielding_playback.h"  // SharedDecoderRegistrationInstance / SharedOutputLease

namespace {

// ---- 解码器登记（D-01 第三源）：绑定 R1 引用计数+锁共享注册 ----
bool AcquireDecoderRegistration() {
    return rlcd_media::SharedDecoderRegistrationInstance().Acquire();
}
void ReleaseDecoderRegistration() {
    rlcd_media::SharedDecoderRegistrationInstance().Release();
}

// ---- 输出租约（D-02 第三源）：绑定 R1 共享租约注册表（三让路站点同款单实例）----
rlcd_media::OutputLeaseRegistry& SharedLease() {
    auto* codec = Board::GetInstance().GetAudioCodec();
    return rlcd_media::SharedOutputLease(Application::GetInstance().GetAudioService(), *codec);
}
void AcquireOutputLease() { SharedLease().Acquire(); }
void ReleaseOutputLease() { SharedLease().Release(); }
void RefreshOutputIfHeld() { SharedLease().RefreshOutputIfHeld(); }

}  // namespace

namespace rlcd_media_shared {

void InstallBoardMediaBridges() {
    InstallDecoderRegistrationHooks({AcquireDecoderRegistration, ReleaseDecoderRegistration});
    InstallOutputLeaseHooks({AcquireOutputLease, ReleaseOutputLease, RefreshOutputIfHeld});
}

}  // namespace rlcd_media_shared
