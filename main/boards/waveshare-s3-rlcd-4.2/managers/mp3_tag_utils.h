#ifndef __MP3_TAG_UTILS_H__
#define __MP3_TAG_UTILS_H__

// MP3 ID3v2 标签显式跳过（工单 38）。
//
// 背景：esp_audio_simple_dec 的通用 ES parser 理论上认识 ID3（库内含
// ID3/Xing/VBRI 字符串表），但本地文件路径在本票之前从未真机实证
//（工单 15 实测的是无标签 HTTP 裸流）。用户文件带 38-47KB ID3v2
//（含 APIC 封面图），横跨 10+ 个 4KB 读块——解码前显式跳过，消除对
// 闭源 parser 行为的不确定性；跳过失败则回到文件头交给 parser 兜底。
//
// 用法：fopen 后调用一次；返回跳过的字节数（0 = 无标签或验证失败）。
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace rlcd_media {

// 从 head[10]（ID3 魔数起）解析 synchsafe 标签尺寸；非 ID3 返回 -1。
inline long Mp3Id3v2TagSize(const uint8_t* head) {
    if (std::memcmp(head, "ID3", 3) != 0) return -1;
    const long size = ((static_cast<long>(head[6]) & 0x7F) << 21) |
                      ((static_cast<long>(head[7]) & 0x7F) << 14) |
                      ((static_cast<long>(head[8]) & 0x7F) << 7) |
                      (static_cast<long>(head[9]) & 0x7F);
    // v2.3/v2.4 footer 标志（flags bit4）：标签尾多 10 字节
    return 10 + size + ((head[5] & 0x10) ? 10 : 0);
}

// 从 head[10] 解析大端（非 synchsafe）标签尺寸；非 ID3 返回 -1。
// ID3v2.3 规范是大端编码，v2.4 才改 synchsafe——实际工具两种都有写出
//（用户文件 v2.3 却用 synchsafe），两种编码都验证后择优。
inline long Mp3Id3v2TagSizeBE(const uint8_t* head) {
    if (std::memcmp(head, "ID3", 3) != 0) return -1;
    return 10 + ((static_cast<long>(head[6]) << 24) | (static_cast<long>(head[7]) << 16) |
                 (static_cast<long>(head[8]) << 8) | static_cast<long>(head[9]));
}

inline bool Mp3HasFrameSyncAt(FILE* fp, long offset) {
    uint8_t b[2];
    if (offset < 0 || std::fseek(fp, offset, SEEK_SET) != 0) return false;
    if (std::fread(b, 1, 2, fp) != 2) return false;
    return b[0] == 0xFF && (b[1] & 0xE0) == 0xE0;
}

// 跳过文件头 ID3v2 标签：synchsafe/大端两种尺寸编码分别验证帧同步，
// 命中者生效；都不命中 → rewind 回 0（parser 自行处理）。
// 成功后文件位置 = 首个音频帧（或 0）。返回跳过字节数。
inline long Mp3SkipId3v2(FILE* fp) {
    if (fp == nullptr) return 0;
    uint8_t head[10];
    std::rewind(fp);
    if (std::fread(head, 1, sizeof(head), fp) != sizeof(head)) {
        std::rewind(fp);
        return 0;
    }
    const long syncsafe = Mp3Id3v2TagSize(head);
    const long bigendian = Mp3Id3v2TagSizeBE(head);
    if (syncsafe > 0 && Mp3HasFrameSyncAt(fp, syncsafe)) {
        std::fseek(fp, syncsafe, SEEK_SET);
        return syncsafe;
    }
    if (bigendian > 0 && bigendian != syncsafe && Mp3HasFrameSyncAt(fp, bigendian)) {
        std::fseek(fp, bigendian, SEEK_SET);
        return bigendian;
    }
    std::rewind(fp);
    return 0;
}

}  // namespace rlcd_media

#endif  // __MP3_TAG_UTILS_H__
