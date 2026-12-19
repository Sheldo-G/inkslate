#ifndef RLCD_UI_APPS_POMODORO_PAGE_H
#define RLCD_UI_APPS_POMODORO_PAGE_H

#include <lvgl.h>

#include <atomic>
#include <cstdint>

#include "ui/apps/page_chrome.h"
#include "ui/apps/page_tick_timer.h"  // 工单 34：页内 tick 定时器共享组件
#include "ui/apps/pomodoro_model.h"
#include "ui/framework/app_context.h"
#include "ui/framework/page.h"

namespace rlcd_ui {

// 番茄钟页（工单 13，注册 id "pomodoro" = 工单 05 槽位契约，注册后主菜单自动点亮）。
// 布局（400×300 反射屏，黑底白字，新框架风格）：
// ┌────────────────────────────────────┐
// │ 番茄钟            14:30       88%  │  顶带：标题 / 墙钟 / 电量
// │               专注中                │  状态行（结束横幅时="时间到！专注完成"）
// │               20:35                │  大倒计时（alibaba_black_64，空闲=待启动预览）
// │  ▓▓▓▓▓▓▓▓▓░░░░░░░░░░░░░░░░░░░░░░  │  进度条（白轨黑填充，旧页同款样式）
// │        共 25 分钟 · 白噪音播放中      │  设定信息（SD 降级提示在此）
// │  ┌──────────────────────────────┐  │
// │  │专注│ 白噪音播放中，专注进行中    │  │  AI 状态卡（白底黑字）
// │  └──────────────────────────────┘  │
// │  BOOT短按=暂停/恢复  KEY长按=停止    │  键位提示（随状态动态）
// │  BOOT长按=回主菜单  BOOT双击=AI对话  │
// └────────────────────────────────────┘
//
// 业务内核 = PomodoroSource 抽象（真机 DevicePomodoro 桥接 PomodoroManager：
// 倒计时任务/白噪音 SD 播放/语音态让路全部不动；模拟器 MockPomodoro Mock 时钟引擎）。
// 页面只做渲染与键位映射；文案/进度/格式化全部走 PomodoroModel（宿主可测）。
//
// 键位（与 hello/listdemo/menu 同一语义族）：
// - 空闲：BOOT 短按=分钟档循环（15/25/45/60，NVS 持久化）、KEY 短按=白噪音开关、
//   KEY 长按=按当前设定启动；
// - 运行/暂停：BOOT 短按=暂停/恢复、KEY 长按=停止；
// - BOOT 长按（回主菜单，全局兜底 home，工单 30）/ BOOT 双击（AI 对话）
//   不消费 → 路由全局兜底。
//
// 更新路径（工单 13 决策：页面自持，替代旧 DataUpdateTask 番茄钟轮询块）：
// - 页内 500ms lv_timer（OnEnter 恢复 / OnLeave 暂停，listdemo 同款模式）保证
//   倒计时走秒不受真机省电降频（0.2Hz）影响；宿主 1Hz OnRedraw 双保险；
// - 控件值变化才写（1-bit 屏每个脏区都触发整屏推送，省掉无谓刷新）；
// - 自然结束提醒：source 回调（真机在倒计时任务线程）只置原子标志，
//   UI 侧轮询消费并点亮 kFinishedBannerMs 横幅——跨线程零 LVGL 触碰。
class PomodoroPage : public Page {
public:
    static constexpr const char* kPageId = "pomodoro";  // 工单 05 槽位 id 契约
    // 设定持久化（设备 NVS / 模拟器 MockSettings 同一 ns/key）
    static constexpr const char* kSettingsNs = "pomodoro";  // <=15 字符（NVS 限制）
    static constexpr const char* kMinutesKey = "minutes";
    static constexpr const char* kNoiseKey = "noise";
    // 页内刷新定时器周期：倒计时整秒走字，500ms 保证显示滞后不超过半秒
    static constexpr uint32_t kTickPeriodMs = 500;

    // 语义标签（工单 46/54 单一事实源；随状态切换，经 chrome_.SetKeySemantics
    // 呈现）：空闲=选分钟/白噪音/启动；运行/暂停=暂停恢复/停止。
    // BOOT 长按=主菜单（全局兜底）。
    static constexpr KeySemantics kSemIdle{
        /*lead=*/"B min+  K noise", /*boot_long=*/"menu", /*user_long=*/"start",
        /*boot_double=*/nullptr, /*user_double=*/nullptr, /*tail=*/nullptr};
    static constexpr KeySemantics kSemRun{
        /*lead=*/"B pause/resume", /*boot_long=*/"menu", /*user_long=*/"stop",
        /*boot_double=*/nullptr, /*user_double=*/nullptr, /*tail=*/nullptr};

    // source 可为 nullptr（未绑定时页面降级为静态展示，键位无操作不崩溃）。
    PomodoroPage(const AppContext& ctx, PomodoroSource* source);

    const char* Id() const override { return kPageId; }
    const char* Title() const override { return "番茄钟"; }
    PageChrome& chrome() { return chrome_; }  // 工单 54：单一事实源审计断言入口

    void Build(lv_obj_t* parent) override;
    void OnEnter() override;
    void OnLeave() override;
    bool OnKey(const KeyEvent& key) override;
    void OnRedraw() override;
    // 工单 23：销毁对象树 + tick 定时器；倒计时业务态在 PomodoroSource 不受影响。
    bool Destroy() override;

    // ===== 测试/验收观测面（外部行为） =====
    int selected_minutes() const { return sel_minutes_; }
    bool noise_enabled() const { return noise_on_; }
    bool finished_banner_visible() const { return banner_active_; }

private:
    void LoadSettings();
    void SaveSettings();
    void StartSelected();
    void Refresh();        // 快照 → 状态行/倒计时/进度/信息/卡片（变化才写控件）
    void ConsumeFinishedFlag();  // 原子结束标志 → 横幅起停（含超时自动消除）
    void SetLabelIfChanged(lv_obj_t* label, const char* text);
    uint32_t NowMs() const;
    static void TickTimerCb(lv_timer_t* timer);

    AppContext ctx_;
    PomodoroSource* source_;
    PageChrome chrome_;  // 工单 46：反色状态栏（中区=标题）+ 5×7 提示行（随状态切换）
    std::atomic<bool> finished_flag_{false};  // source 回调线程写 / UI 线程读

    bool banner_active_ = false;
    uint32_t banner_start_ms_ = 0;

    int sel_minutes_ = PomodoroModel::kDefaultMinutes;  // 空闲态待启动设定
    bool noise_on_ = true;
    bool noise_available_ = false;  // SD 白噪音可用性缓存（OnEnter/启动时刷新，含文件 IO）

    lv_obj_t* root_ = nullptr;
    lv_obj_t* state_label_ = nullptr;
    lv_obj_t* countdown_label_ = nullptr;
    lv_obj_t* progress_bar_ = nullptr;
    lv_obj_t* info_label_ = nullptr;
    lv_obj_t* card_emotion_label_ = nullptr;
    lv_obj_t* card_status_label_ = nullptr;
    PageTickTimer tick_timer_;  // 工单 34：PageTickTimer 组件（原 lv_timer_t* 样板）
};

}  // namespace rlcd_ui

#endif  // RLCD_UI_APPS_POMODORO_PAGE_H
