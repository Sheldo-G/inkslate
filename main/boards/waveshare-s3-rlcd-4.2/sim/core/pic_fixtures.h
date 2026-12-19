#ifndef RLCD_SIM_CORE_PIC_FIXTURES_H
#define RLCD_SIM_CORE_PIC_FIXTURES_H

// 图片浏览模拟器内置 JPEG fixture（工单 17，scripts/generate_pic_fixtures.py
// 生成，勿手改；重跑可复现）。WASM 无文件系统 → 编译期 C 数组即
// MockPics 的“SD 卡”内容源。清单：
//   photo.jpg  照片类（渐变+噪声）→ 分类 kPhoto → 自动 Floyd
//   lines.jpg  线稿类（白底黑线）→ 分类 kGraphics → 自动 Bayer
//   tiny.jpg   极小图 24×24（contain 不放大 / cover 最近邻放大）
//   big.jpg    大图 1600×1200（解码降采样/共享缩放管线验收）
//   broken.jpg 损坏文件（解码优雅报错验收）
#include <cstddef>
#include <cstdint>

namespace rlcd_sim {

struct PicFixture {
    const char* name;
    const uint8_t* data;
    size_t size;
};

extern const PicFixture kPicFixtures[];
extern const size_t kPicFixtureCount;

}  // namespace rlcd_sim

#endif  // RLCD_SIM_CORE_PIC_FIXTURES_H
