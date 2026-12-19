#ifndef RLCD_UI_HOST_WEB_CONFIG_SERVER_H
#define RLCD_UI_HOST_WEB_CONFIG_SERVER_H

// 设备端按需 HTTP 配置服务（工单 08）。host 层：允许依赖 ESP-IDF/xiaozhi 核心。
//
// 三入口共用本单例（spec 用户故事 39/43）：MCP self.webconfig.open / 串口
// webcfg on|off|status（control_plane.cc）与 设置页 textcfg 动作、webcfg 页
// KEY 长按（经 WebConfigControl 服务，device_services.cc 适配到本类）。
//
// - 单文件 HTML 内嵌固件（main/CMakeLists EMBED_FILES，零外部 CDN，手机浏览器
//   友好，中文界面）；仅局域网、无鉴权（spec 决策，10 分钟自动关闭兜底）。
// - REST JSON 端点（分发映射表 = apps/webcfg_model.h ClassifyKey）：
//     GET  /                内嵌配置页
//     GET  /api/config      全量快照（settings/text/wifi/calendar/info/倒计时）
//     POST /api/settings    {key,value} → 与 MCP/串口同一 ApplySettingKeyValue
//     POST /api/text        {key,value} → weather.*/clock.* NVS key 契约
//     POST /api/wifi        {ssid,password} → SsidManager + 延迟重连
//     GET  /api/calendar    {ready,events[]}（工单 10 设备实现未接入时 ready=false）
//     POST /api/calendar    {action:add|remove|clear,...} → CalendarStore
//     GET  /api/info        固件信息（与 self.system.info 同数据源）
//     POST /api/reboot      应答后延迟重启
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
    // 访问 URL（"http://<ip>/"）；未连 WiFi 返回 ""。
    std::string GetUrl();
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
    UiRouter* router_ = nullptr;
    CustomLcdDisplay* display_ = nullptr;
};

}  // namespace host
}  // namespace rlcd_ui

#endif  // RLCD_UI_HOST_WEB_CONFIG_SERVER_H
