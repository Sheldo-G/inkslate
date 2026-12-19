// 图片浏览真机绑定实现（工单 17）。契约见 pic_store.h。
//
// 解码器选型（决策记录，工单 17 Comments）：esp_new_jpeg 而非 esp_jpeg(TJpgDec)——
// ① S3 SIMD（PIE 指令）优化，解码速度数量级领先（验收目标"整图呈现 <2s"）；
// ② 支持任意 8 倍数 scale（最大 1/8 缩小）→ 大图中间缓冲可控（600KB 预算），
//    TJpgDec 仅 1/2^n 档；③ 已是 main/idf_component.yml 直接依赖（^0.6.1）。
// 代价：模拟器侧用 LVGL 内置同源 TJpgDec 解码 fixture（两端解码器不同，
// 输出可能有亚像素级差异——缩放/分类/抖动纯管线两端同一份源码，1-bit 量化
// 后差异不可见，见工单 Comments）。
#include "ui/host/pic_store.h"

#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_timer.h>
#include "esp_jpeg_dec.h"

#include "managers/sdcard_manager.h"
#include "ui/apps/pics_model.h"

#define TAG "PicStore"

namespace rlcd_ui {
namespace host {
namespace {

// 目录候选（spec 用户故事 35 主目录 + 常见别名，按序取第一个存在者）
constexpr const char* kDirCandidates[] = {
    "/sdcard/pic", "/sdcard/pics", "/sdcard/photo", "/sdcard/photos",
};

// 整文件读入上限（esp_new_jpeg 要求输入完整驻留内存）：4MB ≈ 主流 12MP
// 照片 JPEG；超过者优雅拒绝（PSRAM 峰值 = 文件 + 中间缓冲，8MB 预算内留余量）
constexpr uint32_t kMaxJpegFileBytes = 4u * 1024 * 1024;

// 解码中间 RGB888 缓冲预算（PicPlanDecodeScale8 的 max_decode_bytes）
constexpr int64_t kDecodeBudgetBytes = 600 * 1024;

bool IsDirectory(const char* path) {
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

// 只接受 List() 会产出的纯文件名：禁路径分隔符（防目录穿越）
bool IsSafeFileName(const std::string& name) {
    if (name.empty() || name.size() > 255) return false;
    return name.find('/') == std::string::npos && name.find('\\') == std::string::npos;
}

const char* JpegErrorText(jpeg_error_t err) {
    switch (err) {
        case JPEG_ERR_NO_MEM: return "内存不足";
        case JPEG_ERR_INVALID_PARAM: return "参数错误";
        case JPEG_ERR_BAD_DATA: return "文件已损坏";
        case JPEG_ERR_NO_MORE_DATA: return "文件不完整";
        case JPEG_ERR_UNSUPPORT_FMT:
        case JPEG_ERR_UNSUPPORT_STD: return "格式不支持";
        default: return "解码失败";
    }
}

class DevicePicsImpl : public PicsProvider {
public:
    bool Ready() override { return SdcardManager::getInstance().isMounted(); }

    std::string Directory() override { return ActiveDir(); }

    std::string StatusMessage() override {
        if (!Ready()) return "未检测到 SD 卡（设置页可重挂载）";
        const std::string dir = ActiveDir();
        if (dir.empty()) return "未找到图片目录（请创建 /sdcard/pic）";
        if (!HasAnyJpeg(dir)) return dir + " 无 JPEG 图片";
        return std::string();
    }

    std::vector<PicFileInfo> List() override {
        std::vector<PicFileInfo> out;
        const std::string dir = ActiveDir();
        if (dir.empty()) return out;
        DIR* d = opendir(dir.c_str());
        if (d == nullptr) {
            ESP_LOGW(TAG, "打开目录失败：%s", dir.c_str());
            return out;
        }
        struct dirent* e = nullptr;
        while ((e = readdir(d)) != nullptr) {
            const std::string name = e->d_name;
            if (!PicIsJpegFileName(name)) continue;                 // 扩展名过滤（含点文件拒绝）
            if (e->d_type != DT_REG && e->d_type != DT_UNKNOWN) continue;  // 子目录跳过
            PicFileInfo info;
            info.name = name;
            struct stat st;
            const std::string path = dir + "/" + name;
            if (stat(path.c_str(), &st) == 0) {
                info.size_bytes = static_cast<uint32_t>(st.st_size);
            }
            out.push_back(std::move(info));
        }
        closedir(d);
        std::sort(out.begin(), out.end(),
                  [](const PicFileInfo& a, const PicFileInfo& b) { return a.name < b.name; });
        return out;
    }

    bool Remove(const std::string& name) override {
        if (!IsSafeFileName(name)) return false;
        const std::string dir = ActiveDir();
        if (dir.empty()) return false;
        const std::string path = dir + "/" + name;
        if (unlink(path.c_str()) != 0) {
            ESP_LOGW(TAG, "删除失败：%s", path.c_str());
            return false;
        }
        ESP_LOGI(TAG, "已删除：%s", path.c_str());
        return true;
    }

    bool Decode(const std::string& name, const PicDecodeHint& hint,
                PicDecoded* out, std::string* err) override {
        if (out == nullptr) return false;
        out->Clear();
        if (!IsSafeFileName(name) || !PicIsJpegFileName(name)) {
            return Fail(err, "非法文件名");
        }
        const std::string dir = ActiveDir();
        if (dir.empty()) return Fail(err, "图片目录不可用");
        const std::string path = dir + "/" + name;

        // ---- 整文件读入（vector ≥2048B 自动落 PSRAM：SPIRAM_MALLOC_ALWAYSINTERNAL）----
        struct stat st;
        if (stat(path.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) {
            return Fail(err, "文件不存在");
        }
        const size_t file_size = static_cast<size_t>(st.st_size);
        if (file_size == 0) return Fail(err, "空文件");
        if (file_size > kMaxJpegFileBytes) {
            return Fail(err, "文件过大（上限 4MB）");
        }
        std::vector<uint8_t> file;
        try {
            file.resize(file_size);
        } catch (const std::bad_alloc&) {
            return Fail(err, "内存不足（文件缓冲）");
        }
        FILE* f = fopen(path.c_str(), "rb");
        if (f == nullptr) return Fail(err, "打开文件失败");
        const size_t nread = fread(file.data(), 1, file_size, f);
        fclose(f);
        if (nread != file_size) return Fail(err, "读取文件失败");

        const int64_t t0 = esp_timer_get_time();
        const size_t psram_free_before = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);

        // ---- 解码前内容探测（工单 39）：esp_new_jpeg 仅支持 baseline 8-bit
        //      1/3 分量（README FAQ 原文），progressive/CMYK/改名 HEIC-AVIF 等
        //      在这里拦下并给出细化文案（共享纯函数，宿主测试断言）----
        const PicJpegProbe probe = PicProbeJpeg(file.data(), file.size());
        if (probe.flavor != PicJpegFlavor::kBaseline) {
            ESP_LOGW(TAG, "%s 不可显示：%s（SOF=0x%02X prec=%d nc=%d %dx%d）",
                     name.c_str(), PicJpegFlavorMessage(probe.flavor),
                     probe.sof_marker, probe.precision, probe.components,
                     probe.width, probe.height);
            return Fail(err, PicJpegFlavorMessage(probe.flavor));
        }

        // ---- 第一遍：解析头（原图尺寸 → 规划解码期降采样）----
        jpeg_dec_config_t cfg = DEFAULT_JPEG_DEC_CONFIG();
        cfg.output_type = JPEG_PIXEL_FORMAT_RGB888;
        jpeg_dec_handle_t dec = nullptr;
        if (jpeg_dec_open(&cfg, &dec) != JPEG_ERR_OK || dec == nullptr) {
            return Fail(err, "解码器打开失败");
        }
        jpeg_dec_io_t io = {};
        io.inbuf = file.data();
        io.inbuf_len = static_cast<int>(file_size);
        jpeg_dec_header_info_t info = {};
        if (jpeg_dec_parse_header(dec, &io, &info) != JPEG_ERR_OK) {
            jpeg_dec_close(dec);
            return Fail(err, "非 JPEG 或格式不支持");
        }
        out->orig_width = info.width;
        out->orig_height = info.height;
        if (info.width == 0 || info.height == 0) {
            jpeg_dec_close(dec);
            return Fail(err, "图像尺寸异常");
        }

        int sw = 0, sh = 0;
        const bool scaled = PicPlanDecodeScale8(info.width, info.height,
                                                hint.box_w > 0 ? hint.box_w : 400,
                                                hint.box_h > 0 ? hint.box_h : 244,
                                                kDecodeBudgetBytes, &sw, &sh);
        if (scaled) {
            // 带 scale 重开解码器（scale 尺寸在 open 时写入配置）
            jpeg_dec_close(dec);
            dec = nullptr;
            cfg.scale.width = sw;
            cfg.scale.height = sh;
            if (jpeg_dec_open(&cfg, &dec) != JPEG_ERR_OK || dec == nullptr) {
                return Fail(err, "解码器打开失败（缩放）");
            }
            io = {};
            io.inbuf = file.data();
            io.inbuf_len = static_cast<int>(file_size);
            info = {};
            if (jpeg_dec_parse_header(dec, &io, &info) != JPEG_ERR_OK) {
                jpeg_dec_close(dec);
                return Fail(err, "非 JPEG 或格式不支持");
            }
        }

        // ---- 第二遍：解码（输出缓冲 16 字节对齐 = esp_new_jpeg S3 SIMD 要求；
        //      storage 预留前导对齐量，像素起点 = Rgb888()）----
        int out_len = 0;
        if (jpeg_dec_get_outbuf_len(dec, &out_len) != JPEG_ERR_OK || out_len <= 0) {
            jpeg_dec_close(dec);
            return Fail(err, "解码缓冲计算失败");
        }
        const int out_w = scaled ? sw : info.width;
        const int out_h = scaled ? sh : info.height;
        if (static_cast<int64_t>(out_w) * out_h * 3 != out_len) {
            // scale 实际输出与规划不符（防御：不以错误尺寸消费缓冲）
            ESP_LOGW(TAG, "解码尺寸不符：规划 %dx%d，缓冲 %d", out_w, out_h, out_len);
            jpeg_dec_close(dec);
            return Fail(err, "解码尺寸异常");
        }
        try {
            out->storage.resize(static_cast<size_t>(out_len) + 16);
        } catch (const std::bad_alloc&) {
            jpeg_dec_close(dec);
            return Fail(err, "内存不足（解码缓冲）");
        }
        const uintptr_t raw = reinterpret_cast<uintptr_t>(out->storage.data());
        out->offset = static_cast<size_t>((16 - (raw & 15)) & 15);
        io.outbuf = out->storage.data() + out->offset;
        io.out_size = 0;

        const jpeg_error_t ret = jpeg_dec_process(dec, &io);
        jpeg_dec_close(dec);
        std::vector<uint8_t>().swap(file);  // 尽早归还文件缓冲（PSRAM 峰值收敛）

        if (ret != JPEG_ERR_OK) {
            out->Clear();
            return Fail(err, JpegErrorText(ret));
        }
        out->width = out_w;
        out->height = out_h;

        const int64_t elapsed_ms = (esp_timer_get_time() - t0) / 1000;
        const size_t psram_free_after = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
        // PSRAM 峰值证据（工单 17 验收项"大图不 OOM，PSRAM 峰值记录在案"）
        ESP_LOGI(TAG, "解码 %s：原图 %dx%d → %dx%d，文件 %uKB，%lums，PSRAM free %u→%uKB",
                 name.c_str(), out->orig_width, out->orig_height, out_w, out_h,
                 static_cast<unsigned>(file_size / 1024), static_cast<unsigned long>(elapsed_ms),
                 static_cast<unsigned>(psram_free_before / 1024),
                 static_cast<unsigned>(psram_free_after / 1024));
        return true;
    }

private:
    std::string ActiveDir() {
        if (!Ready()) return std::string();
        for (const char* dir : kDirCandidates) {
            if (IsDirectory(dir)) return dir;
        }
        return std::string();
    }

    // 目录内是否存在至少一个 JPEG（StatusMessage 空目录判定；命中即止）
    bool HasAnyJpeg(const std::string& dir) {
        DIR* d = opendir(dir.c_str());
        if (d == nullptr) return false;
        bool found = false;
        struct dirent* e = nullptr;
        while (!found && (e = readdir(d)) != nullptr) {
            found = PicIsJpegFileName(e->d_name) &&
                    (e->d_type == DT_REG || e->d_type == DT_UNKNOWN);
        }
        closedir(d);
        return found;
    }

    bool Fail(std::string* err, const char* message) {
        if (err != nullptr) *err = message;
        return false;
    }
};

DevicePicsImpl g_device_pics;

}  // namespace

PicsProvider* DevicePics() { return &g_device_pics; }

}  // namespace host
}  // namespace rlcd_ui
