// WAV/RIFF 头解析单一实现（工单 34 第 3 项）。
// 走查器逻辑自 music_player.cc ParseWavHeader 原样搬移（含 32-chunk guard、
// fmt-before-data、奇数 pad、u32 回绕的截断钳制算式）；输入源抽象为 FILE/内存
// 两个轻量 Source（无虚函数/无 std::function，模板双实例化，设备与宿主同源）。
// 字节序为 RIFF 规范小端；本实现自写（MIT），不来自任何 GPL 项目。
#include "ui/apps/wav_format.h"

#include <cstring>

namespace rlcd_ui {
namespace {

uint32_t GetU32Le(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

uint16_t GetU16Le(const uint8_t* p) {
    return static_cast<uint16_t>(p[0] | (p[1] << 8));
}

struct FileSource {
    FILE* fp;
    size_t Read(void* dst, size_t n) { return std::fread(dst, 1, n, fp); }
    long Tell() { return std::ftell(fp); }
    bool Seek(long pos) { return std::fseek(fp, pos, SEEK_SET) == 0; }
};

struct MemorySource {
    const uint8_t* data;
    size_t len;
    size_t pos = 0;
    size_t Read(void* dst, size_t n) {
        const size_t avail = (pos < len) ? len - pos : 0;
        const size_t got = (n < avail) ? n : avail;
        if (got > 0) {
            std::memcpy(dst, data + pos, got);
            pos += got;
        }
        return got;
    }
    long Tell() { return static_cast<long>(pos); }
    bool Seek(long p) {
        if (p < 0 || static_cast<size_t>(p) > len) return false;
        pos = static_cast<size_t>(p);
        return true;
    }
};

// 走 chunk 链找 "fmt " 与 "data"（容忍 LIST 等附加 chunk；奇数长度带 pad）。
// actual_size=0 表示实际大小未知（不做截断钳制）。
template <typename Src>
WavFormatInfo ParseWavChunks(Src& src, uint64_t actual_size) {
    WavFormatInfo info;
    uint8_t head[12];
    if (src.Read(head, sizeof(head)) != sizeof(head)) return info;
    if (std::memcmp(head, "RIFF", 4) != 0 || std::memcmp(head + 8, "WAVE", 4) != 0) {
        return info;
    }
    bool have_fmt = false;
    for (int guard = 0; guard < 32; ++guard) {
        uint8_t ch[8];
        const long pos = src.Tell();
        if (src.Read(ch, 8) != 8) break;
        const uint32_t size = GetU32Le(ch + 4);
        if (std::memcmp(ch, "fmt ", 4) == 0 && size >= 16) {
            uint8_t fmt[16];
            if (src.Read(fmt, 16) != 16) break;
            const uint16_t format = GetU16Le(fmt);
            info.channels = GetU16Le(fmt + 2);
            info.sample_rate = GetU32Le(fmt + 4);
            info.byte_rate = GetU32Le(fmt + 8);
            info.bits_per_sample = GetU16Le(fmt + 14);
            if (format != 1) {
                return WavFormatInfo{};  // 非 PCM：无效（更严校验由调用方执行）
            }
            have_fmt = true;
            if (!src.Seek(pos + 8 + size + (size & 1))) break;
        } else if (std::memcmp(ch, "data", 4) == 0) {
            if (!have_fmt) return WavFormatInfo{};
            info.data_offset = static_cast<uint32_t>(pos + 8);
            info.data_size = size;
            // 文件实际剩余可能小于声明 size（截断文件）：以剩余为准。
            // 算式与合并前 music_player 逐字一致（u32 相加含回绕、差值截 u32）。
            if (actual_size != 0 &&
                actual_size < static_cast<uint64_t>(info.data_offset + size)) {
                info.data_size = static_cast<uint32_t>(actual_size - info.data_offset);
            }
            info.valid = true;
            break;
        } else {
            if (!src.Seek(pos + 8 + size + (size & 1))) break;
        }
    }
    return info;
}

}  // namespace

WavFormatInfo ParseWavHeaderFile(FILE* fp, uint64_t actual_size) {
    if (fp == nullptr) {
        return WavFormatInfo{};
    }
    FileSource src{fp};
    return ParseWavChunks(src, actual_size);
}

WavFormatInfo ParseWavHeaderMemory(const void* bytes, size_t len) {
    if (bytes == nullptr || len == 0) {
        return WavFormatInfo{};
    }
    MemorySource src{static_cast<const uint8_t*>(bytes), len, 0};
    return ParseWavChunks(src, 0);
}

}  // namespace rlcd_ui
