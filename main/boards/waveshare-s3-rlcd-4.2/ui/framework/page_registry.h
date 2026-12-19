#ifndef RLCD_UI_FRAMEWORK_PAGE_REGISTRY_H
#define RLCD_UI_FRAMEWORK_PAGE_REGISTRY_H

#include <cstddef>
#include <vector>

#include "ui/framework/page.h"

namespace rlcd_ui {

// 页面注册表：持有全部已注册 App（非拥有指针；页面实例由宿主壳静态持有）。
// 注册顺序 = 主菜单展示顺序（工单 06 使用）。
// 线程约定：注册在启动期单线程完成；运行期只读，任意线程可查。
class PageRegistry {
public:
    // 失败返回 false 且不改变注册表：page 为空 / id 为空 / id 重复。
    bool Register(Page* page);
    // 按 id 精确查找；未找到返回 nullptr。
    Page* Find(const char* page_id) const;
    size_t Count() const { return pages_.size(); }
    // 按注册顺序访问；越界返回 nullptr。
    Page* At(size_t index) const;

private:
    std::vector<Page*> pages_;
};

}  // namespace rlcd_ui

#endif  // RLCD_UI_FRAMEWORK_PAGE_REGISTRY_H
