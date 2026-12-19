#include "ui/framework/page_registry.h"

#include <cstring>

namespace rlcd_ui {

bool PageRegistry::Register(Page* page) {
    if (page == nullptr || page->Id() == nullptr || page->Id()[0] == '\0') {
        return false;
    }
    if (Find(page->Id()) != nullptr) {
        return false;  // id 重复：先到先得，拒绝覆盖
    }
    pages_.push_back(page);
    return true;
}

Page* PageRegistry::Find(const char* page_id) const {
    if (page_id == nullptr || page_id[0] == '\0') {
        return nullptr;
    }
    for (Page* page : pages_) {
        if (std::strcmp(page->Id(), page_id) == 0) {
            return page;
        }
    }
    return nullptr;
}

Page* PageRegistry::At(size_t index) const {
    return index < pages_.size() ? pages_[index] : nullptr;
}

}  // namespace rlcd_ui
