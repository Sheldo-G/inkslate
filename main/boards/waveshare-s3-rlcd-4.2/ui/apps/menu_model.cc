// 主菜单纯逻辑模型实现（工单 05）。契约见 menu_model.h 头注释。
#include "ui/apps/menu_model.h"

#include <cstring>

namespace rlcd_ui {
namespace {

// 越界访问的安全返回值（At 用）
const MenuEntry kEmptyEntry{};

bool IsSlotId(const std::string& id) {
    for (size_t i = 0; i < MenuModel::kSlotCount; ++i) {
        if (id == MenuModel::kSlots[i].page_id) {
            return true;
        }
    }
    return false;
}

}  // namespace

// spec 主菜单顺序的 9 个 App 槽位（工单 05 占位清单；id 为后续工单注册契约：
// 43 home / 12 weather / 11 worldclock / 10 calendar / 15 music / 13 pomodoro /
// 16 recorder / 17 pics / 07 settings。工单 43：首槽位由 "chat AI对话" 更名
// "home 主页"——AI 对话页升格为主页仪表盘，对话能力内嵌主页中区）
const MenuModel::Slot MenuModel::kSlots[] = {
    {"home", "主页"},
    {"weather", "天气"},
    {"worldclock", "世界时钟"},
    {"calendar", "月历"},
    {"music", "音乐"},
    {"pomodoro", "番茄钟"},
    {"recorder", "录音机"},
    {"pics", "图片浏览"},
    {"settings", "设置"},
};

// 隐藏名单（工单 41/43）：不进主菜单条目的注册页——
// - dayview：月历的单日子视图（工单 41，入口 = 月历 KEY 长按/语音/串口）；
// - chat：旧 AI 对话页（工单 43 被主页升格替代；保留注册供框架测试与
//   `screen chat` 兼容入口，菜单首槽位由 home 占据）；
// - listdemo：列表删除节奏演示页（工单 43 决策：备忘 App 顶替其菜单位置；
//   保留注册，框架渲染测试仍用）。
// 保持 12 条：网格排布 4×3 单页不翻页（工单 35 视觉验收基线）。
const char* const kMenuHiddenIds[] = {"dayview", "listdemo"};  // 47 R3：chat 页拆除除名

bool MenuModel::IsMenuHidden(const std::string& page_id) {
    for (const char* id : kMenuHiddenIds) {
        if (page_id == id) {
            return true;
        }
    }
    return false;
}

MenuModel::MenuModel(PageRegistry* registry, SettingsStore* settings)
    : registry_(registry), settings_(settings) {}

void MenuModel::Reload() {
    entries_.clear();

    // 1. 固定槽位（spec 顺序）：注册表命中 → enabled，否则置灰占位
    for (size_t i = 0; i < kSlotCount; ++i) {
        MenuEntry entry;
        entry.page_id = kSlots[i].page_id;
        entry.title = kSlots[i].title;
        entry.enabled = registry_ != nullptr &&
                        registry_->Find(kSlots[i].page_id) != nullptr;
        entries_.push_back(entry);
    }

    // 2. 追加注册表中非槽位、非菜单自身的页面（注册序；隐藏名单页除外，工单 41）
    if (registry_ != nullptr) {
        for (size_t i = 0; i < registry_->Count(); ++i) {
            Page* page = registry_->At(i);
            if (page == nullptr) continue;
            const std::string id = page->Id();
            if (id == kMenuPageId || IsSlotId(id) || IsMenuHidden(id)) continue;
            MenuEntry entry;
            entry.page_id = id;
            entry.title = page->Title() != nullptr ? page->Title() : id;
            entry.enabled = true;
            entries_.push_back(entry);
        }
    }

    // 选中位保留；条目变少时截断到末项
    if (entries_.empty()) {
        selected_ = 0;
    } else if (selected_ >= static_cast<int>(entries_.size())) {
        selected_ = static_cast<int>(entries_.size()) - 1;
    } else if (selected_ < 0) {
        selected_ = 0;
    }
}

const MenuEntry& MenuModel::At(size_t index) const {
    return index < entries_.size() ? entries_[index] : kEmptyEntry;
}

void MenuModel::Next() {
    if (entries_.empty()) return;
    selected_ = (selected_ + 1) % static_cast<int>(entries_.size());
}

void MenuModel::Prev() {
    if (entries_.empty()) return;
    const int n = static_cast<int>(entries_.size());
    selected_ = (selected_ + n - 1) % n;
}

void MenuModel::SetSelected(int index) {
    if (entries_.empty()) {
        selected_ = 0;
        return;
    }
    const int n = static_cast<int>(entries_.size());
    if (index < 0) index = 0;
    if (index >= n) index = n - 1;
    selected_ = index;
}

bool MenuModel::SelectedEnabled() const {
    return selected_ >= 0 && selected_ < static_cast<int>(entries_.size()) &&
           entries_[selected_].enabled;
}

const char* MenuModel::SelectedPageId() const {
    return SelectedEnabled() ? entries_[selected_].page_id.c_str() : "";
}

void MenuModel::LoadLayout() {
    if (settings_ == nullptr) {
        layout_ = MenuLayout::kSlide;
        return;
    }
    layout_ = ParseLayout(settings_->GetString(kSettingsNs, kLayoutKey, "slide"));
}

bool MenuModel::SetLayout(MenuLayout layout) {
    layout_ = layout;  // 内存态无条件切换（无 store 时视觉仍生效）
    if (settings_ == nullptr) {
        return false;
    }
    settings_->SetString(kSettingsNs, kLayoutKey, LayoutName(layout));
    return true;
}

MenuLayout MenuModel::ParseLayout(const std::string& value) {
    return value == "grid" ? MenuLayout::kGrid : MenuLayout::kSlide;
}

const char* MenuModel::LayoutName(MenuLayout layout) {
    return layout == MenuLayout::kGrid ? "grid" : "slide";
}

}  // namespace rlcd_ui
