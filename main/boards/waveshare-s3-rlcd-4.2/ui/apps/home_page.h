#ifndef RLCD_UI_APPS_HOME_PAGE_H
#define RLCD_UI_APPS_HOME_PAGE_H

#include <lvgl.h>

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

#include "ui/apps/home_combination.h"
#include "ui/apps/home_model.h"
#include "ui/apps/battery_cache.h"    // 工单 51 延后项 1：电量 10s 缓存共享件
#include "ui/apps/page_chrome.h"
#include "ui/apps/page_tick_timer.h"
#include "ui/apps/pomodoro_model.h"   // PomodoroSource（b2 番茄钟运行态）
#include "ui/apps/recorder_model.h"   // RecorderSource（b2 录音运行态）
#include "ui/framework/app_context.h"
#include "ui/framework/page.h"

namespace rlcd_ui {

// 主页仪表盘（工单 43，注册 id "home"）——AI 对话页升格的四段式信息仪表盘：
// 系统启动默认页 / 常驻根页 / 对话页（三位一体）。
//
//   a. 顶部时钟带（两态）：空闲大钟态 = 大号 HH:MM + 日期星期 + 天气图标/气温/
//      日出日落（"像一台时钟"）；对话态 = 压缩单行 "14:30 Sun 12-13 晴 25°"。
//      过渡 = Q6 方案 A：对话进入时钟缩小、退出清文字/头像缩回/时钟还原，
//      右列日程+备忘语义与顺序不动（行数随空间两档，见 Combo1Geometry）。
//   c. 中央左右两区 = 可替换"组合"（home_combination.h 架构；本轮 = 组合 1
//      dashboard：左 AI 头像+对话文字 / 右 日程 3 条+备忘列表）。规则引擎
//      优先级层：对话中 > imminent 日程 > 默认组合（home_model HomeRuleSelect）。
//   b2. 图标状态行（全图标无中文、无闪烁）：常驻 WiFi + 电池(图标+%，充电=
//      闪电)；条件显示（仅运行时）：录音机 / Web 配置服务 / 番茄钟。数据源
//      全部现有服务的只读缓存快照（§2.2 锁纪律），组合经 ComposeStatusRow
//      可扩展注册机制（home_model 描述符表）。
//   b1. 底部 5×7 英文提示行 = PageChrome（工单 46 组件；主页隐藏其反色状态栏
//      ——a 区时钟带就是主页的状态栏，SetBarVisible(false)）。
//
// 对话生命周期（工单 43）：主页即对话页——ChatFlowPolicy 以粘性根页模式接线
//（UiRouter::SetChatFlow(feed, "home", sticky=true)）：BOOT 双击全局兜底在
// 主页 = 原地进对话（两态过渡），对话结束不跳页；在其它页对话激活仍自动
// 拉起主页。对话数据源 = ChatFeed（对话页同款 250ms 轮询快照）。
//
// LRU 关系（工单 43 决策记录，README §2.18）：**不豁免销毁**——Destroy()=true
// 低成本重建（控件池 ~45 对象、无位图资产缓存，与月历同量级），维持
// kMaxResidentPages=1 的"任意时刻至多一棵页面树"内存红线（boot ≥25K/会话
// ≥15K）；启动页身份只影响开机导航与退出框架回调的落点，不影响驻留策略。
//
// 按键：对话态 BOOT 短按=上翻 / KEY 短按=下翻（chat_page 同款）；空闲态短按
// 不消费；BOOT 长按（回主菜单）/ BOOT 双击（对话/打断）恒走全局兜底——
// 全局按键语义不变（工单 43 用户明确不改导航）。
//
// 视觉结构（工单 43 R4 终选固化，用户批注"这个效果好"=round3b ②）：
// **C-round @12px** = 反色白底时钟带横幅（黑字 + 黑-on-白天气图标，两端圆角）
// + 左右列 2px 圆角细框（半径 kFrameRadiusPx=12）；对话小态同结构同半径收缩
// （小横幅圆角端 + 列框自 y24 起）。R2/R3/R3.5 探索期的六档 HomeVisualStyle
// 开关与半径参数已拆除（决策记录见工单 43 Comments R4）：终选形态即唯一形态，
// 无运行期风格分支；b2 图标行 / b1 提示行不受风格影响（黑底白图标纪律不变）。
//
// a 区带内信息排布（工单 52 R2 终选固化 = R1 候选①「时钟左置 + 右侧指标格阵」，
// 用户 round1 验收页 fig② 批注"这个方案好，就他了"）：
// - 左列竖排：时间 64px 左对齐 (12,14,w180——顶部呼吸 padding 14px，不贴屏幕顶) /
//   日期 Unifont (12,83,w120) / 日出落 Unifont "↑06:32 ↓17:45" (12,104,w110)；
// - 右区 x200..390：行1 48px 反色图标 (200,14) + 温度 chip ×2 (255,20，只含温度) +
//   现象中文 label (322,28,w70)；行2 y66..82 体感/湿度/UV | 行3 y90..106 风/降水/
//   气压 | 行4 y114..130 能见度/云量/范围（工单 53 R2 固化 3×3 九格阵 = 用户
//   2026-12-19 选定候选 A；列3 label w56 承 "1013hPa"，列1/2 w48）；底 margin 7px；
// - 九指标 = 体感/湿度/UV/风向风力/降水概率(24h 峰值)/今日温度范围 + 气压 hPa/
//   能见度 km/云量 %（工单 53 解析增量；数据源映射见 home_model.h
//   ComposeHomeBandCells 注释；全为 WeatherProvider 只读缓存，零新增请求）；
// - 指标标签无中文（12×10 黑-on-白图标 + Unifont 英文缩写/符号，含 ° 增补字形）；
// - 带高 kIdleBandH=137 不变（下方双列零波及）；对话小态 = 单行小钟态（指标/现象/
//   日出落全让位，48 既有语义）。
// R1 探索开关（HomeBandStyle 四档/面板按钮/sim 导出）已按 43 R4 纪律拆除，形态
// 断言走渲染快照像素特征（sim render §21）；带内像素坐标表见 home_page.cc Build。
// 工单 53 R1 探索开关（ExtraMetricsStyle 四档）同款 R2 拆除（§22 断言终态化）。
class HomePage : public Page {
public:
    static constexpr const char* kPageId = "home";
    // 数据轮询周期（ms）：对话文字/状态图标变化上屏延迟上界（chat_page 同款）
    static constexpr uint32_t kPollPeriodMs = 250;
    // 对话文字字节预算（左列 186×132 滚动窗 ≈7 行；保尾窗口，ChatViewModel）
    static constexpr size_t kTranscriptBudgetBytes = 320;
    // 语义标签（5×7 纯英文，工单 43/54 单一事实源——提示行由 ComposeHintLine
    // 拼装 + 长按/双击文字牌同源；空格风格 = 工单 43 R2 批注 2 双空格规则）
    static constexpr KeySemantics kSemIdle{
        /*lead=*/nullptr, /*boot_long=*/"menu", /*user_long=*/nullptr,
        /*boot_double=*/"chat", /*user_double=*/nullptr, /*tail=*/nullptr};
    static constexpr KeySemantics kSemChat{
        /*lead=*/"B/K scroll", /*boot_long=*/"menu", /*user_long=*/nullptr,
        /*boot_double=*/"stop", /*user_double=*/nullptr, /*tail=*/nullptr};

    // pomodoro/recorder = b2 状态行条件图标的只读数据源（构造注入，可空——
    // 空 = 对应条件图标永不显示；DevicePomodoro/DeviceRecorder 与
    // MockPomodoro/MockRecorder 对位，PomodoroPage/RecorderPage 同款模式）。
    HomePage(const AppContext& ctx, PomodoroSource* pomodoro, RecorderSource* recorder)
        : ctx_(ctx), pomodoro_(pomodoro), recorder_(recorder), chrome_(ctx) {}

    const char* Id() const override { return kPageId; }
    const char* Title() const override { return "主页"; }
    PageChrome& chrome() { return chrome_; }  // 工单 54：单一事实源审计断言入口

    void Build(lv_obj_t* parent) override;
    void OnEnter() override;
    void OnLeave() override;
    bool OnKey(const KeyEvent& key) override;
    void OnRedraw() override;
    bool Destroy() override;

    // 日程/备忘变更后的即时失效（控制面 PostTask 投递，月历 InvalidateEvents
    // 同款模式；未激活/未 Build 时仅置脏标志）。任意线程安全（原子标志）。
    void InvalidateData() { data_dirty_ = true; }

    // 终选视觉参数（R4 固化：C-round @12px；圆角 = LVGL AA 经 1-bit 阈值化，
    // 干净阶梯无灰边，round3b 特写检视过）
    static constexpr int kFrameRadiusPx = 12;
    static constexpr int kRoundBorderPx = 2;
    // 工单 52：横幅指标格数；工单 53 R2 固化 = 3×3 九格（+气压/能见度/云量，
    // 用户 2026-12-19 选定候选 A；R1 探索开关已拆，43 R4 纪律）
    static constexpr int kBandMetricCount = 9;

    // ===== 测试/验收观测面（外部行为，渲染断言用） =====
    bool chat_mode() const { return chat_mode_; }
    HomeCenterMode center_mode() const { return center_mode_; }
    const std::string& active_combination() const { return active_combo_id_; }
    const std::string& clock_text() const { return last_clock_text_; }     // 带内主文案
    const std::string& date_text() const { return last_date_text_; }
    const std::string& weather_chip() const { return last_weather_chip_; }
    const std::string& sun_text() const { return last_sun_text_; }   // ↑06:32 ↓17:45
    const std::string& phen_text() const { return last_phen_text_; }  // 工单 52 现象独立 label
    std::string metric_text(int i) const;          // 工单 52 指标格 0..5（越界空串）
    const std::vector<StatusRowItem>& status_row() const { return status_row_; }
    const std::string& transcript() const { return dashboard_.transcript_text(); }
    const std::string& emotion() const { return dashboard_.emotion(); }
    const std::string& schedule_line(size_t i) const { return dashboard_.schedule_line(i); }
    const std::string& memo_line(size_t i) const { return dashboard_.memo_line(i); }
    size_t memo_overflow() const { return center_data_.memo_overflow; }
    bool schedule_row_inverted(size_t i) const;  // imminent 反白态
    bool hint_is_chat() const;
    bool weather_widgets_visible() const;  // 工单 49：图标/chip 部件 HIDDEN 观测
    bool battery_label_visible() const;    // b2 电量 % 文本部件实际可见性观测

private:
    void Refresh();                       // 250ms 轮询 + 1Hz 兜底的统一刷新入口
    void RebuildCachedData(const CalendarNow& now, bool synced);  // 分钟戳/脏标志驱动
    void FormatMemoSection(size_t max_rows);   // 备忘行文本（行数随 mode 两档）
    void ApplyBandMode(bool chat_mode);   // a 区两态切换（重摆 + 显隐 + 终选风格几何）
    void ApplyFinalStyle();               // R4 终选形态套用（横幅/圆角框/配色）
    void RefreshStatusRow();              // b2 组合 + 布局（签名变化才重摆）
    static void PollTimerCb(lv_timer_t* timer);

    AppContext ctx_;
    PomodoroSource* pomodoro_;
    RecorderSource* recorder_;
    PageChrome chrome_;                    // b1 提示行（反色状态栏隐藏不用）
    HomeCombinationRegistry combos_;       // 组合注册表（本轮仅 dashboard）
    HomeComboDashboard dashboard_;         // 组合 1（静态成员，注册表持指针）
    HomeCombination* active_combo_ = nullptr;
    HomeRuleParams rule_params_;           // 参数层（本轮默认值，接口预留）

    lv_obj_t* root_ = nullptr;
    // a. 时钟带（两态控件一次建齐，ApplyBandMode 显隐/重摆）
    lv_obj_t* band_bg_ = nullptr;        // 反色横幅白底（终选形态常显，两端圆角）
    lv_obj_t* big_time_label_ = nullptr;   // HH:MM（alibaba_black_64；47 R4 用户批注回退 B5）
    lv_obj_t* date_label_ = nullptr;       // "Sun 2026-12-13"
    lv_obj_t* weather_img_ = nullptr;      // 48×48 天气图标（黑-on-白反色变体）
    lv_obj_t* temp_label_ = nullptr;       // 温度（16px ×2 变换 ≈32px 视觉）
    lv_obj_t* sun_label_ = nullptr;        // 日出日落文字行（Unifont ↑/↓，工单 48 R2）
    lv_obj_t* small_label_ = nullptr;      // 对话态单行
    // 工单 52 R1：现象独立 label（候选档；档 0 隐藏——chip 含现象）+ 6 指标格
    // （体感/湿度/UV/风/降水/范围；12×10 黑-on-白图标 + Unifont 短值；档 0 隐藏）
    lv_obj_t* phen_label_ = nullptr;
    lv_obj_t* met_icons_[kBandMetricCount] = {};
    lv_obj_t* met_labels_[kBandMetricCount] = {};
    // c. 中央区（组合渲染容器）
    lv_obj_t* center_region_ = nullptr;
    // 终选 C-round 左右列圆角细框（2px/半径12；替代旧竖分隔线）
    lv_obj_t* frame_left_ = nullptr;
    lv_obj_t* frame_right_ = nullptr;
    // b2. 图标状态行（控件池：5 图标 + 电池 % 文本）
    lv_obj_t* status_img_[kStatusIconKindCount] = {};
    lv_obj_t* batt_label_ = nullptr;

    PageTickTimer poll_timer_;

    // ---- 逻辑态（跨 Destroy/重建保持） ----
    std::atomic<bool> data_dirty_{true};   // InvalidateData 置位（任意线程）
    HomeCenterData center_data_;           // 组装缓存（右列文本/标记）
    std::vector<MemoItem> memo_cache_;     // 备忘快照缓存（分钟戳/脏标志驱动重读）
    std::vector<StatusRowItem> status_row_;
    bool chat_mode_ = false;
    HomeCenterMode center_mode_ = HomeCenterMode::kDefault;
    std::string active_combo_id_;
    bool has_imminent_ = false;

    // ---- 视图态缓存（"变化才写"；Destroy 必清，工单 23 契约） ----
    std::string last_clock_text_, last_date_text_, last_weather_chip_, last_sun_text_;
    std::string last_small_text_;
    std::string last_phen_text_;                 // 工单 52 现象 label 缓存
    std::string met_cache_[kBandMetricCount];    // 工单 52/53 指标格短值缓存（9 格）
    HomeBandCells cells_cache_;                  // 工单 52 指标格观测面数据
    int64_t last_minute_stamp_ = -1;       // 绝对分钟戳（工单 10 决策 7 纪律）
    int weather_icon_rendered_ = -1;       // 天气图标档位（变化才换 src）
    std::string status_row_sig_;           // 状态行签名（id:variant:text 串联）
    BatteryCache battery_cache_;           // 电量 10s 缓存（工单 51 延后项 1 共享件）
    std::string hint_cache_;               // 当前提示行（两态切换判据）
};

}  // namespace rlcd_ui

#endif  // RLCD_UI_APPS_HOME_PAGE_H
