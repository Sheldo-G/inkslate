#ifndef RLCD_UI_APPS_MENU_MODEL_H
#define RLCD_UI_APPS_MENU_MODEL_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "ui/framework/page_registry.h"
#include "ui/framework/services.h"

namespace rlcd_ui {

// 主菜单排布（工单 05）。持久化契约（ui/README §3 记录）：
// NVS ns="ui" key="menu_layout" value="slide"|"grid"（缺省 slide）。
enum class MenuLayout : uint8_t {
    kSlide = 0,  // 滑动排布：水平条目 + 弹簧缓动动画（默认）
    kGrid = 1,   // 网格排布：4×3 单元格分页
};

// 菜单条目。page_id 恒为槽位/页面的 id（未注册槽位也带 id，注册后自动点亮）；
// enabled=false 即"置灰占位"：可见、可选中，进入被拒（spec 工单 05 验收）。
struct MenuEntry {
    std::string page_id;
    std::string title;
    bool enabled = false;
};

// 主菜单纯逻辑模型（硬件无关，宿主可测；渲染在 apps/menu_page.cc）。
//
// 条目生成规则（注册表驱动，spec"页面注册表驱动主菜单"）：
// 1. 固定 9 个 App 槽位按 spec 主菜单顺序在前：AI对话/天气/世界时钟/月历/音乐/
//    番茄钟/录音机/图片浏览/设置；槽位 id 已注册 → enabled，未注册 → 置灰占位；
// 2. 注册表中不属于槽位、也不是菜单自身的页面按注册序追加在末尾（hello/listdemo
//    等调试页走此通道；工单 05 决策：追加展示而非隐藏，新 App 注册后自动出现）；
//    例外：IsMenuHidden 名单内的子视图页不追加（工单 41 决策：dayview 是月历的
//    单日视图，入口 = 月历 KEY 长按/语音/串口，不占菜单条目——保持 12 条、
//    网格排布 4×3 单页不翻页）；
// 3. Reload() 重建条目（运行期注册表只增不减，选中位保留、越界截断）。
//
// 导航语义（spec 终稿）：Next=BOOT 短按（下一项）、Prev=KEY 短按（上一项），
// 两端环绕（工单 05 决策：循环浏览，与 listdemo 一致）。
class MenuModel {
public:
    // SettingsStore 持久化契约（设备 NVS / 模拟器 Mock 同一 ns/key）
    static constexpr const char* kSettingsNs = "ui";           // <=15 字符（NVS 限制）
    static constexpr const char* kLayoutKey = "menu_layout";   // <=15 字符
    static constexpr const char* kMenuPageId = "menu";         // 菜单自身，不进条目

    // registry/settings 均可为 nullptr（条目为空 / 布局不持久化），调用安全。
    MenuModel(PageRegistry* registry, SettingsStore* settings);

    // 从注册表重建条目；选中位保留（越界截断到末项）。
    void Reload();

    size_t count() const { return entries_.size(); }
    // 越界返回静态空条目（安全，不崩溃）。
    const MenuEntry& At(size_t index) const;

    int selected() const { return selected_; }
    void Next();                  // 环绕 +1
    void Prev();                  // 环绕 -1
    void SetSelected(int index);  // 截断进 [0, count-1]

    // 置灰拦截：选中条目已注册才可进入；未注册/越界返回 false 与空串。
    bool SelectedEnabled() const;
    const char* SelectedPageId() const;  // 不可进入时为 ""

    // 布局：LoadLayout 从 SettingsStore 读（缺省滑动）；SetLayout 立即持久化。
    MenuLayout layout() const { return layout_; }
    void LoadLayout();
    // 返回 false = 无 store 持久化失败（内存态仍切换）。
    bool SetLayout(MenuLayout layout);

    static MenuLayout ParseLayout(const std::string& value);  // "grid"→网格，其余→滑动
    static const char* LayoutName(MenuLayout layout);         // "slide" / "grid"

    // spec 主菜单槽位表（id + 标题），测试与文档的事实来源。
    struct Slot {
        const char* page_id;
        const char* title;
    };
    static const Slot kSlots[];
    static constexpr size_t kSlotCount = 9;

    // 不进主菜单条目的注册页 id（工单 41 决策：子视图页经宿主页面/语音/串口
    // 进入，注册表可达但菜单不追加；名单硬编码，测试断言覆盖）。
    static bool IsMenuHidden(const std::string& page_id);

private:
    PageRegistry* registry_;
    SettingsStore* settings_;
    std::vector<MenuEntry> entries_;
    int selected_ = 0;
    MenuLayout layout_ = MenuLayout::kSlide;
};

}  // namespace rlcd_ui

#endif  // RLCD_UI_APPS_MENU_MODEL_H
