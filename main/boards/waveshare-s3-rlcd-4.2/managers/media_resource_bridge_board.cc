// 板级媒体共享资源桥实现（工单 62 微轮 #2：推流路径 = 第三源接线）。
// 协议/回落语义见 main/media_resource_bridge.h；共享实例见 yielding_playback.h。
#include "media_resource_bridge_board.h"

#include "application.h"  // Application::GetAudioService（回调期惰性解析）
#include "board.h"        // Board::GetAudioCodec（回调期惰性解析）
#include "display/display.h"    // 工单 65：互斥屏示提示（SetChatMessage system）
#include "media_exclusion_policy.h"  // 工单 65：录音活跃判据（宿主断言同源）
#include "media_resource_bridge.h"
#include "recorder_manager.h"   // 工单 65：录音源状态/停止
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

// ---- 录音/推流互斥（工单 65）：推流启动路径的录音源查/停 ----
// 活跃判据 = MediaRecorderActive(getState())（RECORDING/PAUSED；PLAYING 回放
// 不互斥——62 租约治理，票面范围外）。停录音 = stopRecording（幂等，同步
// 等待 writer ≤3s）+ 屏示提示（home 对话态 system 横幅，pomodoro"时间到"
// 同款通道；文案板级硬编码中文——Lang 39 语言模板零改动，先例纪律）。
bool IsRecorderActive() {
    return rlcd_media::MediaRecorderActive(
        static_cast<int>(RecorderManager::getInstance().getState()));
}
void StopRecorderForStream() {
    RecorderManager::getInstance().stopRecording();
    auto* display = Board::GetInstance().GetDisplay();
    if (display != nullptr) {
        display->SetChatMessage("system",
                                "AI 推流播放已开始：录音已自动停止（录音与推流不可同时使用）");
    }
}

}  // namespace

namespace rlcd_media_shared {

void InstallBoardMediaBridges() {
    InstallDecoderRegistrationHooks({AcquireDecoderRegistration, ReleaseDecoderRegistration});
    InstallOutputLeaseHooks({AcquireOutputLease, ReleaseOutputLease, RefreshOutputIfHeld});
    InstallRecorderExclusionHooks({IsRecorderActive, StopRecorderForStream});  // 工单 65
}

}  // namespace rlcd_media_shared
