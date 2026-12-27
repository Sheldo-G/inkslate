#ifndef __SDCARD_MANAGER_H__
#define __SDCARD_MANAGER_H__

#include <esp_vfs_fat.h>
#include <sdmmc_cmd.h>
#include <driver/sdmmc_host.h>
#include <atomic>
#include <mutex>
#include <string>
#include <vector>

// SD 卡管理器（单例）
// 
// 基于 SDMMC 接口驱动 SD 卡，挂载为 FAT 文件系统。
// 参考 Example/ESP-IDF/06_SD_Card 的 sdcard_bsp 实现。
//
// 默认引脚（Waveshare ESP32-S3-RLCD-4.2 板载 SD 卡槽）：
//   CLK = GPIO38, CMD = GPIO21, D0 = GPIO39
//
// 挂载点：/sdcard
class SdcardManager {
public:
    static SdcardManager& getInstance() {
        static SdcardManager instance;
        return instance;
    }

    // 初始化并挂载 SD 卡（返回 true 表示成功）
    bool init(int clk = 38, int cmd = 21, int d0 = 39);

    // 卸载后重新挂载（设置页"SD 卡重挂载"条目，工单 07）。
    // 未挂载时等价于 init()；挂载中的卡会先正常卸载再重挂（可阻塞数百 ms）。
    // 工单 51（审计 D-04）：与活跃 I/O 互斥——存在 IoLease 持有者（播放/录音
    // 进行中）时拒绝执行返回 false；重挂载进行中新的 lease 获取也失败；
    // 并发 remount 调用经内部互斥串行化。
    bool remount();

    // SD I/O 租约（工单 51）：长程持有 SD FILE* 的路径（音乐播放/录音写盘/
    // 录音回放/白噪音循环）在 I/O 期间持有租约，remount() 据此拒绝并发。
    // acquire 失败 = 重挂载进行中（调用方应放弃本次 SD I/O 并报错）。
    // IoLease 为 RAII 守卫：构造即 acquire，析构自动 release，不可拷贝。
    class IoLease {
    public:
        IoLease();
        ~IoLease();
        IoLease(const IoLease&) = delete;
        IoLease& operator=(const IoLease&) = delete;
        bool ok() const { return ok_; }
    private:
        bool ok_ = false;
    };

    bool acquireIoLease();
    void releaseIoLease();
    bool ioBusy() const { return io_lease_count_.load() > 0; }

    // SD 卡是否已成功挂载
    bool isMounted() const { return mounted_; }

    // 扫描指定目录下的文件列表（返回完整路径）
    // 例如：listFiles("/sdcard/white-noise", ".mp3") 
    std::vector<std::string> listFiles(const char* dir_path, const char* extension = nullptr);

    // 获取挂载点路径
    const char* getMountPoint() const { return mount_point_; }

private:
    SdcardManager() = default;
    ~SdcardManager();

    // 禁止拷贝
    SdcardManager(const SdcardManager&) = delete;
    SdcardManager& operator=(const SdcardManager&) = delete;

    static constexpr const char* TAG = "SdcardManager";
    static constexpr const char* mount_point_ = "/sdcard";
    
    bool mounted_ = false;
    sdmmc_card_t* card_ = nullptr;
    // 工单 51（审计 D-04）：I/O 租约计数 + 重挂载进行中标志（SC 原子，
    // acquire/remount 双侧握手判据，见 .cc 实现注释）
    std::atomic<int> io_lease_count_{0};
    std::atomic<bool> remounting_{false};
    std::mutex remount_mutex_;
};

#endif
