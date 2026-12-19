// 控制面内部共享上下文实现（工单 34 域拆分，代码自 control_plane.cc 原样搬移）。
#include "ui/host/control/control_context.h"

#include <cctype>

#include "ui/framework/page.h"
#include "ui/framework/page_registry.h"
#include "ui/framework/ui_router.h"

namespace rlcd_ui {
namespace host {
namespace control {
namespace {

CustomLcdDisplay* g_display = nullptr;
UiRouter* g_router = nullptr;
PageRegistry* g_registry = nullptr;

}  // namespace

void SetContext(CustomLcdDisplay* display, UiRouter* router, PageRegistry* registry) {
    g_display = display;
    g_router = router;
    g_registry = registry;
}

CustomLcdDisplay* Display() {
    return g_display;
}

UiRouter* Router() {
    return g_router;
}

PageRegistry* Registry() {
    return g_registry;
}

std::string TrimLower(const std::string& s) {
    size_t begin = 0;
    size_t end = s.size();
    while (begin < end && std::isspace(static_cast<unsigned char>(s[begin]))) ++begin;
    while (end > begin && std::isspace(static_cast<unsigned char>(s[end - 1]))) --end;
    std::string out = s.substr(begin, end - begin);
    for (char& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

std::string RawArgOf(const char* line) {
    const std::string raw = (line != nullptr) ? line : "";
    size_t begin = 0;
    size_t end = raw.size();
    while (begin < end && std::isspace(static_cast<unsigned char>(raw[begin]))) ++begin;
    while (end > begin && std::isspace(static_cast<unsigned char>(raw[end - 1]))) --end;
    const std::string body = raw.substr(begin, end - begin);
    const size_t space = body.find(' ');
    return (space == std::string::npos) ? "" : body.substr(space + 1);
}

std::string TrimArg(const std::string& s) {
    size_t b = 0;
    size_t e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return s.substr(b, e - b);
}

std::string PageIdList() {
    std::string ids;
    if (g_registry == nullptr) {
        return ids;
    }
    for (size_t i = 0; i < g_registry->Count(); ++i) {
        Page* page = g_registry->At(i);
        if (page == nullptr) continue;
        if (!ids.empty()) ids += ", ";
        ids += page->Id();
    }
    return ids;
}

}  // namespace control
}  // namespace host
}  // namespace rlcd_ui
