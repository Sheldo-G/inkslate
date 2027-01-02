#ifndef RLCD_UI_HOST_WEB_CONFIG_SERVER_H
#define RLCD_UI_HOST_WEB_CONFIG_SERVER_H

// 设备端按需 HTTP 配置服务（工单 08；工单 60 加固：会话 token 闸门 + 秘密掩码 +
// host 白名单）。host 层：允许依赖 ESP-IDF/xiaozhi 核心。
//
// 三入口共用本单例（spec 用户故事 39/43）：MCP self.webconfig.open / 串口
// webcfg on|off|status（control_plane.cc）与 设置页 textcfg 动作、webcfg 页
// KEY 长按（经 WebConfigControl 服务，device_services.cc 适配到本类）。
//
// - 单文件 HTML 内嵌固件（main/CMakeLists EMBED_FILES，零外部 CDN，手机浏览器
//   友好，中文界面）。
// - **鉴权（工单 60 S-07，取代 08 的"无鉴权"决策）**：每次 Start 生成 12 位 hex
//   会话 token 并嵌入 QR URL（`?t=`），全部 `/api/*` 端点入口第一句过闸门
//   （GateToken）——无 token / 错 token / 窗口外一律 **403 + JSON 说明**，不触碰
//   任何配置数据。token 生命周期 = 服务窗口（idle Stop / webcfg off 即失效，
//   重开换新）。扫码手机自动持证 = 零 UX 成本；跨源简单 POST 拿不到 token，
//   CSRF 顺带消解（Origin/Referer/Content-Type 强制栈**跳过**，理由见 ADR-0002）。
//   `GET /`（静态内嵌页，零秘密）不要求 token：手动输地址仍能打开页面并看到
//   "请扫码"引导，但读不到、改不了任何配置。
// - **秘密掩码（工单 60 S-05）**：`GET /api/config` 对秘密类 key（表驱动
//   `WebConfigModel::IsSecretTextKey`，当前 = weather.api_key）只回掩码形
//   （前 4 + `***`）+ `secrets.<key>.configured` 布尔，原值不出设备；
//   weather.api_host 属半敏感（官方文档：API Host 本身是认证的一部分）——写入受
//   官方域白名单闸（S-06，双闸：apps SetTextValue + qweather_client LoadConfig），
//   读取仅对持证者原值可见。
// - REST JSON 端点（分发映射表 = apps/webcfg_model.h ClassifyKey）：
//     GET  /                内嵌配置页（无需 token；页面自行读 ?t= 透传）
//     GET  /api/config      全量快照（settings/text[掩码]/secrets/wifi/calendar/info）
//     POST /api/settings    {key,value} → 与 MCP/串口同一 ApplySettingKeyValue
//     POST /api/text        {key,value} → weather.*/clock.* NVS key 契约
//     POST /api/wifi        {ssid,password} → SsidManager + 延迟重连
//     GET  /api/calendar    {ready,events[]}（工单 10 设备实现未接入时 ready=false）
//     POST /api/calendar    {action:add|remove|clear,...} → CalendarStore
//     GET/POST /api/memo    备忘批量编辑（工单 43）
//     GET  /api/info        固件信息（与 self.system.info 同数据源）
//     POST /api/reboot      应答后延迟重启
//   除 `GET /` 外**全部**端点需 token（单一闸门，不做"哪些算敏感"的分类）。
// - 空闲超时：WebConfigModel（apps 层纯逻辑，宿主可测）驱动，10 分钟无请求
//   自动 Stop + 退出 webcfg 页 + 屏上提示（spec 用户故事 40）。
//
// 线程：Start/Stop/StatusText 任意线程（内部互斥）；HTTP handler 在 httpd 任务；
// 退页/屏显经 UiRouter::PostTask 投递 UI 线程（框架"调用方持锁"契约）。
#include <cstdint>
#include <mutex>
#include <string>

#include "ui/apps/webcfg_model.h"

class CustomLcdDisplay;

namespace rlcd_ui {

class UiRouter;

namespace host {

class WebConfigServer {
public:
    static WebConfigServer& Instance();

    // ui_host::Initialize 注入（自动关闭时退页/屏上提示需要）。Bind 前
    // Start/Stop 仍安全（仅跳过 UI 联动）。
    void Bind(UiRouter* router, CustomLcdDisplay* display);

    // 开启（幂等：已运行时仅刷新空闲计时）。未连 WiFi 时失败并在 message
    // 说明原因。message 收屏显/日志文案。
    bool Start(std::string* message);
    // 关闭（幂等安全）；若 webcfg 页在前台则联动退出（投递 UI 线程）。
    void Stop();
    bool IsRunning();
    // 访问 URL（"http://<ip>/"，**不含** token）；未连 WiFi 返回 ""。
    // 用途：屏显 URL 文本、串口/MCP 开启回执（token 不进 MCP，见 ADR-0002）。
    std::string GetUrl();
    // 扫码 URL（"http://<ip>/?t=<token>"，工单 60）：QR 编码本串——手机扫码即
    // 自动持证。未运行/无 token 时退化为裸地址（页面打开后 API 全 403）。
    std::string GetScanUrl();
    // 本服务窗口的会话 token（未运行 = ""）。串口 `webcfg status` 与设备端
    // selftest 持证用；**不**写进屏显/MCP 文案。
    std::string SessionToken();
    // 闸门判据（httpd 任务上下文调用）：窗口内 + token 匹配才 true。
    // 判据本体在 apps 层 WebConfigModel::Authorize（宿主可测），此处只加锁转发。
    bool AuthorizeToken(const std::string& presented_token);
    // 距自动关闭剩余秒数（未运行返回 0）。
    uint32_t IdleRemainingSeconds();
    // 串口 `webcfg status` 文案。
    std::string StatusText();
    // HTTP handler 每请求调用：刷新空闲计时（httpd 任务上下文）。
    void NotifyRequest();
    // 空闲检查定时器回调（esp_timer 任务）：超时则停服务+退页+屏上提示。
    void OnIdleTick();

private:
    WebConfigServer() = default;
    WebConfigServer(const WebConfigServer&) = delete;
    WebConfigServer& operator=(const WebConfigServer&) = delete;

    // 关闭实现：exit_notice 非空时随退页联动写入提示（工单 14 起框架常驻，
    // 仅在无活动页面的罕见态写 ChatFeed 留痕，见 PostExitPage）。
    void StopInternal(const char* exit_notice);
    // 投递 UI 线程：webcfg 页在前台则退出（返回上一级页面）。
    void PostExitPage(const char* notice);

    std::mutex mutex_;
    WebConfigModel model_;
    void* server_ = nullptr;           // httpd_handle_t（避免头文件外泄 esp_http_server）
    void* idle_timer_ = nullptr;       // esp_timer_handle_t
    // 工单 72：Start 的锁外重段（拆语音会话 + httpd_start）执行中标志——并发
    // 二次 Start 直接拒绝（"正在启动，请稍候"），避免双 httpd/双拆会话。
    bool starting_ = false;
    UiRouter* router_ = nullptr;
    CustomLcdDisplay* display_ = nullptr;
};

}  // namespace host
}  // namespace rlcd_ui

#endif  // RLCD_UI_HOST_WEB_CONFIG_SERVER_H
