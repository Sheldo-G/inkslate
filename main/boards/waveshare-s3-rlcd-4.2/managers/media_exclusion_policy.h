#ifndef __MEDIA_EXCLUSION_POLICY_H__
#define __MEDIA_EXCLUSION_POLICY_H__

// 录音/推流产品互斥策略（工单 65，纯判定段——设备 recorder_manager.cc /
// media_resource_bridge_board.cc 与宿主断言测试同一事实来源；57/55 政策头
// 先例，零依赖仅 <cstdint>）。
//
// 背景（v1.4.3 发布轮发现 2，用户裁决 2026-12-28）：推流 TLS + 白噪音 +
// 录音三源同场时内部 SRAM 水位实测 2416B（stress.log t57.6）——远低于
// 20480B 安全线；设备存活/恢复 45.9K/无 OOM，但三源同场超出已验证内存
// 包络。**产品裁决 = 录音与推流互斥**（启一方自动停另一方 + 屏示提示）；
// 白噪音（pomodoro）与任一方共存不变（两源包络已验证：v143 白噪音+录音
// 同场启动 ✓ / 推流+白噪音 = 62 R1 压力轮覆盖）。
//
// 全入口一致（互斥单实现位，四入口全收口）：
// - 录音启动收口 = RecorderManager::startRecording（串口 rec start / UI 按键
//   recorder_page / device_services 桥〔MCP/语音〕三入口均调它）；
// - 推流启动收口 = Application::PlayMusicFromUrl（MCP self.music.play_url /
//   串口 music stream / 语音均调它）——main 层经 media_resource_bridge
//   RecorderExclusionHooks 查/停录音（62 桥模式同款；未安装回落直通 =
//   其他板型无录音能力零回归）。
// 判定同源：本头纯函数被两侧实现 + 宿主断言消费——入口矩阵（3 启动 kind ×
// 8 活跃态）单点定义，杜绝双轨漂移。
//
// 活跃判据（复用既有状态源，零新全局标志——票面指定 62 seam 同款纪律）：
// - 推流活跃 = Application::IsMusicPlaying()（既有 atomic music_playing_）；
// - 录音活跃 = RecorderManager::getState() ∈ {RECORDING, PAUSED}（PAUSED =
//   RECORDING+语音会话派生态，writer 仍活跃同属互斥）；PLAYING（回放）不
//   互斥——回放×推流同场由 62 输出租约/解码登记 seam 治理（票面范围外）。

#include <cstdint>

namespace rlcd_media {

// 启动方 kind（互斥检查的发起源）
enum MediaExclKind : int {
    kMediaExclStartRecording = 0,  // 启动录音
    kMediaExclStartStream = 1,     // 启动推流（AI 推流播放）
    kMediaExclStartNoise = 2,      // 启动白噪音（pomodoro）
};

// 三源当前活跃态快照（判定入参；启动方自身字段不参与判定）
struct MediaExclActivity {
    bool recording;  // 录音活跃（RECORDING/PAUSED）
    bool streaming;  // 推流活跃（IsMusicPlaying）
    bool noise;      // 白噪音活跃（pomodoro 运行）
};

// 互斥动作（消费方按此执行：停对方 + 屏示，或直接启动）
enum MediaExclAction : int {
    kMediaExclProceed = 0,           // 直接启动（对方不活跃 / 白噪音恒共存）
    kMediaExclStopStreamFirst = 1,   // 启动录音 → 先停推流 + 屏示提示
    kMediaExclStopRecorderFirst = 2, // 启动推流 → 先停录音 + 屏示提示
};

// 核心判定（3 kind × 8 活跃态全矩阵宿主断言穷举）：
// - 启录音：推流活跃 → 停推流；否则直通（白噪音共存不动）
// - 启推流：录音活跃 → 停录音；否则直通（白噪音共存不动）
// - 启白噪音：恒直通（与任一方共存不变——票面裁决）
inline MediaExclAction MediaExclusionCheck(MediaExclKind starting,
                                           const MediaExclActivity& act) {
    switch (starting) {
        case kMediaExclStartRecording:
            return act.streaming ? kMediaExclStopStreamFirst : kMediaExclProceed;
        case kMediaExclStartStream:
            return act.recording ? kMediaExclStopRecorderFirst : kMediaExclProceed;
        case kMediaExclStartNoise:
            return kMediaExclProceed;
    }
    return kMediaExclProceed;
}

// 录音活跃判据（RecorderManager::State 数值入参：IDLE=0/RECORDING=1/
// PAUSED=2/PLAYING=3——PAUSED 派生态 writer 仍活跃属互斥；PLAYING 回放
// 不互斥，62 租约治理）
inline bool MediaRecorderActive(int recorder_state) {
    return recorder_state == 1 || recorder_state == 2;
}

// 共存合法态不变量（互斥执行后恒真；录音×推流永不同时活跃）：
// 任意两源组合中仅 recording×streaming 非法，白噪音参与的组合全合法。
inline bool MediaCoexistenceLegal(const MediaExclActivity& a) {
    return !(a.recording && a.streaming);
}

}  // namespace rlcd_media

#endif  // __MEDIA_EXCLUSION_POLICY_H__
