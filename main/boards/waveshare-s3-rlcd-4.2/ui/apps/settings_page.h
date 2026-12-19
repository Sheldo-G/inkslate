#ifndef RLCD_UI_APPS_SETTINGS_PAGE_H
#define RLCD_UI_APPS_SETTINGS_PAGE_H

#include <lvgl.h>

#include <string>

#include "ui/apps/page_chrome.h"
#include "ui/apps/settings_model.h"
#include "ui/framework/app_context.h"
#include "ui/framework/page.h"

namespace rlcd_ui {

// 设置页（工单 07）。布局（400×300 反射屏，黑底白字，选中行反白）：
// ┌────────────────────────────────────┐
// │ 设置                        14:05  │ ← 时钟随 时区/小时制 设置即时变化
// │  ▶ 音量                        75  │ ← 7 行滚动窗口，选中行反白
// │    对比度                      17  │
// │    菜单排布                    滑动 │
// │    时区                        中国 │
// │    小时制                   24小时  │
// │    WiFi              重新配网/断开  │
// │    SD 卡                    重挂载  │
// │ （动作结果/错误提示行）              │
// │  BOOT短按=下一项  KEY短按=上一项     │
// │  KEY长按=进入  BOOT长按=回主菜单     │
// └────────────────────────────────────┘
//
// 键位（工单 07 终稿，模型状态机见 settings_model.h）：
// - 列表态：BOOT 短按=下一项 / KEY 短按=上一项（环绕+窗口滚动）；KEY 长按=进入
//   条目（编辑/信息视图）；BOOT 长按不消费 → 全局兜底回主菜单（工单 30）；
// - 值编辑态：BOOT 短按=减 / KEY 短按=加（数值±step 截断 / 选项循环）；
//   KEY 长按=确认（持久化+即时生效）；BOOT 长按=取消回列表（本页消费）；
// - 信息视图（系统信息/版本）：KEY 长按或 BOOT 长按=返回列表
//   （均消费）；短按无动作（消费防误解）；
// - BOOT 双击任何态不消费 → 全局兜底 ToggleChat（AI 对话）。
//
// 即时生效路径（工单 07 交付物 3）：确认后音量走 AudioControl（codec 自持久化）；
// 其余值类 key 经 SystemControl::ApplySetting（对比度 VCOM / 菜单排布重载 /
// 时区 setenv+tzset）；动作类（WiFi/SD）经 SystemControl 对应方法，结果文案
// 显示在状态行（无卡/失败有屏上错误提示）。服务指针判空安全（缺失时提示）。
//
// 文本类配置不做屏上输入（spec 用户故事 38）："Web 配置"（textcfg）条目为
// 动作项（工单 08）：确认后经 WebConfigControl::Open 开启设备端 HTTP 服务并
// 跳转 webcfg 页（URL+二维码），与串口 webcfg on / MCP self.webconfig.open
// 同一宿主实现。
class SettingsPage : public Page {
public:
    static constexpr const char* kPageId = "settings";  // 主菜单槽位契约（README §2.7）
    static constexpr int kRows = 7;                     // 列表可见行数（滚动窗口）
    static constexpr int kInfoLines = 8;                // 信息视图最大行数

    // 语义标签（工单 46/54 单一事实源；随状态切换，经 chrome_.SetKeySemantics
    // 呈现提示行 + 长按文字牌）：列表=B/K 导航、KEY 长按进入；编辑=B 减/K 加、
    // KEY 长按确认、BOOT 长按取消；信息=KEY/BOOT 长按返回列表。
    static constexpr KeySemantics kSemList{
        /*lead=*/"B/K nav", /*boot_long=*/"menu", /*user_long=*/"enter",
        /*boot_double=*/nullptr, /*user_double=*/nullptr, /*tail=*/nullptr};
    static constexpr KeySemantics kSemEdit{
        /*lead=*/"B -/K +", /*boot_long=*/"cancel", /*user_long=*/"ok",
        /*boot_double=*/nullptr, /*user_double=*/nullptr, /*tail=*/nullptr};
    static constexpr KeySemantics kSemInfo{
        /*lead=*/nullptr, /*boot_long=*/"list", /*user_long=*/"list",
        /*boot_double=*/nullptr, /*user_double=*/nullptr, /*tail=*/nullptr};

    explicit SettingsPage(const AppContext& ctx)
        : ctx_(ctx), model_(ctx.settings, ctx.audio), chrome_(ctx) {}

    const char* Id() const override { return kPageId; }
    const char* Title() const override { return "设置"; }
    PageChrome& chrome() { return chrome_; }  // 工单 54：单一事实源审计断言入口

    void Build(lv_obj_t* parent) override;
    void OnEnter() override;
    void OnLeave() override;
    bool OnKey(const KeyEvent& key) override;
    void OnRedraw() override;  // 1Hz：刷新标题时钟（文本变化才写 label）
    // 工单 23：销毁对象树 + 清"变化才写"缓存（时钟文本/列表签名）。
    bool Destroy() override;

    // ===== 测试/验收观测面（外部行为） =====
    const SettingsModel& model() const { return model_; }
    const std::string& status_text() const { return status_text_; }
    bool info_view_visible() const { return info_visible_; }

private:
    void Refresh();               // 按模型状态整页刷新（列表/编辑/信息 + 提示行）
    void RefreshList();           // 列表行 + 标题时钟 + 状态行
    void RefreshHints();          // 底部两行按键提示（随状态切换）
    void ShowInfoView();          // 进入信息视图：拉快照/静态引导 → 行文本
    void HideInfoView();
    void SetStatus(const std::string& text);
    void ConfirmEdit();           // KEY 长按（编辑态）：Confirm + 生效/执行动作
    void ExecuteAction(const std::string& key, const std::string& value);
    void UpdateClockLabel();      // 标题时钟（时区/小时制即时反映）
    std::string InfoLine(size_t index) const;
    std::string ListSignature() const;  // 列表可视内容签名（外部改值 1Hz 检测）

    AppContext ctx_;
    SettingsModel model_;
    PageChrome chrome_;  // 工单 46：反色状态栏（默认中区=温湿度）+ 5×7 提示行
    bool info_visible_ = false;
    std::string status_text_;
    std::string last_clock_text_;
    std::string last_list_sig_;   // 上次渲染的列表签名（工单 08：外部改值同步）
    std::string info_title_;
    std::string info_lines_[kInfoLines];

    lv_obj_t* root_ = nullptr;
    lv_obj_t* title_label_ = nullptr;
    lv_obj_t* clock_label_ = nullptr;
    // 列表视图
    lv_obj_t* row_objs_[kRows] = {nullptr};
    lv_obj_t* row_names_[kRows] = {nullptr};
    lv_obj_t* row_values_[kRows] = {nullptr};
    lv_obj_t* status_label_ = nullptr;
    // 信息视图
    lv_obj_t* info_root_ = nullptr;
    lv_obj_t* info_title_label_ = nullptr;
    lv_obj_t* info_line_labels_[kInfoLines] = {nullptr};
};

}  // namespace rlcd_ui

#endif  // RLCD_UI_APPS_SETTINGS_PAGE_H
