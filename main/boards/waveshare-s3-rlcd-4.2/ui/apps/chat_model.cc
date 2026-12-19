#include "ui/apps/chat_model.h"

namespace rlcd_ui {
namespace {

// 从 start 起向后找到第一个 UTF-8 字符边界（跳过 0b10xxxxxx 续字节）
size_t AlignToCharBoundary(const std::string& s, size_t start) {
    size_t i = start;
    while (i < s.size() && (static_cast<unsigned char>(s[i]) & 0xC0) == 0x80) {
        ++i;
    }
    return i;
}

// text 的最长尾部子串：字节数 ≤ max_bytes 且起点在字符边界上
std::string Utf8Tail(const std::string& text, size_t max_bytes) {
    if (text.size() <= max_bytes) {
        return text;
    }
    const size_t cut = AlignToCharBoundary(text, text.size() - max_bytes);
    return text.substr(cut);
}

}  // namespace

const char* ChatViewModel::StateText(ChatState state) {
    // 省略号用 ASCII "..."：48px 大字字体（alibaba_puhui_48）无 U+2026 字形，
    // 会渲染成豆腐块；ASCII 点与 legacy 状态文案（"聆听中..."）同款。
    switch (state) {
        case ChatState::kConnecting: return "连接中...";
        case ChatState::kListening:  return "聆听中...";
        case ChatState::kThinking:   return "思考中...";
        case ChatState::kSpeaking:   return "播报中...";
        case ChatState::kIdle:
        default:                     return "待机";
    }
}

const char* ChatViewModel::EmotionText(const char* emotion) {
    if (emotion == nullptr) {
        return "待命";
    }
    const std::string e = emotion;
    // 与 legacy CustomLcdDisplay::SetEmotion 的 21 种情绪 + 额外状态映射对齐
    if (e == "neutral")      return "待命";
    if (e == "happy")        return "开心";
    if (e == "laughing")     return "大笑";
    if (e == "funny")        return "搞笑";
    if (e == "sad")          return "难过";
    if (e == "angry")        return "生气";
    if (e == "crying")       return "哭泣";
    if (e == "loving")       return "喜爱";
    if (e == "embarrassed")  return "害羞";
    if (e == "surprised")    return "惊讶";
    if (e == "shocked")      return "震惊";
    if (e == "thinking")     return "思考";
    if (e == "winking")      return "眨眼";
    if (e == "cool")         return "耍酷";
    if (e == "relaxed")      return "放松";
    if (e == "delicious")    return "好吃";
    if (e == "kissy")        return "亲亲";
    if (e == "confident")    return "自信";
    if (e == "sleepy")       return "犯困";
    if (e == "silly")        return "调皮";
    if (e == "confused")     return "困惑";
    if (e == "fear")         return "害怕";
    if (e == "disgusted")    return "嫌弃";
    if (e == "microchip_ai") return "就绪";
    return "待命";  // 未知情绪也显示中文
}

const char* ChatViewModel::RolePrefix(const std::string& role) {
    if (role == "user") {
        return "我: ";
    }
    if (role == "assistant") {
        return "AI: ";
    }
    return "› ";  // system 及未知角色
}

std::string ChatViewModel::ComposeTranscript(const std::vector<ChatMessage>& messages,
                                             size_t budget_bytes) {
    if (messages.empty() || budget_bytes == 0) {
        return "";
    }

    // 保尾窗口：从"全量"开始，超预算就丢最旧一条，直到放得下
    for (size_t begin = 0; begin < messages.size(); ++begin) {
        std::string composed;
        for (size_t i = begin; i < messages.size(); ++i) {
            if (i > begin) {
                composed += "\n";
            }
            composed += RolePrefix(messages[i].role);
            composed += messages[i].text;
        }
        if (composed.size() <= budget_bytes) {
            return composed;
        }
    }

    // 仅剩最后一条仍超预算：头部截断（UTF-8 边界）+ "…" 提示被截
    const ChatMessage& last = messages.back();
    const std::string prefix = RolePrefix(last.role);
    static const std::string kEllipsis = "…";  // 3 字节
    constexpr size_t kMinCharBytes = 3;        // 常用 CJK 字符 3 字节（保守下界）
    if (budget_bytes >= prefix.size() + kEllipsis.size() + kMinCharBytes) {
        const size_t tail_budget = budget_bytes - prefix.size() - kEllipsis.size();
        return prefix + kEllipsis + Utf8Tail(last.text, tail_budget);
    }
    // 预算连"前缀+…+一个字符"都放不下：退化为纯尾部截取（无前缀，仍对齐边界）
    return Utf8Tail(last.text, budget_bytes);
}

}  // namespace rlcd_ui
