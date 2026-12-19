#ifndef RLCD_UI_APPS_WEBCFG_MODEL_H
#define RLCD_UI_APPS_WEBCFG_MODEL_H

#include <cstdint>
#include <string>

#include "ui/framework/services.h"

namespace rlcd_ui {

// Web 配置页纯逻辑模型（工单 08）。宿主可测、回绕安全。
//
// 职责（HTTP 服务本体在 host/web_config_server.cc，页面渲染在 apps/webcfg_page.cc）：
// - URL 组装：设备局域网 IP → 手机直达地址（屏显与二维码同一数据源）；
// - 空闲超时状态机：开启/请求刷新/周期 Tick，10 分钟无请求自动关闭
//   （spec 用户故事 40"不留安全尾巴"）；
// - 配置项→命令分发的映射表：Web REST key 分类到 settings（与 MCP/串口同一
//   SetValueFromString 路径）/ text（weather.*、clock.* NVS key 契约，工单
//   11/12 消费同名 key）/ wifi / calendar / reboot 五条分发路径。
class WebConfigModel {
public:
    // 10 分钟无请求自动关闭（spec 用户故事 40）
    static constexpr uint32_t kIdleTimeoutMs = 10u * 60u * 1000u;

    // ===== URL 组装 =====
    // ip = 设备局域网 IP（如 "10.0.0.23"），port = HTTP 服务端口（缺省 80 省略）。
    // → "http://10.0.0.23/" 或 "http://10.0.0.23:8080/"。
    // 空/纯空白 ip（未连 WiFi）→ ""（页面显示"URL 不可用"而非坏链接）。
    static std::string BuildUrl(const std::string& ip, uint16_t port = 80);

    // ===== 空闲超时状态机（now_ms = 单调毫秒，uint32 回绕安全） =====
    // 开启服务（幂等：已运行时仅刷新活动时间；WiFi 可用性等前置检查在宿主层）。
    bool Open(uint32_t now_ms);
    // HTTP 请求到达：刷新活动时间（任意线程调用，宿主层负责串行化）。
    void NotifyRequest(uint32_t now_ms);
    // 周期检查：空闲达到 kIdleTimeoutMs 时自动关闭并返回 true（恰好一次）。
    bool Tick(uint32_t now_ms);
    // 手动关闭（webcfg off / 页面动作；未运行时安全无副作用）。
    void Close();
    bool IsRunning() const { return running_; }
    // 距自动关闭的剩余毫秒；未运行或已超期返回 0。
    uint32_t IdleRemainingMs(uint32_t now_ms) const;
    // 本次运行期内的 HTTP 请求计数（webcfg status / 页面状态展示）。
    uint32_t request_count() const { return request_count_; }

    // ===== 配置项 → 命令分发的映射表（Web REST 端点的分发事实来源） =====
    // kSettings：值类设置，走与 MCP/串口完全相同的 SettingsModel::SetValueFromString
    //            + SystemControl::ApplySetting 路径（spec 用户故事 43 三入口同分发）；
    // kText：    文本类配置（天气 Key/Host/城市、世界时钟三城市），写 SettingsStore，
    //            ns/key 契约见 FindTextKey（工单 11/12 消费同名 key）；
    // kWifi：    WiFi 凭据（ssid/password），宿主层走 SsidManager + 重连；
    // kCalendar：日程批量增删，宿主层走 CalendarStore（工单 10 接入设备实现）；
    // kReboot：  远程重启。
    enum class KeyKind : uint8_t {
        kSettings,
        kText,
        kWifi,
        kCalendar,
        kReboot,
        kUnknown,
    };
    // nullptr/空串/未知 key → kUnknown。settings 的动作/信息类 key（wifi/sdcard/
    // sysinfo/version/textcfg）不走 Web 分发，同样归 kUnknown。
    static KeyKind ClassifyKey(const char* web_key);

    // 文本类 key 契约（ui/README §2.12 记录；工单 11 已消费 clock.city1..3、
    // 工单 12 将消费 weather.*——均 ns="ui" + 点分 key，与工单 11 落地实现一致）：
    //   weather.api_key / weather.api_host / weather.city
    //   clock.city1 / clock.city2 / clock.city3
    struct TextKey {
        const char* web_key;  // Web/REST key（点分格式）
        const char* ns;       // SettingsStore 命名空间
        const char* nvs_key;  // 命名空间内 key
        size_t max_len;       // 值最大字节数（超长拒绝，防呆 + NVS 预算）
    };
    static const TextKey* FindTextKey(const char* web_key);  // 非文本 key 返回 nullptr
    static std::string TextKeysList();  // "weather.api_key, ..."（报错提示用）

    // 文本类配置读写（判空安全）：值两端空白清理（Key 带尾部换行会打挂上游 API）；
    // 空值允许（= 清除该项）；未知 key/超长/null store → false + error 说明。
    static bool SetTextValue(SettingsStore* store, const char* web_key,
                             const std::string& value, std::string* error);
    // 未设置/未知 key/null store → ""。
    static std::string GetTextValue(SettingsStore* store, const char* web_key);

private:
    bool running_ = false;
    uint32_t last_request_ms_ = 0;
    uint32_t request_count_ = 0;
};

}  // namespace rlcd_ui

#endif  // RLCD_UI_APPS_WEBCFG_MODEL_H
