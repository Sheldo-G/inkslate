#ifndef MAIN_PSRAM_ALLOCATOR_H_
#define MAIN_PSRAM_ALLOCATOR_H_

#include <esp_heap_caps.h>
#include <cstddef>
#include <new>
#include <vector>

// STL 分配器：优先从 PSRAM 分配，PSRAM 不足时回退内部 RAM（保证可用性）。
//
// 背景：sdkconfig 的 CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL（当前 2048）会让所有
// 小于阈值的默认 malloc 优先落在内部 RAM。音频链路上高频产生的 ~1KB 级缓冲
// （如唤醒词 PCM 环形缓存，2 秒 × 16kHz × int16 ≈ 64KB，每块 1024B）会因此
// 持续吞噬内部 SRAM，导致 TLS(esp-aes DMA)/SPI DMA 等必须用内部内存的路径
// 随机分配失败。此类长生命周期、非 DMA 缓冲应显式走 PSRAM。
template <typename T>
class PsramAllocator {
public:
    using value_type = T;

    PsramAllocator() = default;
    template <typename U>
    PsramAllocator(const PsramAllocator<U>&) noexcept {}

    T* allocate(std::size_t n) {
        std::size_t bytes = n * sizeof(T);
        void* p = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (p == nullptr) {
            // PSRAM 耗尽时回退内部内存，宁可慢/挤也不让音频链路直接失败
            p = heap_caps_malloc(bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        }
        if (p == nullptr) {
            throw std::bad_alloc();
        }
        return static_cast<T*>(p);
    }

    void deallocate(T* p, std::size_t) noexcept {
        heap_caps_free(p);
    }
};

template <typename T, typename U>
bool operator==(const PsramAllocator<T>&, const PsramAllocator<U>&) noexcept { return true; }

template <typename T, typename U>
bool operator!=(const PsramAllocator<T>&, const PsramAllocator<U>&) noexcept { return false; }

// 便捷别名：数据体落在 PSRAM 的 std::vector
template <typename T>
using PsramVector = std::vector<T, PsramAllocator<T>>;

#endif  // MAIN_PSRAM_ALLOCATOR_H_
