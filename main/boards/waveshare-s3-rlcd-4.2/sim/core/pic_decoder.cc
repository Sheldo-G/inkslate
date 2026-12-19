// 模拟器 JPEG 解码实现（工单 17）。契约见 pic_decoder.h。
#include "sim/core/pic_decoder.h"

#include <cstring>
#include <new>

#include "src/libs/tjpgd/tjpgd.h"  // LVGL 树内置 ChaN TJpgDec（需 LV_USE_TJPGD=1）

namespace rlcd_sim {
namespace {

// 单一上下文同时服务输入回调（jd_prepare/jd_decomp 共用）与输出回调
struct Codec {
    const uint8_t* data = nullptr;
    size_t len = 0;
    size_t pos = 0;      // 读取游标（prepare 解析头后 decomp 原位续读）
    uint8_t* rgb = nullptr;  // 输出 RGB888（w*h*3，行主序）
    int width = 0;
    int height = 0;
};

// TJpgDec 输入回调：buff==NULL 时为"跳过 len 字节"语义（tjpgd.c 段跳过路径）
size_t InFunc(JDEC* jd, uint8_t* buff, size_t nd) {
    Codec* c = static_cast<Codec*>(jd->device);
    const size_t avail = c->len - c->pos;
    const size_t n = nd < avail ? nd : avail;
    if (buff != nullptr) {
        std::memcpy(buff, c->data + c->pos, n);
    }
    c->pos += n;
    return n;
}

// TJpgDec 输出回调：MCU 块（RGB888）按 JRECT 拼进整幅缓冲
int OutFunc(JDEC* jd, void* bitmap, JRECT* rect) {
    Codec* c = static_cast<Codec*>(jd->device);
    if (c->rgb == nullptr || rect == nullptr || bitmap == nullptr) {
        return 0;  // 中止解码（JDR_INTR）
    }
    const int bw = rect->right - rect->left + 1;
    const uint8_t* src = static_cast<const uint8_t*>(bitmap);
    for (uint16_t y = rect->top; y <= rect->bottom; ++y) {
        if (y >= c->height) break;
        uint8_t* dst = c->rgb + (static_cast<size_t>(y) * c->width + rect->left) * 3;
        std::memcpy(dst, src, static_cast<size_t>(bw) * 3);
        src += static_cast<size_t>(bw) * 3;
    }
    return 1;  // 继续
}

const char* JResultText(int r) {
    switch (r) {
        case JDR_FMT1: return "文件已损坏";
        case JDR_FMT2: return "格式不支持";
        case JDR_FMT3: return "格式不支持";  // progressive 等（TJpgDec 仅 baseline）
        case JDR_INP: return "数据不完整";
        case JDR_MEM1:
        case JDR_MEM2: return "内存不足";
        case JDR_PAR: return "参数错误";
        default: return "解码失败";
    }
}

}  // namespace

bool TjpgdDecodeRgb888(const uint8_t* data, size_t len,
                       rlcd_ui::PicDecoded* out, std::string* err) {
    if (out == nullptr) return false;
    out->Clear();
    if (data == nullptr || len == 0) {
        if (err != nullptr) *err = "空数据";
        return false;
    }
    Codec c;
    c.data = data;
    c.len = len;

    JDEC jd;
    // 工作池：JD_SZBUF(512) + R0.03 工作区 ~3.1KB（JD_FASTDECODE=1，LVGL cnf）
    uint8_t pool[4096];
    JRESULT r = jd_prepare(&jd, InFunc, pool, sizeof(pool), &c);
    if (r != JDR_OK) {
        if (err != nullptr) *err = JResultText(r);
        return false;
    }
    if (jd.width == 0 || jd.height == 0) {
        if (err != nullptr) *err = "图像尺寸异常";
        return false;
    }
    c.width = jd.width;
    c.height = jd.height;
    out->orig_width = jd.width;
    out->orig_height = jd.height;

    try {
        out->storage.resize(static_cast<size_t>(c.width) * c.height * 3);
    } catch (const std::bad_alloc&) {
        if (err != nullptr) *err = "内存不足（解码缓冲）";
        return false;
    }
    out->offset = 0;
    c.rgb = out->storage.data();

    r = jd_decomp(&jd, OutFunc, 0);  // scale=0：LVGL cnf JD_USE_SCALE=0，恒全尺寸
    if (r != JDR_OK) {
        out->Clear();
        if (err != nullptr) *err = JResultText(r);
        return false;
    }
    out->width = c.width;
    out->height = c.height;
    return true;
}

}  // namespace rlcd_sim
