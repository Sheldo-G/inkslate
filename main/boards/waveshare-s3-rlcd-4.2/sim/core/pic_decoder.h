#ifndef RLCD_SIM_CORE_PIC_DECODER_H
#define RLCD_SIM_CORE_PIC_DECODER_H

// 模拟器 JPEG 解码（工单 17）：TJpgDec（LVGL 内置 src/libs/tjpgd，ChaN 免费
// 许可、非 GPL；与设备端 espressif__esp_jpeg 组件同源实现族）。
//
// 仅 sim_core（CMake 目标）编译——ui/tests/run_tests.ps1 阶段 1 与
// sim/tests 阶段 1（无 LVGL 纯 g++）不引用本文件；MockPics 经
// SetDecoder 注入（未注入时 Decode 优雅报"解码器未绑定"）。
//
// 前提：sim/lv_conf.h 开启 LV_USE_TJPGD=1（否则 LVGL 树内 tjpgd.c 被条件
// 编译裁掉，链接缺 jd_prepare/jd_decomp——对齐清单已记录该项为模拟器专用）。
// JD_USE_SCALE=0（LVGL tjpgdcnf.h 固定）→ 恒全尺寸解码（scale=0）；宿主内存
// 充裕无需降采样，大图缩放由共享纯管线 PicToGrayScaled 承担（与设备同源）。
#include <cstddef>
#include <cstdint>
#include <string>

#include "ui/framework/services.h"

namespace rlcd_sim {

// 内存 JPEG → PicDecoded（RGB888 行主序）。失败返回 false，err 收用户可见文案。
bool TjpgdDecodeRgb888(const uint8_t* data, size_t len,
                       rlcd_ui::PicDecoded* out, std::string* err);

}  // namespace rlcd_sim

#endif  // RLCD_SIM_CORE_PIC_DECODER_H
