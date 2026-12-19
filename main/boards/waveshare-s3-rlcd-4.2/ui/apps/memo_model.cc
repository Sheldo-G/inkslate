// 备忘（轻量待办）纯逻辑实现（工单 43）。契约见 memo_model.h 头注释。
#include "ui/apps/memo_model.h"

namespace rlcd_ui {
namespace {

// budget 内最长前缀：截点回退到 UTF-8 字符边界（跳过 0b10xxxxxx 续字节，
// chat_model.cc 同款纪律——截断永不切半字）
std::string Utf8Head(const std::string& text, size_t budget_bytes) {
    if (text.size() <= budget_bytes) {
        return text;
    }
    size_t cut = budget_bytes;
    while (cut > 0 && (static_cast<unsigned char>(text[cut]) & 0xC0) == 0x80) {
        --cut;
    }
    return text.substr(0, cut);
}

}  // namespace

bool MemoModel::ValidateContent(const char* content) {
    if (content == nullptr) {
        return false;
    }
    const std::string trimmed = TrimContent(content);
    return !trimmed.empty() && trimmed.size() <= kMaxContentBytes;
}

bool MemoModel::CanAdd(const std::vector<MemoItem>& items, const char* content) {
    return items.size() < kMaxItems && ValidateContent(content);
}

std::vector<size_t> MemoModel::UndoneIndices(const std::vector<MemoItem>& items) {
    std::vector<size_t> out;
    for (size_t i = 0; i < items.size(); ++i) {
        if (!items[i].done) {
            out.push_back(i);
        }
    }
    return out;
}

std::vector<size_t> MemoModel::HomeDisplayIndices(const std::vector<MemoItem>& items,
                                                   size_t max_rows) {
    std::vector<size_t> undone = UndoneIndices(items);
    if (undone.size() > max_rows) {
        undone.resize(max_rows);
    }
    return undone;
}

size_t MemoModel::HomeOverflowCount(const std::vector<MemoItem>& items, size_t max_rows) {
    const size_t undone = UndoneIndices(items).size();
    return undone > max_rows ? undone - max_rows : 0;
}

std::string MemoModel::FormatHomeLine(const MemoItem& item, size_t budget_bytes) {
    static const std::string kPrefix = "· ";  // 中点 + 空格（3 字节）
    if (budget_bytes <= kPrefix.size()) {
        return "";
    }
    return kPrefix + Utf8Head(item.content, budget_bytes - kPrefix.size());
}

std::string MemoModel::FormatAppLine(const MemoItem& item, size_t budget_bytes) {
    static const std::string kDone = "[x] ";
    static const std::string kOpen = "[ ] ";
    const std::string& prefix = item.done ? kDone : kOpen;
    if (budget_bytes <= prefix.size()) {
        return "";
    }
    return prefix + Utf8Head(item.content, budget_bytes - prefix.size());
}

std::string MemoModel::FormatListText(const std::vector<MemoItem>& items) {
    if (items.empty()) {
        return "暂无备忘";
    }
    std::string out;
    for (size_t i = 0; i < items.size(); ++i) {
        out += std::to_string(i + 1);
        out += ". ";
        out += items[i].done ? "[x] " : "[ ] ";
        out += items[i].content;
        out += "\n";
    }
    out += "（done/rm 的序号即以上 1 起始编号）";
    return out;
}

std::string MemoModel::TrimContent(const std::string& raw) {
    size_t b = 0;
    size_t e = raw.size();
    while (b < e && (raw[b] == ' ' || raw[b] == '\t' || raw[b] == '\r' || raw[b] == '\n')) {
        ++b;
    }
    while (e > b && (raw[e - 1] == ' ' || raw[e - 1] == '\t' || raw[e - 1] == '\r' ||
                     raw[e - 1] == '\n')) {
        --e;
    }
    return raw.substr(b, e - b);
}

}  // namespace rlcd_ui
