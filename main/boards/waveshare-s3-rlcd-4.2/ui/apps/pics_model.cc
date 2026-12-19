// 图片浏览纯逻辑实现（工单 17）。契约与手算样例见 pics_model.h 与
// ui/tests/test_framework.cc 第 20 节（t29 合入后重编号：micmap 段 §19 在前）。
// 全整数运算：设备/模拟器/宿主测试
// 三端同输入 → 逐字节一致输出（渲染快照稳定性断言的前提）。
#include "ui/apps/pics_model.h"

#include <cstddef>
#include <cstring>

namespace rlcd_ui {

namespace {

// 向上取整到 8 的倍数（esp_new_jpeg scale 约束）
int RoundUp8(int v) { return (v + 7) & ~7; }

// 向下取整到 8 的倍数（不超过原图尺寸）
int RoundDown8(int v) { return v & ~7; }

}  // namespace

PicGeometry PicComputeGeometry(int src_w, int src_h, int box_w, int box_h, PicFit fit) {
    PicGeometry g;  // 默认全零 = 非法输入的退化几何
    if (src_w <= 0 || src_h <= 0 || box_w <= 0 || box_h <= 0) {
        return g;
    }
    if (fit == PicFit::kCover) {
        // 目标 = box 满幅；源裁剪 = box 比例下的最大居中矩形
        g.dst_w = box_w;
        g.dst_h = box_h;
        g.dst_x = 0;
        g.dst_y = 0;
        int crop_w = static_cast<int>(static_cast<int64_t>(src_h) * box_w / box_h);
        if (crop_w > src_w) crop_w = src_w;
        int crop_h = static_cast<int>(static_cast<int64_t>(src_w) * box_h / box_w);
        if (crop_h > src_h) crop_h = src_h;
        // 整数除法可能使 crop_w/crop_h 双双略小于比例理想值；以更紧的一边为准
        // 重新推另一边（保证裁剪比例尽量贴近 box，避免双重收缩）。
        if (crop_w < src_w && static_cast<int64_t>(crop_w) * box_h < static_cast<int64_t>(crop_h) * box_w) {
            crop_w = static_cast<int>(static_cast<int64_t>(crop_h) * box_w / box_h);
            if (crop_w > src_w) crop_w = src_w;
        } else if (crop_h < src_h && static_cast<int64_t>(crop_h) * box_w < static_cast<int64_t>(crop_w) * box_h) {
            crop_h = static_cast<int>(static_cast<int64_t>(crop_w) * box_h / box_w);
            if (crop_h > src_h) crop_h = src_h;
        }
        g.src_w = crop_w;
        g.src_h = crop_h;
        g.src_x = (src_w - crop_w) / 2;
        g.src_y = (src_h - crop_h) / 2;
        return g;
    }
    // contain：整图入框，等比缩小不放大，居中
    g.src_x = 0;
    g.src_y = 0;
    g.src_w = src_w;
    g.src_h = src_h;
    if (src_w <= box_w && src_h <= box_h) {
        g.dst_w = src_w;
        g.dst_h = src_h;
    } else if (static_cast<int64_t>(box_h) * src_w <= static_cast<int64_t>(box_w) * src_h) {
        // 高受限：dst_h = box_h
        g.dst_h = box_h;
        g.dst_w = static_cast<int>(static_cast<int64_t>(src_w) * box_h / src_h);
        if (g.dst_w < 1) g.dst_w = 1;
    } else {
        // 宽受限：dst_w = box_w
        g.dst_w = box_w;
        g.dst_h = static_cast<int>(static_cast<int64_t>(src_h) * box_w / src_w);
        if (g.dst_h < 1) g.dst_h = 1;
    }
    g.dst_x = (box_w - g.dst_w) / 2;
    g.dst_y = (box_h - g.dst_h) / 2;
    return g;
}

int PicListWindowStart(int total, int selected, int rows) {
    if (total <= 0 || rows <= 0) return 0;
    if (total <= rows) return 0;
    int start = selected - rows / 2;
    if (start < 0) start = 0;
    if (start > total - rows) start = total - rows;
    return start;
}

void PicToGrayScaled(const uint8_t* rgb888, int src_w, int src_h,
                     const PicGeometry& g, uint8_t* gray_out) {
    if (rgb888 == nullptr || gray_out == nullptr) return;
    if (g.dst_w <= 0 || g.dst_h <= 0 || g.src_w <= 0 || g.src_h <= 0) return;
    if (g.src_x < 0 || g.src_y < 0 || g.src_x + g.src_w > src_w || g.src_y + g.src_h > src_h) {
        return;  // 裁剪区越界 = 调用方几何错误，拒绝写
    }

    for (int dy = 0; dy < g.dst_h; ++dy) {
        // 源行区间：缩小 = [y0,y1) 区域平均；放大 = y1==y0+1 最近邻
        int sy0 = g.src_y + static_cast<int>(static_cast<int64_t>(dy) * g.src_h / g.dst_h);
        int sy1 = g.src_y + static_cast<int>(static_cast<int64_t>(dy + 1) * g.src_h / g.dst_h);
        if (sy1 <= sy0) sy1 = sy0 + 1;
        if (sy1 > g.src_y + g.src_h) sy1 = g.src_y + g.src_h;

        for (int dx = 0; dx < g.dst_w; ++dx) {
            int sx0 = g.src_x + static_cast<int>(static_cast<int64_t>(dx) * g.src_w / g.dst_w);
            int sx1 = g.src_x + static_cast<int>(static_cast<int64_t>(dx + 1) * g.src_w / g.dst_w);
            if (sx1 <= sx0) sx1 = sx0 + 1;
            if (sx1 > g.src_x + g.src_w) sx1 = g.src_x + g.src_w;

            uint64_t sum = 0;
            uint32_t count = 0;
            for (int sy = sy0; sy < sy1; ++sy) {
                const uint8_t* row = rgb888 + (static_cast<size_t>(sy) * src_w + sx0) * 3;
                for (int sx = sx0; sx < sx1; ++sx) {
                    // BT.601 整数近似（系数和 256，+128 四舍五入）
                    sum += (77u * row[0] + 151u * row[1] + 28u * row[2] + 128u) >> 8;
                    row += 3;
                    ++count;
                }
            }
            // 区域平均，四舍五入
            gray_out[static_cast<size_t>(dy) * g.dst_w + dx] =
                static_cast<uint8_t>((sum + count / 2) / count);
        }
    }
}

PicClass PicClassify(const uint8_t* gray, int w, int h) {
    if (gray == nullptr || w <= 0 || h <= 0) return PicClass::kGraphics;
    const size_t n = static_cast<size_t>(w) * h;
    size_t midtones = 0;
    for (size_t i = 0; i < n; ++i) {
        if (gray[i] >= 64 && gray[i] <= 192) ++midtones;
    }
    // 占比 ≥ kPhotoMidtonePct% → 照片（交叉相乘避免浮点/除法）
    if (midtones * 100 >= static_cast<size_t>(kPhotoMidtonePct) * n) {
        return PicClass::kPhoto;
    }
    return PicClass::kGraphics;
}

PicDither PicResolveDither(PicDither mode, PicClass cls) {
    if (mode != PicDither::kAuto) return mode;
    return cls == PicClass::kPhoto ? PicDither::kFloyd : PicDither::kBayer;
}

void PicDitherFloyd(const uint8_t* gray, int w, int h, uint8_t* out, int32_t* scratch) {
    if (gray == nullptr || out == nullptr || scratch == nullptr || w <= 0 || h <= 0) return;
    // 双行误差缓冲：cur = 当前行入射误差，next = 累积到下一行。
    // 每行开始前 next 清零；cur/next 每行交换（避免整幅缓冲，内存 2*w）。
    int32_t* cur = scratch;
    int32_t* next = scratch + w;
    for (int x = 0; x < w; ++x) {
        cur[x] = 0;
        next[x] = 0;
    }
    for (int y = 0; y < h; ++y) {
        const uint8_t* srow = gray + static_cast<size_t>(y) * w;
        uint8_t* orow = out + static_cast<size_t>(y) * w;
        for (int x = 0; x < w; ++x) {
            int old = static_cast<int>(srow[x]) + cur[x];
            if (old < 0) old = 0;
            if (old > 255) old = 255;
            const int nw = old >= 128 ? 255 : 0;
            orow[x] = static_cast<uint8_t>(nw);
            const int e = old - nw;
            if (e != 0) {
                // 系数 7/16、3/16、5/16、1/16（整数截断除法，确定性）
                if (x + 1 < w) cur[x + 1] += e * 7 / 16;
                if (x > 0) next[x - 1] += e * 3 / 16;
                next[x] += e * 5 / 16;
                if (x + 1 < w) next[x + 1] += e / 16;
            }
        }
        // 换行：cur ← next（清零后复用旧 cur）
        int32_t* tmp = cur;
        cur = next;
        next = tmp;
        for (int x = 0; x < w; ++x) {
            next[x] = 0;
        }
    }
}

void PicDitherBayer(const uint8_t* gray, int w, int h, uint8_t* out) {
    if (gray == nullptr || out == nullptr || w <= 0 || h <= 0) return;
    // 标准 Bayer 4×4 有序抖动矩阵（值 0..15 各出现一次）
    static const uint8_t kBayer4[4][4] = {
        {0, 8, 2, 10},
        {12, 4, 14, 6},
        {3, 11, 1, 9},
        {15, 7, 13, 5},
    };
    const size_t n = static_cast<size_t>(w) * h;
    for (size_t i = 0; i < n; ++i) {
        const int x = static_cast<int>(i % static_cast<size_t>(w));
        const int y = static_cast<int>(i / static_cast<size_t>(w));
        const int threshold = kBayer4[y & 3][x & 3] * 16 + 8;
        out[i] = gray[i] >= threshold ? 255 : 0;
    }
}

bool PicIsJpegFileName(const std::string& name) {
    if (name.empty() || name[0] == '.') return false;  // 空名/隐藏文件（卷标等）
    // 扩展名必须是最后一个 '.' 之后的全部：拒绝 "a.jpg.exe" 类伪装
    const size_t dot = name.rfind('.');
    if (dot == std::string::npos || dot + 1 >= name.size()) return false;
    std::string ext = name.substr(dot + 1);
    if (ext.size() != 3 && ext.size() != 4) return false;
    for (char& c : ext) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return ext == "jpg" || ext == "jpeg";
}

PicJpegProbe PicProbeJpeg(const uint8_t* data, size_t len) {
    PicJpegProbe p;
    if (data == nullptr || len < 2) {
        p.flavor = PicJpegFlavor::kTruncated;
        return p;
    }
    // ---- 非 FFD8 开头：按魔数识别真实容器（工单 39：Sample4.jpg = AVIF 改名）----
    if (data[0] != 0xFF || data[1] != 0xD8) {
        auto starts = [&](const char* magic, size_t n) {
            return len >= n && std::memcmp(data, magic, n) == 0;
        };
        if (len >= 12 && std::memcmp(data + 4, "ftyp", 4) == 0) {
            p.flavor = PicJpegFlavor::kNotJpegIsoBmff;  // HEIC/AVIF（ISO-BMFF box）
        } else if (starts("\x89PNG\r\n\x1a\n", 8)) {
            p.flavor = PicJpegFlavor::kNotJpegPng;
        } else if (len >= 12 && starts("RIFF", 4) && std::memcmp(data + 8, "WEBP", 4) == 0) {
            p.flavor = PicJpegFlavor::kNotJpegWebp;
        } else if (starts("BM", 2) || starts("GIF8", 4)) {
            p.flavor = PicJpegFlavor::kNotJpegBmpGif;
        } else {
            p.flavor = PicJpegFlavor::kNotJpegUnknown;
        }
        return p;
    }
    // ---- 段走查：APP/COM/DQT/DHT… 跳过，命中首个 SOF 即裁决 ----
    size_t i = 2;
    while (i + 1 < len) {
        if (data[i] != 0xFF) {           // 段间填充字节容忍
            ++i;
            continue;
        }
        const uint8_t marker = data[i + 1];
        // 独立 marker（无长度域）：SOI/EOI/RSTn/TEM
        if (marker == 0xFF || marker == 0x01 || marker == 0xD8 ||
            (marker >= 0xD0 && marker <= 0xD9)) {
            i += 2;
            continue;
        }
        if (i + 4 > len) {               // 长度域被截断
            p.flavor = PicJpegFlavor::kTruncated;
            return p;
        }
        const size_t seg_len =
            (static_cast<size_t>(data[i + 2]) << 8) | data[i + 3];
        if (marker == 0xDA || marker == 0xD9) {
            // SOS 之前未见 SOF / 直接 EOI：结构损坏或截断
            p.flavor = PicJpegFlavor::kTruncated;
            return p;
        }
        // SOF 集合：0xC0..0xCF，排除 DHT(C4)/JPG 扩展(C8)/DAC(CC)
        const bool is_sof = (marker >= 0xC0 && marker <= 0xCF) &&
                            marker != 0xC4 && marker != 0xC8 && marker != 0xCC;
        if (is_sof) {
            if (seg_len < 8 || i + 4 + 6 > len) {
                p.flavor = PicJpegFlavor::kTruncated;
                return p;
            }
            p.sof_marker = marker;
            p.precision = data[i + 4];
            p.height = (static_cast<int>(data[i + 5]) << 8) | data[i + 6];
            p.width = (static_cast<int>(data[i + 7]) << 8) | data[i + 8];
            p.components = data[i + 9];
            if (marker == 0xC2) {
                p.flavor = PicJpegFlavor::kProgressive;
            } else if (marker != 0xC0) {
                p.flavor = PicJpegFlavor::kUnsupportedSof;
            } else if (p.precision != 8) {
                p.flavor = PicJpegFlavor::kUnsupportedDepth;
            } else if (p.components != 1 && p.components != 3) {
                p.flavor = PicJpegFlavor::kUnsupportedComponents;  // CMYK/YCCK 等
            } else {
                p.flavor = PicJpegFlavor::kBaseline;  // 设备可显示
            }
            return p;
        }
        if (seg_len < 2) {               // 非法段长：防死循环
            p.flavor = PicJpegFlavor::kTruncated;
            return p;
        }
        i += 2 + seg_len;
    }
    p.flavor = PicJpegFlavor::kTruncated;  // 走完文件未见 SOF
    return p;
}

const char* PicJpegFlavorMessage(PicJpegFlavor flavor) {
    using F = PicJpegFlavor;
    switch (flavor) {
        case F::kBaseline: return "";
        case F::kProgressive: return "渐进式 JPEG 暂不支持，请先转为 Baseline";
        case F::kNotJpegIsoBmff: return "非 JPEG：HEIC/AVIF 图片，请先转 JPG";
        case F::kNotJpegPng: return "非 JPEG：PNG 图片，请先转 JPG";
        case F::kNotJpegWebp: return "非 JPEG：WebP 图片，请先转 JPG";
        case F::kNotJpegBmpGif: return "非 JPEG：BMP/GIF 图片，请先转 JPG";
        case F::kNotJpegUnknown: return "非 JPEG 或文件已损坏";
        case F::kUnsupportedSof: return "不支持的 JPEG 变体（无损/算术编码等）";
        case F::kUnsupportedDepth: return "仅支持 8-bit JPEG（此图为 12/16-bit）";
        case F::kUnsupportedComponents: return "仅支持灰度/彩色 JPEG（不支持 CMYK）";
        case F::kTruncated:
        default: return "文件不完整或已损坏";
    }
}


bool PicPlanDecodeScale8(int orig_w, int orig_h, int box_w, int box_h,
                         int64_t max_decode_bytes, int* scale_w, int* scale_h) {
    if (scale_w == nullptr || scale_h == nullptr) return false;
    if (orig_w <= 0 || orig_h <= 0) return false;

    // 整幅解码已在预算内 → 不降采样（质量最优路径）
    if (static_cast<int64_t>(orig_w) * orig_h * 3 <= max_decode_bytes) {
        return false;
    }

    // 1/8 下限（8 的倍数向上取整；esp_new_jpeg 最大缩小比 1/8）
    const int floor_w = RoundUp8((orig_w + 7) / 8);
    const int floor_h = RoundUp8((orig_h + 7) / 8);

    // 理想目标：≥ 2× 显示框（保区域平均缩放质量），等比
    // 分子千分位整数比例 r = num/1000，从理想值向下 0.8 倍步进搜索，
    // 直到预算满足或触及 1/8 下限（确定性，无浮点）。
    if (box_w <= 0) box_w = 1;
    if (box_h <= 0) box_h = 1;
    // r_ideal = max(2*box_w/orig_w, 2*box_h/orig_h)，且 ≤ 1（只缩不放）
    int64_t rw = static_cast<int64_t>(2 * box_w) * 1000 / orig_w;
    int64_t rh = static_cast<int64_t>(2 * box_h) * 1000 / orig_h;
    int64_t num = rw > rh ? rw : rh;
    if (num > 1000) num = 1000;
    if (num < 1) num = 1;

    int best_w = floor_w;
    int best_h = floor_h;
    for (int iter = 0; iter < 64; ++iter) {
        int cw = static_cast<int>(RoundDown8(static_cast<int>(orig_w * num / 1000)));
        int ch = static_cast<int>(RoundDown8(static_cast<int>(orig_h * num / 1000)));
        if (cw < floor_w) cw = floor_w;
        if (ch < floor_h) ch = floor_h;
        if (cw > orig_w) cw = RoundDown8(orig_w);
        if (ch > orig_h) ch = RoundDown8(orig_h);
        if (cw < 8) cw = 8;
        if (ch < 8) ch = 8;
        if (static_cast<int64_t>(cw) * ch * 3 <= max_decode_bytes) {
            best_w = cw;
            best_h = ch;
            break;
        }
        // 已触下限仍超预算 → 返回下限值（调用方按硬上限拒绝）
        if (cw <= floor_w && ch <= floor_h) {
            best_w = floor_w;
            best_h = floor_h;
            break;
        }
        num = num * 4 / 5;  // ×0.8 步进
        if (num < 1) num = 1;
    }
    *scale_w = best_w;
    *scale_h = best_h;
    return true;
}

const char* PicFitLabel(PicFit fit) {
    return fit == PicFit::kContain ? "适配" : "填充";
}

const char* PicDitherModeLabel(PicDither mode) {
    switch (mode) {
        case PicDither::kFloyd: return "Floyd";
        case PicDither::kBayer: return "Bayer";
        case PicDither::kAuto:
        default: return "自动";
    }
}

}  // namespace rlcd_ui
