#ifndef __MEDIA_RESOURCE_BRIDGE_H__
#define __MEDIA_RESOURCE_BRIDGE_H__

// 媒体共享资源桥（工单 62 微轮 #2：推流路径 = 解码器/输出第三源接线）。
//
// 背景（工单 62 R1 邻接发现）：application.cc 推流播放路径
//（PlayMusicFromUrl / MusicPlaybackTask）是全局解码器登记与共享输出标志的
// 第三消费方，直接调 esp_audio_*_register_default / unregister_default 与
// SetExternalPlaybackActive——与板级媒体源（music 本地播放 / pomodoro 白噪音 /
// recorder 回放）同场时仍持审计 D-01/D-02 原风险（抢先反注册使另一源悬空、
// 一源结束踩掉仍在输出的共享 external/codec）。
//
// application.cc 是板级无关上游代码，不能包含板级 seam 头（managers/
// decoder_registry.h、managers/output_lease.h 位于板级目录）——故设本桥：
// 板级启动期安装回调（boards/waveshare-s3-rlcd-4.2/managers/
// media_resource_bridge_board.cc，绑定 R1 的引用计数+锁共享实例），推流路径
// 经 Bridge* 函数调用；**未安装 = 返回未安装值 → 调用点回落原直通语义**
//（其他板型零回归）。安装状态启动期一次写入、终生不变，取得/归还两侧所见
// 恒一致（无需簿记分支；未持有侧的多余归还在共享实例内防御性忽略）。
//
// 宿主可测：本头 + media_resource_bridge.cc 零 ESP 依赖（纯函数指针表+互斥），
// test_framework §31 以 fake hooks 驱动推流会话分支矩阵（正常完成/任务创建
// 失败/安定窗中断/HTTP 失败/注册失败/解码失败 × 已安装/未安装回落）断言
// 逐分支取得-归还恰好配对；conc S1 扩三源交错（music×pomodoro×stream +
// 失败注入）。调用点行号对位表见 application.cc 各处"工单 62 微轮 #2"注释。
namespace rlcd_media_shared {

// ---- 解码器登记桥（审计 D-01 第三源）----
// 返回：1 = 经共享登记（引用计数+锁）取得成功；0 = 共享登记失败（调用方走
// 原"注册默认解码器失败"错误路径，不得调归还）；-1 = 桥未安装（调用方回落
// 原直通 esp_audio_* 两步注册）。
int BridgeAcquireDecoderRegistration();
// true = 已经共享登记归还；false = 未安装（调用方回落原直通 unregister）。
bool BridgeReleaseDecoderRegistration();

// ---- 输出租约桥（审计 D-02 第三源）----
// true = 经共享输出租约取得（refcount，最后释放者停 codec + 清 external）；
// false = 未安装（调用方回落原直通 SetExternalPlaybackActive(true)）。
bool BridgeAcquireOutputLease();
// true = 已经租约归还；false = 未安装（回落原直通 SetActive(false)）。
bool BridgeReleaseOutputLease();
// true = 已执行持租约防御性输出刷新（外部行为者关了输出则补开）；
// false = 未安装（回落原直通 if(!output_enabled()) EnableOutput(true)）。
bool BridgeRefreshOutputIfHeld();

// ---- 录音/推流互斥桥（工单 65：三源同场产品互斥）----
// 推流启动收口（application.cc PlayMusicFromUrl）为 main 层板级无关代码，
// 录音源活跃判定/停止在板级（RecorderManager）——经本桥查询/执行，模式与
// 上两桥同款（62 先例）：板级启动期安装，未安装回落直通（其他板型无录音
// 能力，互斥检查恒 false = 零回归）。判定纯函数在板级 managers/
// media_exclusion_policy.h（宿主断言同源），本桥只透传。
// true = 录音活跃（RECORDING/PAUSED；调用方应先停录音再启推流）。
bool BridgeIsRecorderActive();
// 停录音 + 屏示互斥提示（板级 hook 内含文案与收尾）；未安装 = no-op。
void BridgeStopRecorderForStream();

// ---- 安装侧（板级启动期调用一次；成员含 null = 视为卸载回落直通）----
struct DecoderRegistrationHooks {
    bool (*acquire)();  // true = 共享登记取得成功
    void (*release)();
};
struct OutputLeaseHooks {
    void (*acquire)();
    void (*release)();
    void (*refresh_if_held)();
};
struct RecorderExclusionHooks {
    bool (*is_active)();        // 录音活跃判定（RECORDING/PAUSED）
    void (*stop_for_stream)();  // 停录音 + 屏示提示
};
void InstallDecoderRegistrationHooks(const DecoderRegistrationHooks& hooks);
void InstallOutputLeaseHooks(const OutputLeaseHooks& hooks);
void InstallRecorderExclusionHooks(const RecorderExclusionHooks& hooks);

}  // namespace rlcd_media_shared

#endif  // __MEDIA_RESOURCE_BRIDGE_H__
