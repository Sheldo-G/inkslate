#ifndef RLCD_UI_HOST_PIC_STORE_H
#define RLCD_UI_HOST_PIC_STORE_H

// 图片浏览真机绑定（工单 17）：FATFS 目录扫描 + esp_new_jpeg 解码。
//
// 本文件允许依赖 ESP-IDF / 板级头（host 层；模拟器不编译本文件，
// 对位实现 = sim/core MockPics + tjpgd）。页面绝不 include 本头
//（include 审计强制，见 ui/tests/audit_includes.py）。
#include "ui/framework/services.h"

namespace rlcd_ui {
namespace host {

// 进程生命周期单例（惰性构造）。行为契约：
// - 目录候选 /sdcard/pic → pics → photo → photos，取第一个存在者生效
//   （spec 用户故事 35 主目录 + 常见别名，工单 17 约定）；
// - List：扩展名 .jpg/.jpeg（大小写不敏感，PicIsJpegFileName 与模拟器同一
//   纯函数），文件名升序；
// - Decode：整文件读入 PSRAM（上限 4MB 硬顶）→ esp_new_jpeg（S3 SIMD）解码，
//   大图按 PicPlanDecodeScale8 规划解码期降采样（中间 RGB888 ≤ 600KB、
//   scale 尺寸 8 倍数且 ≥ 原图 1/8）→ PSRAM 峰值 ≈ 文件 + 中间缓冲，
//   48MP 全景也压在 ~5MB 内（8MB PSRAM 预算）；
// - 损坏/非 JPEG/超大/内存不足 → 优雅报错（err 收屏显文案），绝不崩溃。
PicsProvider* DevicePics();

}  // namespace host
}  // namespace rlcd_ui

#endif  // RLCD_UI_HOST_PIC_STORE_H
