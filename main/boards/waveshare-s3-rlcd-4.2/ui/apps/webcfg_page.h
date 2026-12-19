#ifndef RLCD_UI_APPS_WEBCFG_PAGE_H
#define RLCD_UI_APPS_WEBCFG_PAGE_H

#include <lvgl.h>

#include <cstdint>
#include <string>

#include "ui/apps/page_chrome.h"
#include "ui/framework/app_context.h"
#include "ui/framework/page.h"

namespace rlcd_ui {

// Web 配置框架页（工单 08）。注册 id "webcfg"（非槽位页面，主菜单末尾追加段）。
// 开启（设置页 textcfg / 串口 webcfg on / MCP self.webconfig.open）后跳转本页：
// ┌────────────────────────────────────┐
// │ 14:30 Mon 08   24.5C 60%  📶 ▮ 88% │ ← PageChrome 反色状态栏（工单 46）
// │ Web 配置页                          │
// │ ┌────────┐  访问地址                │
// │ │ QR 码  │  http://10.0.0.23/      │
// │ │ (URL)  │  ● 服务运行中            │
// │ └────────┘  自动关闭剩余 9:41        │
// │              仅局域网 · 无鉴权        │
// │   Hold K on/off  Hold B menu       │ ← PageChrome 5×7 提示行（工单 46）
// └────────────────────────────────────┘
//
// 数据源 = WebConfigControl 服务（真机 esp_http_server / 模拟器 Mock 占位）。
// 二维码用 LVGL lv_qrcode（LV_USE_QRCODE，两端构建同开；未开时优雅降级只显 URL）。
//
// 键位：KEY 长按 = 开启/关闭服务（本页消费）；BOOT 长按不消费 → 全局兜底返回；
// BOOT 双击不消费 → 全局兜底 ToggleChat。OnRedraw（1Hz）刷新自动关闭倒计时
// （文本变化才写 label，避免无谓整屏刷新——1-bit 屏每帧整屏推送）。
class WebConfigPage : public Page {
public:
    static constexpr const char* kPageId = "webcfg";
    // 语义标签（工单 46/54；提示行 + 长按文字牌单一事实源，5×7 ≤66 字符）：
    // KEY 长按=开/关服务（本页消费）/ BOOT 长按=回主菜单（全局兜底）。
    static constexpr KeySemantics kSem{
        /*lead=*/nullptr, /*boot_long=*/"menu", /*user_long=*/"on/off",
        /*boot_double=*/nullptr, /*user_double=*/nullptr, /*tail=*/nullptr};

    explicit WebConfigPage(const AppContext& ctx) : ctx_(ctx), chrome_(ctx) {}

    const char* Id() const override { return kPageId; }
    const char* Title() const override { return "Web 配置"; }
    PageChrome& chrome() { return chrome_; }  // 工单 54：单一事实源审计断言入口

    void Build(lv_obj_t* parent) override;
    void OnEnter() override;
    void OnLeave() override;
    bool OnKey(const KeyEvent& key) override;
    void OnRedraw() override;  // 1Hz：倒计时/状态跟随
    // 工单 23：销毁对象树（QR canvas 随树释放）+ 倒计时缓存失效。
    bool Destroy() override;

    // ===== 测试/验收观测面（外部行为） =====
    const std::string& url_text() const { return url_text_; }
    const std::string& status_text() const { return status_text_; }
    bool showing_running() const { return showing_running_; }

private:
    void Refresh();  // 读服务状态 → URL/QR/状态/脚注全量刷新
    void UpdateRemaining(bool force);  // 倒计时行（变化才写）
    void ToggleService();  // KEY 长按：开启/关闭（与三入口同一宿主实现）

    AppContext ctx_;
    PageChrome chrome_;  // 工单 46：反色状态栏 + 5×7 提示行
    std::string url_text_;
    std::string status_text_;
    bool showing_running_ = false;
    uint32_t last_remaining_ = 0xFFFFFFFFu;

    lv_obj_t* root_ = nullptr;
    lv_obj_t* title_label_ = nullptr;
    lv_obj_t* qr_box_ = nullptr;   // 白底静区容器（QR 可扫描性依赖亮底边框）
    lv_obj_t* qr_ = nullptr;       // lv_qrcode canvas（LV_USE_QRCODE 未开时 nullptr）
    lv_obj_t* url_caption_label_ = nullptr;
    lv_obj_t* url_label_ = nullptr;
    lv_obj_t* status_label_ = nullptr;
    lv_obj_t* remain_label_ = nullptr;
    lv_obj_t* note_label_ = nullptr;
};

}  // namespace rlcd_ui

#endif  // RLCD_UI_APPS_WEBCFG_PAGE_H
