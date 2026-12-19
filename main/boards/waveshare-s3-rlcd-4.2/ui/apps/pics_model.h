#ifndef RLCD_UI_APPS_PICS_MODEL_H
#define RLCD_UI_APPS_PICS_MODEL_H

#include <cstdint>
#include <string>

namespace rlcd_ui {

// ===== 图片浏览纯逻辑（工单 17；硬件无关、宿主可测） =====
//
// 管线（设备/模拟器同一份源码，JPEG 解码本身归平台侧 PicsProvider）：
//   RGB888 源图（解码产物，可能已按预算降采样）
//   → PicComputeGeometry（cover/contain 几何）
//   → PicToGrayScaled（裁剪+缩放+灰度，区域平均/最近邻）
//   → PicClassify（照片/图形自动判别）
//   → PicDitherFloyd / PicDitherBayer（1-bit 抖动）
//   → 页面写 canvas（0/255 → RGB565 黑/白 → 阈值管线）
//
// 全部整数运算（无浮点、无随机、无平台 API）：同输入在设备/模拟器/宿主
// 测试三端逐字节一致——渲染快照"同图同参数两次渲染一致"断言依赖这一点。
// 抖动策略取舍（spec"渲染与性能"）：照片类连续调 → Floyd-Steinberg 误差扩散
// （渐变平滑无纹理）；图形类（线稿/文字，双峰直方图）→ Bayer 有序抖动
// （无误差扩散在锐利边缘的蠕虫状伪影，且逐像素独立、天然稳定）。

// 显示模式：kContain=适配（完整可见，等比缩小，小图原尺寸居中不放大）；
//           kCover =填充（铺满显示框，源图按框比例居中裁剪，小图最近邻放大）。
enum class PicFit : uint8_t { kContain = 0, kCover = 1 };

// 抖动策略：kAuto=按 PicClassify 自动（照片→Floyd / 图形→Bayer）；
//           kFloyd / kBayer = 手动锁定（查看页 KEY 双击循环 auto→Floyd→Bayer）。
enum class PicDither : uint8_t { kAuto = 0, kFloyd = 1, kBayer = 2 };

// 图像类别（PicClassify 输出）
enum class PicClass : uint8_t { kPhoto = 0, kGraphics = 1 };

// ---------- 几何（cover/contain） ----------
struct PicGeometry {
    int src_x = 0, src_y = 0;  // 源裁剪区左上（contain = 全图，即 0,0）
    int src_w = 0, src_h = 0;  // 源裁剪区尺寸
    int dst_w = 0, dst_h = 0;  // 目标尺寸（cover = box 满幅；contain ≤ box）
    int dst_x = 0, dst_y = 0;  // 目标在 box 内左上（contain = 居中留边；cover = 0,0）
};

// cover/contain 几何（交叉相乘整数判定，无浮点）。
// contain：不放大（小图原尺寸居中）；缩小取整后 dst ≥ 1。
// cover：dst = box 满幅；源裁剪 = box 比例下的最大居中矩形。
// 任一输入 ≤ 0 → 全零几何（调用方按错误处理）。
PicGeometry PicComputeGeometry(int src_w, int src_h, int box_w, int box_h, PicFit fit);

// 列表滚动窗口：返回窗口首条目下标（选中行尽量居中，两端钳位；total ≤ rows → 0）。
int PicListWindowStart(int total, int selected, int rows);

// ---------- 缩放 + 灰度 ----------
// rgb888 = 解码源图（行主序 src_w×src_h×3）；按 g.src_* 裁剪、缩放到
// g.dst_w×g.dst_h，灰度写入 gray_out（dst_w*dst_h 字节）。
// 缩小 = 区域平均（box filter，四舍五入，uint64 累加）；放大 = 最近邻。
// 灰度 = BT.601 整数近似 (77R+151G+28B+128)>>8（系数和 = 256）。
// g 尺寸非法（≤0 或裁剪区越界）→ 不写任何字节。
void PicToGrayScaled(const uint8_t* rgb888, int src_w, int src_h,
                     const PicGeometry& g, uint8_t* gray_out);

// ---------- 分类（自动抖动策略） ----------
// 中间调（灰度 64..192）占比 ≥ kPhotoMidtonePct% → 照片（连续调）；
// 否则 → 图形（线稿/文字类双峰分布）。w*h ≤ 0 → kGraphics（保守）。
constexpr int kPhotoMidtonePct = 15;
PicClass PicClassify(const uint8_t* gray, int w, int h);

// kAuto → 按分类解析；kFloyd/kBayer → 原样返回。
PicDither PicResolveDither(PicDither mode, PicClass cls);

// ---------- 抖动：gray(0..255) → out(0 或 255) ----------
// Floyd-Steinberg 误差扩散：scratch = 2*w 个 int32（当前行/下一行误差），
// 函数内部清零后使用；扩散系数 7/16、3/16、5/16、1/16（整数截断除法，
// 确定性）。out 可与 gray 同缓冲（原地安全：每像素先读后写）。
void PicDitherFloyd(const uint8_t* gray, int w, int h, uint8_t* out, int32_t* scratch);
// Bayer 4×4 有序抖动：阈值 = 矩阵值*16+8（8..248），gray ≥ 阈值 → 白。
// 逐像素独立（无状态），out 可与 gray 同缓冲。
void PicDitherBayer(const uint8_t* gray, int w, int h, uint8_t* out);

// ---------- 文件名过滤 ----------
// 扩展名 .jpg/.jpeg（大小写不敏感）；拒绝 "." 开头隐藏文件、无扩展名、
// 多重扩展名伪装（如 "a.jpg.exe"）。
bool PicIsJpegFileName(const std::string& name);

// ---------- JPEG 内容探测（工单 39：解码前鉴定 + 细化错误，纯函数） ----------
//
// 支持面结论（esp_new_jpeg v0.6.1 官方 README FAQ 原文）："only support
// decoding baseline JPEG"——SOF0 + 8-bit 精度 + 1/3 分量（灰度/YCbCr 彩色）。
// progressive(SOF2)/算术编码/无损/12-bit/CMYK 4 分量均不支持；非 JPEG 容器
// （HEIC/AVIF/PNG/WebP/BMP/GIF 改名 .jpg）按魔数识别出真实格式提示用户。
//
// 段走查只到首个 SOF（O(段数) 纯字节运算，不解码熵数据）：设备端 pic_store
// 用它产出细化错误文案；宿主测试用工单 39 用户实测文件的头部模式断言；
// scripts/check_media.py 为同规则的 PC 独立实现（交叉验证）。
enum class PicJpegFlavor : uint8_t {
    kBaseline = 0,         // 可显示：SOF0 + 8-bit + 1/3 分量
    kProgressive,          // SOF2 渐进式（"手机能看设备不能看"的最常见原因）
    kNotJpegIsoBmff,       // ftyp 容器（HEIC/AVIF 改名 .jpg，iPhone 高效格式）
    kNotJpegPng,           // \x89PNG 魔数
    kNotJpegWebp,          // RIFF....WEBP 魔数
    kNotJpegBmpGif,        // BM / GIF8 魔数
    kNotJpegUnknown,       // 非 FFD8 开头且非已知容器（损坏/其它格式）
    kUnsupportedSof,       // 其它 SOF 变体（SOF1 扩展顺序/SOF3 无损/算术编码系）
    kUnsupportedDepth,     // 精度非 8-bit（12/16-bit 专业档）
    kUnsupportedComponents,  // 分量数非 1/3（CMYK/YCCK 4 分量印刷格式）
    kTruncated,            // 段链断裂/SOF 缺失（文件不完整或损坏）
};

struct PicJpegProbe {
    PicJpegFlavor flavor = PicJpegFlavor::kNotJpegUnknown;
    int sof_marker = 0;    // 命中的 SOF marker 字节（0xC0/0xC2…；无则 0）
    int width = 0;         // SOF 声明的原图尺寸（仅 SOF 命中时有效）
    int height = 0;
    int precision = 0;     // 位深（8/12/16）
    int components = 0;    // 分量数（1 灰度 / 3 YCbCr / 4 CMYK）
};

// 解析文件头部字节（data 可为整文件，也可为前 ≥64KB——段走查到 SOF 即止）。
PicJpegProbe PicProbeJpeg(const uint8_t* data, size_t len);

// flavor → 用户可见文案（查看页错误标签"无法显示\n%s"，≤22 全角字符）。
const char* PicJpegFlavorMessage(PicJpegFlavor flavor);


// ---------- 解码预算规划（设备端大图降采样防 OOM） ----------
// esp_new_jpeg scale 约束：目标宽高均为 8 的倍数，且不小于原图的 1/8
// （最大缩小比 1/8）。规划目标：中间 RGB888 缓冲（w*h*3）≤ max_decode_bytes，
// 且尽量 ≥ 2×显示框（保缩放质量）。
// 返回 false = 无需降采样（整幅解码已在预算内，scale_w/scale_h 不写）；
// 返回 true = 按 *scale_w × *scale_h 解码（恒满足 8 倍数与 1/8 下限；
// 预算极小到 1/8 下限仍超时也返回下限值——调用方自行按硬上限拒绝）。
bool PicPlanDecodeScale8(int orig_w, int orig_h, int box_w, int box_h,
                         int64_t max_decode_bytes, int* scale_w, int* scale_h);

// ---------- 文案（页面信息行/调试共用） ----------
const char* PicFitLabel(PicFit fit);             // "适配" / "填充"
const char* PicDitherModeLabel(PicDither mode);  // "自动" / "Floyd" / "Bayer"

}  // namespace rlcd_ui

#endif  // RLCD_UI_APPS_PICS_MODEL_H
