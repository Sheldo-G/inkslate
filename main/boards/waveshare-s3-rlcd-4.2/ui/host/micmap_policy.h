#ifndef RLCD_UI_HOST_MICMAP_POLICY_H
#define RLCD_UI_HOST_MICMAP_POLICY_H

#include <cstdint>

namespace rlcd_ui {
namespace host {
namespace micmap {

// micmap 诊断命令内存守卫 / 堆核算纯判定段（工单 29；宿主可测，设备与
// test_framework.cc 同一事实来源，模式同 managers/time_sync.h 工单 20）。
//
// 背景（工单 14 回归移交，evidence/t14/r6_misc_commands.log、r6b_micmap_retry.log）：
// - r6：内存边际态（webcfg selftest 残留，internal free=30515）执行 micmap，
//   4-slot 重配触发 TX STD 通道 DMA 重分配，i2s_alloc_dma_desc 失败 →
//   esp_codec_dev audio_codec_data_i2s.c set_drv_fs STD 分支对 reconfig 失败
//   执行 `*(int *) 0 = 0`（组件内故意写空，无法在本仓修复）→ Core0
//   StoreProhibited panic。唯一防线 = 进入重配前拒绝内存不足的执行。
// - r6b：洁净态（free=46087）执行成功，但共享 TX STD 通道被 4-slot 重配带到
//   32bit/立体声（DMA 链 6×1920B）且恢复路径未回放生产序列归还（残留
//   −9628B、largest 25600→15872）→ 下次会话 alloc/free 高峰 tlsf_free 双重
//   释放断言复位。修复 = 恢复路径回放生产 open/close 序列 + 前后堆核算，
//   残留超阈值即显式告警（DMA 链未完整归还的可观测签名）。

// 执行前守卫阈值（工单 27 Comments 建议①的执行化；建议值为 40KB，经工单 29
// verify_a/b/c 真机现场标定下调为 36KB——正常 idle（WiFi+MQTT 在线）internal
// free 实测 40.6-46K，40KB 阈值会误拒合法运行（verify_c 两次 40659 拒绝现场））。
// 量纲 = heap_caps_get_free_size(MALLOC_CAP_INTERNAL)，与 heapstat/工单 19/23
// 的 20KB 安全线同口径。4-slot 重配瞬时需为 RX TDM (960→1920B) 与 TX STD
// (512→1920B) 各重分配 6 个内部 DMA 缓冲（先 free 后 alloc，净增 ~14KB、
// 单块 ~2KB）；36KB 下限在 r6 崩溃态（30515，拒绝）与正常 idle（40.6K+，放行）
// 之间，且自身扣除 14KB 瞬时后仍余 ~22K。
constexpr int32_t kMinInternalFreeBytes = 36 * 1024;
// 最大连续块下限：碎片化防线（r6 崩溃态的特征是 selftest 搅动后大块稀缺，
// 单块 DMA 需求仅 ~2KB）；正常 idle largest 实测 25600，webcfg 残留态 17408。
constexpr int32_t kMinLargestBlockBytes = 8 * 1024;

struct Preflight {
    bool allowed;
    // 拒绝原因 key（设备侧拼提示文案、宿主侧断言）；allowed 时恒为 nullptr。
    const char* reason;
};

// 执行前守卫：internal_free / largest_block 为执行时刻
// heap_caps_get_free_size / get_largest_free_block(MALLOC_CAP_INTERNAL) 采样。
inline Preflight MicMapPreflight(int64_t internal_free, int64_t largest_block) {
    if (internal_free < kMinInternalFreeBytes) {
        return Preflight{false, "internal_free"};
    }
    if (largest_block < kMinLargestBlockBytes) {
        return Preflight{false, "largest_block"};
    }
    return Preflight{true, nullptr};
}

// 恢复路径堆核算阈值：正常子系统波动为百字节级（t25/t26 平台期零累积），
// r6b 滞留签名 9628B；2KB 取两者之间，超标 = DMA 链未完整归还。核算采样点
// 的已知不对称：free_after 时播放块 out_chunk(~960B internal) 仍在作用域内，
// 由 2KB 阈值吸收，不构成误报。
constexpr int64_t kMaxHeapResidualBytes = 2 * 1024;

// micmap 结束后 internal free 相对执行前是否残留超标（free_before/free_after
// 同口径采样；after ≥ before 恒 false）。
inline bool MicMapHeapResidualExceeded(int64_t free_before, int64_t free_after) {
    return (free_before - free_after) > kMaxHeapResidualBytes;
}

}  // namespace micmap
}  // namespace host
}  // namespace rlcd_ui

#endif  // RLCD_UI_HOST_MICMAP_POLICY_H
