#ifndef RLCD_UI_APPS_SETTINGS_MODEL_H
#define RLCD_UI_APPS_SETTINGS_MODEL_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "ui/framework/services.h"

namespace rlcd_ui {

// 设置页纯逻辑模型（工单 07；渲染在 apps/settings_page.cc）。
//
// 条目表 = spec"设置页条目清单"的事实来源：音量、屏幕对比度、菜单排布、时区、
// 12/24 小时制、WiFi（重新配网/断开）、SD 卡重挂载、系统信息、版本信息、
// 文本配置引导。key 同时是 MCP `self.settings.get/set` 与串口 `settings` 命令
// 的对外契约（control_plane 复用本模型做同一套校验，spec 用户故事 43）。
//
// 持久化契约（NVS ns="ui"，与工单 05 的 menu_layout 同 ns；README 记录）：
// - contrast    int    13..21（0x0D..0x15，缺省 17=0x11 出厂最佳）
// - timezone    string POSIX TZ（缺省 "CST-8"；data_update_task 开机优先读它）
// - hour_format string "24"|"12"（缺省 "24"；legacy 时钟分钟内生效）
// - menu_layout 复用工单 05 契约（MenuModel::kLayoutKey，值 slide|grid）
// - volume 无自有 key：AudioControl::SetVolume 即持久化（codec NVS
//   audio/output_volume），活值经 GetVolume 读取。
//
// 交互状态机（工单 07 按键终稿，页面 OnKey 直接映射）：
// - 列表态：BOOT 短按=Next / KEY 短按=Prev（环绕+窗口滚动）；KEY 长按=Enter；
//   BOOT 长按不消费 → 路由全局兜底回主菜单（工单 30）；
// - 编辑态（kInt/kChoice/kAction）：BOOT 短按=Adjust(-1) / KEY 短按=Adjust(+1)
//   （数值±step 截断 / 选项循环）；KEY 长按=Confirm（持久化+返回 true，动作类
//   不落盘、由页面执行）；BOOT 长按=Cancel（放弃回列表，页面须消费该键）；
// - 信息态（kInfo）：KEY 长按 / BOOT 长按 = Cancel 回列表（页面均消费）。
//
// 文本类配置（WiFi 密码/天气 Key/城市名）不做屏上输入（spec 用户故事 38）：
// textcfg 条目为动作项"打开Web配置"（工单 08）——确认后开启设备端 HTTP 服务
// 并跳转 webcfg 页（URL+二维码），复杂文本在手机上填写；串口 `settings set
// textcfg open` / MCP self.settings.set 同一分发。
class SettingsModel {
public:
    enum class Kind : uint8_t {
        kInt,     // 数值区间（音量/对比度）
        kChoice,  // 循环选项（排布/时区/小时制）
        kAction,  // 动作条目（WiFi/SD 卡/Web 配置）：选动作后 Confirm 由页面执行
        kInfo,    // 信息视图（系统信息/版本）
    };
    struct Option {
        const char* value;  // 持久化/命令值（MCP/串口契约）
        const char* label;  // 屏显文案
    };
    struct Entry {
        const char* key = "";   // 唯一 key（MCP/串口参数）
        const char* title = ""; // 屏显条目名
        Kind kind = Kind::kInfo;
        int min = 0, max = 0, step = 0;            // kInt 值域
        const Option* options = nullptr;            // kChoice/kAction 选项表
        size_t option_count = 0;
    };
    enum class State : uint8_t { kList, kEdit, kInfo };

    // NVS 契约常量（宿主开机恢复与控制面读写同一 key）
    static constexpr const char* kSettingsNs = "ui";            // <=15 字符
    static constexpr const char* kContrastKey = "contrast";
    static constexpr const char* kTimezoneKey = "timezone";
    static constexpr const char* kHourFormatKey = "hour_format";
    static constexpr int kContrastDefault = 17;  // 0x11 出厂最佳
    static constexpr int kContrastMin = 13;      // 0x0D 推荐下限
    static constexpr int kContrastMax = 21;      // 0x15 推荐上限
    static constexpr int kVolumeStep = 5;
    static constexpr const char* kDefaultTimezone = "CST-8";
    static constexpr const char* kDefaultHourFormat = "24";

    static const Entry kEntries[];
    static constexpr size_t kEntryCount = 10;
    static const Entry* FindEntry(const char* key);  // 未知/空返回 nullptr
    static std::string KeysList();                   // "volume, contrast, ..."
    static bool IsActionKey(const char* key);        // wifi / sdcard / textcfg
    static bool IsInfoKey(const char* key);          // sysinfo / version

    // POSIX TZ 串语法校验（工单 51 / 审计 P2：旧实现任意非空 ≤40 字符串直接
    // setenv/tzset 放行）。文法 = POSIX 基本形式 + M/J/n 夏令时切换规则：
    //   TZ := std [offset] [ dst [offset] "," rule "," rule ]
    //   std/dst := ≥3 字母 | '<' 字母数字+- ≥1 字符 '>'
    //   offset/time := ["+"|"-"] hh [":" mm [":" ss]]（hh ≤ 24）
    //   rule := "M" m "." w "." d ["/" time] | "J" n ["/" time] | n ["/" time]
    // 空串 / >40 字符 / 非法字符（含 ';' '$' '(' 等注入形）/ 组件缺失 / 数字
    // 越界 → false。纯函数零依赖，宿主断言见 ui/tests TestSettingsTzWhitelist。
    static bool IsValidPosixTz(const std::string& tz);

    // store/audio 可为 nullptr（值退默认、持久化静默失败、音量不可用），调用安全。
    SettingsModel(SettingsStore* store, AudioControl* audio);

    // ===== 列表态 =====
    State state() const { return state_; }
    size_t count() const { return kEntryCount; }
    const Entry& At(size_t index) const;  // 越界返回静态空条目（key=""）
    int selected() const { return selected_; }
    void Next();  // 环绕 +1，窗口跟随
    void Prev();  // 环绕 -1，窗口跟随
    void SetSelected(int index);       // 截断进 [0, count-1]
    int window_start() const { return window_start_; }
    void set_visible_rows(int rows);   // 页面可见行数（默认 7；<=0 视为 1）

    // ===== 状态迁移（键位语义见头注释） =====
    bool Enter();           // 列表→编辑/信息；返回是否进入
    void Adjust(int delta); // 编辑态：kInt ±step 截断；kChoice/kAction 循环选项
    bool Confirm();         // 编辑态：持久化（volume 走 AudioControl）→回列表，true
    void Cancel();          // 编辑/信息态→列表（不持久化）

    // ===== 值与显示 =====
    std::string ValueText(size_t index) const;  // 列表行当前值（volume 活读 codec）
    std::string EditValueText() const;          // 编辑态候选值屏显（选项=label）
    const char* EditedKey() const;              // 编辑中 key；非编辑态 ""
    std::string EditedValue() const;            // 编辑态候选值串（动作分发用）
    int edit_int() const { return edit_int_; }          // 测试观测面
    size_t edit_option() const { return edit_option_; } // 测试观测面

    // ===== 控制面共用入口（MCP/串口与 UI 同一套校验，宿主可测） =====
    // 仅值类 key（kInt/kChoice）；动作/信息 key 返回 false + error 说明。
    // 数值越界自动截断（与 AudioControl 语义一致）；选项值大小写不敏感，
    // 持久化统一写规范值；timezone 额外接受预设外的 POSIX TZ 串——须通过
    // IsValidPosixTz 语法校验（工单 51），通过后原样存。
    bool SetValueFromString(const char* key, const char* value, std::string* error);
    // 当前值字符串（volume 活读）；未知/动作/信息 key 返回 ""。
    std::string GetValueAsString(const char* key) const;

private:
    int CurrentInt(const Entry& e) const;         // 活值（volume=codec，其余=NVS）
    std::string CurrentString(const Entry& e) const;
    int OptionIndexOf(const Entry& e, const std::string& value) const;  // -1=未命中
    void Persist(const Entry& e);                 // 按 kind 写回存储
    void UpdateWindow();

    SettingsStore* store_;
    AudioControl* audio_;
    State state_ = State::kList;
    int selected_ = 0;
    int window_start_ = 0;
    int visible_rows_ = 7;
    int edit_int_ = 0;
    size_t edit_option_ = 0;
};

}  // namespace rlcd_ui

#endif  // RLCD_UI_APPS_SETTINGS_MODEL_H
