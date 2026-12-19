#include "sim/core/png_writer.h"

#include <cstdio>

namespace rlcd_sim {
namespace png {

uint32_t Crc32(const uint8_t* data, size_t len) {
    // 查表法标准实现（反射，多项式 0xEDB88320）
    static uint32_t table[256];
    static bool ready = false;
    if (!ready) {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) {
                c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            }
            table[i] = c;
        }
        ready = true;
    }
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) {
        crc = table[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
    }
    return crc ^ 0xFFFFFFFFu;
}

uint32_t Adler32(const uint8_t* data, size_t len) {
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < len; ++i) {
        a = (a + data[i]) % 65521;
        b = (b + a) % 65521;
    }
    return (b << 16) | a;
}

}  // namespace png

namespace {

void PutBe32(std::vector<uint8_t>* out, uint32_t v) {
    out->push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
    out->push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
    out->push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    out->push_back(static_cast<uint8_t>(v & 0xFF));
}

// chunk = len(BE) + type + data + crc(type||data)
void PutChunk(std::vector<uint8_t>* out, const char type[4],
              const std::vector<uint8_t>& data) {
    PutBe32(out, static_cast<uint32_t>(data.size()));
    size_t crc_start = out->size();
    for (int i = 0; i < 4; ++i) out->push_back(static_cast<uint8_t>(type[i]));
    out->insert(out->end(), data.begin(), data.end());
    uint32_t crc = png::Crc32(out->data() + crc_start, 4 + data.size());
    PutBe32(out, crc);
}

}  // namespace

std::vector<uint8_t> EncodePng(const uint8_t* gray, int width, int height) {
    std::vector<uint8_t> out;
    out.reserve(static_cast<size_t>(width) * height + 4096);

    // 签名
    static const uint8_t kSignature[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    out.insert(out.end(), kSignature, kSignature + 8);

    // IHDR：8-bit 灰度（color type 0），无交织
    std::vector<uint8_t> ihdr;
    PutBe32(&ihdr, static_cast<uint32_t>(width));
    PutBe32(&ihdr, static_cast<uint32_t>(height));
    ihdr.push_back(8);   // bit depth
    ihdr.push_back(0);   // color type: grayscale
    ihdr.push_back(0);   // compression
    ihdr.push_back(0);   // filter
    ihdr.push_back(0);   // interlace
    PutChunk(&out, "IHDR", ihdr);

    // 原始扫描线：每行 filter byte 0 + width 灰度字节
    std::vector<uint8_t> raw;
    raw.reserve((static_cast<size_t>(width) + 1) * height);
    for (int y = 0; y < height; ++y) {
        raw.push_back(0);  // filter: none
        raw.insert(raw.end(),
                   gray + static_cast<size_t>(y) * width,
                   gray + static_cast<size_t>(y + 1) * width);
    }

    // zlib 流：CMF=0x78 FLG=0x01 + stored deflate 块（≤65535 B/块）+ Adler32
    std::vector<uint8_t> idat;
    idat.push_back(0x78);
    idat.push_back(0x01);
    size_t pos = 0;
    while (pos < raw.size()) {
        size_t n = raw.size() - pos;
        if (n > 65535) n = 65535;
        bool last = (pos + n >= raw.size());
        idat.push_back(last ? 0x01 : 0x00);  // BFINAL + BTYPE=00（stored）
        idat.push_back(static_cast<uint8_t>(n & 0xFF));
        idat.push_back(static_cast<uint8_t>((n >> 8) & 0xFF));
        idat.push_back(static_cast<uint8_t>(~n & 0xFF));
        idat.push_back(static_cast<uint8_t>((~n >> 8) & 0xFF));
        idat.insert(idat.end(), raw.begin() + pos, raw.begin() + pos + n);
        pos += n;
    }
    PutBe32(&idat, png::Adler32(raw.data(), raw.size()));
    PutChunk(&out, "IDAT", idat);

    // IEND
    PutChunk(&out, "IEND", {});
    return out;
}

bool WritePngFile(const char* path, const uint8_t* gray, int width, int height) {
    std::vector<uint8_t> png = EncodePng(gray, width, height);
    std::FILE* f = std::fopen(path, "wb");
    if (f == nullptr) {
        return false;
    }
    size_t written = std::fwrite(png.data(), 1, png.size(), f);
    std::fclose(f);
    return written == png.size();
}

}  // namespace rlcd_sim
