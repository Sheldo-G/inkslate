#ifndef RLCD_UI_APPS_RECORDER_PAGE_H
#define RLCD_UI_APPS_RECORDER_PAGE_H

#include <lvgl.h>

#include <cstdint>
#include <string>
#include <vector>

#include "ui/apps/page_chrome.h"
#include "ui/apps/page_tick_timer.h"  // 工单 34：页内 tick 定时器共享组件
#include "ui/apps/recorder_model.h"
#include "ui/framework/app_context.h"
#include "ui/framework/delete_rhythm.h"
#include "ui/framework/page.h"

namespace rlcd_ui {

// 录音机页（工单 16，注册 id "recorder" = 工单 05 槽位契约，注册后主菜单自动点亮）。
// 双视图单页：列表视图（动作行 + 文件列表 + 删除节奏）与录音视图（时长 + 电平条）
// 按快照状态切换。布局（400×300 反射屏，黑底白字，选中行反白）：
//
// 列表视图                          录音视图
// ┌──────────────────────────────┐ ┌──────────────────────────────┐
// │ 录音机 · 3 条                 │ │           录音中              │
// │ > 开始录音        ← 动作行    │ │  REC ←250ms 闪烁              │
// │   rec_0003.wav 01:23 2.7MB   │ │           00:35   ←64px 大字  │
// │   rec_0002.wav 00:08 258KB   │ │       上限 10:00 · 到时自动保存 │
// │   rec_0001.wav 00:03 96KB    │ │  ▓▓▓▓▓▓▓▓░░░░░░░░ ←电平条    │
// │ （共 6 文件行，超出滚动窗口）   │ │  （消息/无卡提示）             │
// │ （状态行：待删提示/播放进度）   │ │  KEY长按=停止并保存           │
// │  BOOT短按=下一项 KEY短按=上一项│ │  BOOT长按=回主菜单            │
// │  KEY长按=录音/删除 KEY双击=播放│ └──────────────────────────────┘
// └──────────────────────────────┘
//
// 键位（列表视图）：
// - BOOT 短按=下一项 / KEY 短按=上一项（动作行+文件行统一环绕）；
// - KEY 长按：动作行=开始录音；文件行=删除节奏（DeleteRhythm 统一节奏：
//   进待删闪烁 → 再长按确认 → BOOT 短按/4s 超时取消，工单 04 组件复用）；
// - KEY 双击：播放/停止播放选中文件（框架里 KEY 双击原为预留，本页启用）；
// - BOOT 长按（回主菜单）/ BOOT 双击（AI 对话）不消费 → 路由全局兜底。
// 键位（录音视图）：KEY 长按=停止并保存；BOOT 长按=回主菜单（录音继续在
// 后台进行——业务态在 RecorderSource/manager，页面只是视图，重进自动回录音视图）。
//
// 录音中进入 AI 对话（工单 16 决策：暂停而非拒绝——唤醒词是硬验收，无法也不应
// 拒绝）：source 侧自动暂停（快照 kPaused），本页显示"已暂停（对话中）"，
// 对话结束自动续录。BOOT 双击手动开对话同样触发暂停（ChatFlow 自动进对话页，
// 本页 OnLeave；录音不受影响）。
//
// 数据源 = RecorderSource 抽象（recorder_model.h）：真机 DeviceRecorder 桥接
// managers/recorder_manager（音频旁路采集/WAV 落盘/codec 回放）；模拟器
// MockRecorder（Mock 时钟驱动，拨钟即加速）。source 可为 nullptr（降级静态展示）。
//
// 刷新：页内 250ms lv_timer（OnEnter 恢复/OnLeave 暂停，listdemo 同款）——
// 同时驱动 REC/待删闪烁、录音走时、电平条、播放进度；宿主 1Hz OnRedraw 兜底。
// 控件值变化才写（1-bit 屏脏区即整屏推送）。
class RecorderPage : public Page {
public:
    static constexpr const char* kPageId = "recorder";  // 工单 05 槽位 id 契约
    static constexpr int kFileRows = 6;                  // 文件行滚动窗口高度
    static constexpr int kMaxRows = kFileRows + 1;       // + 动作行
    static constexpr uint32_t kTickPeriodMs = 250;       // = DeleteRhythm 闪烁半周期

    // 语义标签（工单 46/54 单一事实源；两视图各一处常量，随视图切换经
    // chrome_.SetKeySemantics 呈现）：列表=B/K 选项、KEY 长按录音(动作行)/
    // 删除(文件行)、KEY 双击播放；录音=KEY 长按停止保存。
    static constexpr KeySemantics kSemList{
        /*lead=*/"B/K sel", /*boot_long=*/"menu", /*user_long=*/"rec/del",
        /*boot_double=*/nullptr, /*user_double=*/"play", /*tail=*/nullptr};
    static constexpr KeySemantics kSemRec{
        /*lead=*/nullptr, /*boot_long=*/"menu", /*user_long=*/"stop+save",
        /*boot_double=*/nullptr, /*user_double=*/nullptr, /*tail=*/nullptr};

    explicit RecorderPage(const AppContext& ctx, RecorderSource* source);

    const char* Id() const override { return kPageId; }
    const char* Title() const override { return "录音机"; }
    PageChrome& chrome() { return chrome_; }  // 工单 54：单一事实源审计断言入口

    void Build(lv_obj_t* parent) override;
    void OnEnter() override;
    void OnLeave() override;
    bool OnKey(const KeyEvent& key) override;
    void OnRedraw() override;
    // 工单 23：销毁两棵视图子树 + tick 定时器；entries_/selected_ 是逻辑状态
    //（初始化在构造函数），跨销毁重建保持。录音业务态在 source 侧不受影响。
    bool Destroy() override;

    // ===== 测试/验收观测面（外部行为） =====
    int selected() const { return selected_; }                  // 0=动作行，1..N=文件行
    bool in_recording_view() const { return rec_view_; }
    size_t entry_count() const { return entries_.size(); }      // 页面缓存的列表

private:
    void BindRhythm();
    void StartRecordingAction();
    void StopAndSave();
    void TogglePlayback();
    void DeleteSelected();       // rhythm on_confirm
    void ReloadList();           // ListRecordings IO（仅低频：进页/收尾/删除后）
    void Refresh();              // 快照 → 视图切换 + 分支刷新
    void RefreshList(const RecorderSnapshot& snap);
    void RefreshRecording(const RecorderSnapshot& snap);
    void SetLabelIfChanged(lv_obj_t* label, const char* text);
    uint32_t NowMs() const;
    static void TickTimerCb(lv_timer_t* timer);

    AppContext ctx_;
    RecorderSource* source_;
    DeleteRhythm rhythm_;
    PageChrome chrome_;  // 工单 46：反色状态栏（中区=标题）+ 5×7 提示行（随视图切换）

    std::vector<RecordingEntry> entries_;  // 文件名升序（source 契约）
    int selected_ = 0;                     // 0=动作行
    int window_start_ = 0;                 // 文件滚动窗口起始下标
    bool rec_view_ = false;                // 当前显示录音视图
    bool blink_on_ = true;                 // REC/待删闪烁相位（250ms 翻转）

    lv_obj_t* root_ = nullptr;
    // 列表视图
    lv_obj_t* list_root_ = nullptr;
    lv_obj_t* row_labels_[kMaxRows] = {};
    lv_obj_t* status_label_ = nullptr;
    // 录音视图
    lv_obj_t* rec_root_ = nullptr;
    lv_obj_t* rec_state_label_ = nullptr;
    lv_obj_t* rec_rec_label_ = nullptr;   // "REC" 闪烁标（录音态 250ms 隐现）
    lv_obj_t* rec_time_label_ = nullptr;  // 64px 走时
    lv_obj_t* rec_cap_label_ = nullptr;
    lv_obj_t* rec_level_bar_ = nullptr;
    lv_obj_t* rec_status_label_ = nullptr;

    PageTickTimer tick_timer_;  // 工单 34：PageTickTimer 组件（原 lv_timer_t* 样板）
    int last_level_ = -1;                 // 电平条"变化才写"缓存
};

}  // namespace rlcd_ui

#endif  // RLCD_UI_APPS_RECORDER_PAGE_H
