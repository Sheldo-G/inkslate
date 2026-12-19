#include "ui/framework/key_semantics.h"

namespace rlcd_ui {
namespace {

// 段拼装：非空才追加，双空格分隔（全仓提示行空格规则，ui/README §2.18）
void AppendSeg(std::string* out, const std::string& seg) {
    if (seg.empty()) {
        return;
    }
    if (!out->empty()) {
        *out += "  ";
    }
    *out += seg;
}

std::string HoldSeg(const char* key_name, const char* word) {
    if (word == nullptr || word[0] == '\0') {
        return std::string();
    }
    return std::string("Hold ") + key_name + " " + word;
}

std::string DblSeg(const char* key_name, const char* word) {
    if (word == nullptr || word[0] == '\0') {
        return std::string();
    }
    return std::string("2x ") + key_name + " " + word;
}

}  // namespace

std::string ComposeHintLine(const KeySemantics& s) {
    std::string out;
    AppendSeg(&out, s.lead != nullptr ? s.lead : "");
    AppendSeg(&out, HoldSeg("B", s.boot_long));
    AppendSeg(&out, HoldSeg("K", s.user_long));
    AppendSeg(&out, DblSeg("B", s.boot_double));
    AppendSeg(&out, DblSeg("K", s.user_double));
    AppendSeg(&out, s.tail != nullptr ? s.tail : "");
    return out;
}

const char* SemanticsWordFor(const KeySemantics& s, Key key, KeyAction action) {
    if (action == KeyAction::kLongPress) {
        return key == Key::kBoot ? s.boot_long : s.user_long;
    }
    if (action == KeyAction::kDoubleClick) {
        return key == Key::kBoot ? s.boot_double : s.user_double;
    }
    return nullptr;  // 短按/原始事件无文字牌
}

std::string PlateWordFor(const KeySemantics& s, Key key, KeyAction action) {
    const char* word = SemanticsWordFor(s, key, action);
    if (word == nullptr) {
        return std::string();
    }
    std::string out = word;
    for (char& c : out) {
        if (c >= 'a' && c <= 'z') {
            c = static_cast<char>(c - 'a' + 'A');  // ASCII 大写；UTF-8 多字节高位不受影响
        }
    }
    return out;
}

KeySemanticsBoard& KeySemanticsBoard::Instance() {
    static KeySemanticsBoard board;
    return board;
}

void KeySemanticsBoard::Publish(const char* page_id, const KeySemantics& sem) {
    if (page_id == nullptr || page_id[0] == '\0') {
        return;
    }
    for (size_t i = 0; i < count_; ++i) {
        if (entries_[i].page_id == page_id) {
            entries_[i].sem = sem;  // 覆盖同 id（视图切换/页面重建）
            return;
        }
    }
    if (count_ >= sizeof(entries_) / sizeof(entries_[0])) {
        return;  // 满员拒绝（页数上限 24，注册表规模远低于此；静默不崩）
    }
    entries_[count_].page_id = page_id;
    entries_[count_].sem = sem;
    ++count_;
}

bool KeySemanticsBoard::Get(const char* page_id, KeySemantics* out) const {
    if (page_id == nullptr || out == nullptr) {
        return false;
    }
    for (size_t i = 0; i < count_; ++i) {
        if (entries_[i].page_id == page_id) {
            *out = entries_[i].sem;
            return true;
        }
    }
    return false;
}

void KeySemanticsBoard::Clear(const char* page_id) {
    for (size_t i = 0; i < count_; ++i) {
        if (entries_[i].page_id == (page_id != nullptr ? page_id : "")) {
            entries_[i] = entries_[count_ - 1];
            entries_[count_ - 1] = Entry{};
            --count_;
            return;
        }
    }
}

void KeySemanticsBoard::ClearAll() {
    for (size_t i = 0; i < count_; ++i) {
        entries_[i] = Entry{};
    }
    count_ = 0;
}

}  // namespace rlcd_ui
