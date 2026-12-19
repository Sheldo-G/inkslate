#ifndef RLCD_SIM_CORE_PNG_WRITER_H
#define RLCD_SIM_CORE_PNG_WRITER_H

#include <cstddef>
#include <cstdint>
#include <vector>

namespace rlcd_sim {

// 最小 PNG 编码器（8-bit 灰度，无外部依赖）。
//
// 用途：原生模拟器（SDL/Win32）"导出当前屏幕 PNG"；WASM 侧用 canvas.toBlob，不经这里。
// 实现：stored（不压缩）deflate 块 + CRC32/Adler32 —— 文件比压缩版大 ~5x，
// 但 400×300 灰度图仅 ~150KB，且零依赖零风险（1-bit 图内容高度重复，压缩收益本就低）。
// 正确性由 sim/tests/test_sim_core.cc 断言（CRC/Adler 用文献标准 check value 校验）。

// 编码 w×h 的 0/255 灰度字节流为 PNG 文件内容
std::vector<uint8_t> EncodePng(const uint8_t* gray, int width, int height);

// 编码并写入文件；成功返回 true
bool WritePngFile(const char* path, const uint8_t* gray, int width, int height);

namespace png {
// 标准 CRC-32（IEEE 802.3，反射多项式 0xEDB88320）；check: crc32("123456789")=0xCBF43926
uint32_t Crc32(const uint8_t* data, size_t len);
// Adler-32（RFC 1950）；check: adler32("Wikipedia")=0x11E60398
uint32_t Adler32(const uint8_t* data, size_t len);
}  // namespace png

}  // namespace rlcd_sim

#endif  // RLCD_SIM_CORE_PNG_WRITER_H
