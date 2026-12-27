#ifndef RLCD_UI_APPS_WAV_FORMAT_H
#define RLCD_UI_APPS_WAV_FORMAT_H

// WAV/RIFF 头解析——单一实现（工单 34 第 3 项：合并 music_player.cc 的 FILE 版
// chunk 链走查与 recorder_model.cc 的 44 字节规范头版两份实现；纯 stdio/内存，
// 零 ESP 依赖，宿主可测——断言见 ui/tests/test_framework.cc TestWavFormatUnified，
// 覆盖真机两来源样本：用户录音 rec_*.wav 与构造的带 LIST chunk 音乐 WAV）。
//
// 解析规则（= 合并前 music_player 走查器，逐条保持）：
// - RIFF....WAVE 魔数；chunk 链最多走 32 个（容忍 LIST 等附加 chunk，
//   奇数长度 chunk 带 1 字节 pad）；
// - "fmt "（size>=16）须在 "data" 之前出现；format tag != 1（非 PCM）判无效；
// - PCM16/声道数/采样率的更严校验由调用方按各自契约执行（合并前 music_player
//   在解析器内拒绝 bits!=16/声道越界/零采样率，现移到其调用点，拒绝条件不变；
//   recorder 回放侧历来由 PlaybackTask 自校验 bits/声道，保持不变）；
// - data_size 截断钳制：文件实际大小 < 声明 data 末尾时以实际剩余为准
//   （actual_size 由调用方探测传入；0 = 未知/不钳制——合并前 fstat 语义等价，
//   宿主端无可靠 fstat(fileno)，故参数化）。工单 51（审计 P2）：钳制算式全程
//   u64（旧 u32 相加在畸形大 size 下回绕、绕过钳制）；actual_size < data_offset
//   （声明负载起点越过 EOF）判畸形整体无效。
#include <cstddef>
#include <cstdint>
#include <cstdio>

namespace rlcd_ui {

struct WavFormatInfo {
    bool valid = false;         // 魔数/chunk 链/PCM 校验全过才 true
    uint16_t channels = 0;
    uint32_t sample_rate = 0;
    uint32_t byte_rate = 0;
    uint16_t bits_per_sample = 0;
    uint32_t data_offset = 0;   // data chunk 负载起点（fseek 目标）
    uint32_t data_size = 0;     // data chunk 字节数（截断文件按 actual_size 钳制）
};

// FILE 版（music_player 本地播放路径）：从当前位置（通常 0）走 chunk 链。
// actual_size = 文件实际字节数（调用方 fstat/stat 探测；0 = 不钳制）。
WavFormatInfo ParseWavHeaderFile(FILE* fp, uint64_t actual_size);

// 内存版（recorder_model 44 字节规范头路径）：解析缓冲区前 len 字节。
// bytes=nullptr 或 len 不足安全返回 invalid。
WavFormatInfo ParseWavHeaderMemory(const void* bytes, size_t len);

}  // namespace rlcd_ui

#endif  // RLCD_UI_APPS_WAV_FORMAT_H
