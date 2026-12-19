#ifndef RLCD_UI_APPS_MUSIC_PAGE_H
#define RLCD_UI_APPS_MUSIC_PAGE_H

#include <lvgl.h>

#include <cstdint>
#include <string>
#include <vector>

#include "ui/apps/music_model.h"
#include "ui/apps/page_chrome.h"
#include "ui/apps/page_tick_timer.h"  // 工单 34：页内 tick 定时器共享组件
#include "ui/framework/app_context.h"
#include "ui/framework/delete_rhythm.h"
#include "ui/framework/page.h"

namespace rlcd_ui {

// 音乐 App（工单 15，注册 id "music" = 工单 05 槽位契约，注册后主菜单自动点亮）。
// 双音源同页三视图（spec 用户故事 30-32）：
//
// ① 列表视图（本地 SD）：/sdcard/music 的 mp3/wav 选曲 + 统一删除节奏
// ┌────────────────────────────────────┐
// │ 音乐 · 本地 6 首        14:30   88% │  顶带：标题/墙钟/电量
// │  > ♪ 夜曲            ← 选中行反白   │  6 行 × 28px（>6 首滚动窗口）
// │    稻香                             │  ♪ = 正在播放曲目
// │    ...                              │
// │ 共 6 首 · 模式:循环                  │  状态行（待删时=删除节奏提示）
// │ BOOT短按=下一项 KEY短按=上一项 KEY双击=播放│
// │ KEY长按=删除 BOOT长按=主菜单 双击=对话 │
// └────────────────────────────────────┘
// 空态（无卡/无歌）：行区改显引导文案（插卡提示 / 拷歌路径 / AI 推流不需要卡）。
//
// ② 本地播放视图：曲目/进度/状态/模式
// ┌────────────────────────────────────┐
// │ 音乐 · 本地播放          14:30  88% │
// │  夜曲                               │  曲名（16px 截断）
// │     01:23        / 03:45           │  48px 已播 + 16px 总时长（未知="--:--"）
// │  ▓▓▓▓▓▓▓░░░░░░░░░░░░░░░░░░░░░░░░  │  进度条
// │  播放中 · 模式:循环 · 2/6            │  状态行（让路中="会话中 · 自动暂停"）
// │ BOOT短按=暂停/恢复 KEY短按=下一曲     │
// │ KEY双击=模式 KEY长按=回列表          │
// └────────────────────────────────────┘
//
// ③ 推流歌词视图（AI"放首歌"自动切入，沿用 application.cc 推流链路数据）：
// ┌────────────────────────────────────┐
// │ 音乐 · AI 推流           14:30  88% │
// │ 晴天                                │  歌名
// │ 周杰伦                              │  歌手
// │ ──────────────────────────────────  │
// │ 上一句歌词                          │  三行卡拉 OK（当前句反白条）
// │█当前歌词（反白）█                    │
// │ 下一句歌词                          │
// │ ▓▓▓▓▓▓▓▓░░░░░░░░░  01:23 / 03:45   │  进度条 + 时间
// │ AI 推流播放中                        │
// │ KEY长按=本地列表（推流继续）          │
// └────────────────────────────────────┘
//
// 数据源（构造注入，对位 PomodoroPage×PomodoroSource 模式）：
// - MusicSource local：本地播放（真机 DeviceMusic → managers/music_player.cc；
//   模拟器 MockMusicSource）。可为 nullptr（未绑定 → 列表恒空态，键位安全无操作）。
// - MusicFeed stream：AI 推流快照（真机 MusicFeedBridge ← Display SetMusic* 桥接；
//   模拟器 MockMusicFeed）。可为 nullptr（永不进推流视图）。
//
// 视图仲裁（决策记录见工单 15 Comments）：
// - OnEnter：推流进行中 → ③；本地播放/暂停中 → ②；否则 → ①；
// - 推流 inactive→active 边沿：自动切 ③（"放首歌"即来即显，legacy 同语义）；
// - 推流 active→inactive 边沿且仍在 ③：回落本地视图（②/①）；
// - ③ 里 KEY 长按 → 手动切 ①（推流播放继续，音频不断；边沿触发不回弹）；
// - ② 里本地播放自然停止（once 模式曲终等）→ 自动回 ①。
//
// 键位（spec 全局键位族 + §2.5 删除节奏；BOOT 长按/双击恒不消费 → 全局兜底）：
// - ①：BOOT 短按=下一项 / KEY 短按=上一项 / KEY 双击=播放选中曲（进 ②）/
//      KEY 长按=删除节奏（待删→再长按真删，BOOT 短按取消，4s 超时）；
// - ②：BOOT 短按=暂停/恢复 / KEY 短按=下一曲 / KEY 双击=模式循环（NVS 持久化）/
//      KEY 长按=回列表 ①（播放继续，后台出声）；
// - ③：KEY 长按=切本地列表 ①；其余不消费（BOOT 双击=ToggleChat，application
//      既有语义会停推流）。
//
// 更新路径：页内 250ms lv_timer（OnEnter 恢复/OnLeave 暂停）驱动快照轮询/
// 删除节奏 Tick/闪烁相位；宿主 1Hz OnRedraw 双保险。控件值变化才写
// （1-bit 屏每个脏区都触发整屏推送，工单 25 内存/刷新纪律）。
class MusicPage : public Page {
public:
    static constexpr const char* kPageId = "music";  // 工单 05 槽位 id 契约
    // 模式持久化：ns/key 契约在 MusicModel（页面与串口 music mode 命令共用）
    static constexpr int kMaxRows = 6;             // 列表可见行数（滚动窗口）
    static constexpr uint32_t kTickPeriodMs = 250; // = DeleteRhythm 闪烁半周期

    // 语义标签（工单 46/54 单一事实源；三视图各一处常量，随视图切换经
    // chrome_.SetKeySemantics 呈现提示行 + 长按/双击文字牌）：
    // ① 列表：B/K 选项、KEY 双击播放、KEY 长按删除、BOOT 长按主菜单；
    // ② 本地播放：B 暂停/恢复、K 下一曲、KEY 双击模式、KEY 长按回列表；
    // ③ 推流歌词：KEY 长按回本地列表（推流继续）。
    static constexpr KeySemantics kSemList{
        /*lead=*/"B/K sel", /*boot_long=*/"menu", /*user_long=*/"del",
        /*boot_double=*/nullptr, /*user_double=*/"play", /*tail=*/nullptr};
    static constexpr KeySemantics kSemLocal{
        /*lead=*/"B pause  K next", /*boot_long=*/nullptr, /*user_long=*/"list",
        /*boot_double=*/nullptr, /*user_double=*/"mode", /*tail=*/nullptr};
    static constexpr KeySemantics kSemStream{
        /*lead=*/nullptr, /*boot_long=*/nullptr, /*user_long=*/"local list",
        /*boot_double=*/nullptr, /*user_double=*/nullptr, /*tail=*/"(stream continues)"};

    enum class View : uint8_t {
        kList,    // ① 本地列表
        kLocal,   // ② 本地播放
        kStream,  // ③ 推流歌词
    };

    // local/stream 均可为 nullptr（未绑定安全降级：恒空态/永不进推流视图）。
    MusicPage(const AppContext& ctx, MusicSource* local, MusicFeed* stream);

    const char* Id() const override { return kPageId; }
    const char* Title() const override { return "音乐"; }
    PageChrome& chrome() { return chrome_; }  // 工单 54：单一事实源审计断言入口

    void Build(lv_obj_t* parent) override;
    void OnEnter() override;
    void OnLeave() override;
    bool OnKey(const KeyEvent& key) override;
    void OnRedraw() override;
    // 工单 23：销毁对象树 + tick 定时器；视图/选中位等逻辑态跨重建保持。
    bool Destroy() override;

    // ===== 测试/验收观测面（外部行为） =====
    View view() const { return view_; }
    bool delete_pending() const { return rhythm_.pending(); }
    int selected() const { return last_local_.selected; }
    const std::string& status_text() const { return status_text_; }
    size_t track_count() const { return tracks_.size(); }

private:
    void BindRhythm();
    void DeleteSelected();
    void LoadSettings();
    void SaveSettings();
    View PickLocalView() const;          // 本地播放/暂停中 → kLocal，否则 kList
    void ArbitrateViews();               // 推流边沿检测 + 停止回落（tick 驱动）
    void SyncLocal();                    // 拉取本地快照到 last_local_（源变更后调用）
    void Refresh();                      // 按当前视图分发刷新
    void RefreshList();
    void RefreshLocal();
    void RefreshStream();
    void SetViewVisible(View view);
    void SetLabelIfChanged(lv_obj_t* label, const char* text);
    uint32_t NowMs() const;
    static void TickTimerCb(lv_timer_t* timer);

    AppContext ctx_;
    MusicSource* local_;
    MusicFeed* stream_;
    DeleteRhythm rhythm_;
    PageChrome chrome_;  // 工单 46：反色状态栏（中区=视图标题）+ 5×7 提示行

    // 逻辑态（跨 Destroy/重建保持；初始化在构造/OnEnter，不放 Build）
    View view_ = View::kList;
    std::vector<std::string> tracks_;        // 曲目路径缓存（OnEnter/删除后重扫）
    bool sd_ready_ = false;                  // OnEnter 缓存（SdReady 含 IO）
    LocalMusicSnapshot last_local_;          // 最近一次本地快照
    bool last_stream_active_ = false;        // 推流边沿检测锚点
    int window_start_ = 0;                   // 列表滚动窗口首行下标

    // 控件（Build 建立 / Destroy 置空）
    lv_obj_t* root_ = nullptr;
    // ① 列表视图
    lv_obj_t* list_view_ = nullptr;
    lv_obj_t* row_labels_[kMaxRows] = {nullptr};
    lv_obj_t* list_status_label_ = nullptr;
    lv_obj_t* empty_labels_[3] = {nullptr};  // 空态主文案 + 两行引导
    // ② 本地播放视图
    lv_obj_t* local_view_ = nullptr;
    lv_obj_t* local_name_label_ = nullptr;
    lv_obj_t* local_pos_label_ = nullptr;    // 48px 已播时长
    lv_obj_t* local_dur_label_ = nullptr;    // 16px "/ MM:SS"
    lv_obj_t* local_bar_ = nullptr;
    lv_obj_t* local_state_label_ = nullptr;
    // ③ 推流歌词视图
    lv_obj_t* stream_view_ = nullptr;
    lv_obj_t* stream_title_label_ = nullptr;
    lv_obj_t* stream_artist_label_ = nullptr;
    lv_obj_t* stream_lyric_prev_ = nullptr;
    lv_obj_t* stream_lyric_cur_ = nullptr;   // 反白条（白底黑字）
    lv_obj_t* stream_lyric_next_ = nullptr;
    lv_obj_t* stream_bar_ = nullptr;
    lv_obj_t* stream_time_label_ = nullptr;
    lv_obj_t* stream_status_label_ = nullptr;

    PageTickTimer tick_timer_;  // 工单 34：PageTickTimer 组件（原 lv_timer_t* 样板）
    std::string status_text_;                // 观测面缓存（列表状态行）
};

}  // namespace rlcd_ui

#endif  // RLCD_UI_APPS_MUSIC_PAGE_H
