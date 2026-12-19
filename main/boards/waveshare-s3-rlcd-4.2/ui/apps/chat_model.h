#ifndef RLCD_UI_APPS_CHAT_MODEL_H
#define RLCD_UI_APPS_CHAT_MODEL_H

#include <cstddef>
#include <string>
#include <vector>

#include "ui/framework/services.h"

namespace rlcd_ui {

// 对话页纯逻辑视图模型（工单 06）。
//
// 职责：把 ChatFeed 的原始数据折算成"能直接上屏的文案"——
// - 状态/情绪 → 中文短语（与 legacy CustomLcdDisplay::SetEmotion 的映射对齐）；
// - 消息队列 → 转录文本（滚动窗口 + 截断策略，400×300 单色屏专项设计）：
//   保尾丢头（最新内容永远可见），单条超预算时头部截断加 "…"，
//   所有截断都落在 UTF-8 字符边界上（中文绝不切半个字）。
//
// 无 LVGL / 硬件依赖（纯标准库），宿主测试直接断言：
// ui/tests/test_framework.cc（接缝契约见该文件"9. ChatViewModel"段）。
class ChatViewModel {
public:
    // ChatState → 状态栏文案（"待机"/"连接中…"/"聆听中…"/"思考中…"/"播报中…"）
    static const char* StateText(ChatState state);

    // xiaozhi 情绪名 → 中文文案；未知/空情绪回退"待命"（不显示英文原文）
    static const char* EmotionText(const char* emotion);

    // 消息队列 → 转录文本：
    // - 每条一行，角色前缀 "我: " / "AI: " / "› "（system 及未知角色）；
    // - 总字节数超 budget_bytes 时从最旧一条开始整条丢弃（保尾窗口）；
    // - 仅剩最后一条仍超预算：截其头部、按 UTF-8 边界对齐并加 "…" 前缀；
    //   预算连前缀+"…"+一个完整字符都放不下时，退化为纯尾部截取（无前缀）；
    // - 空列表 / 预算 0 返回空串。
    static std::string ComposeTranscript(const std::vector<ChatMessage>& messages,
                                         size_t budget_bytes);

private:
    // 角色 → 行前缀（ComposeTranscript 内部使用；测试经组合结果断言）
    static const char* RolePrefix(const std::string& role);
};

}  // namespace rlcd_ui

#endif  // RLCD_UI_APPS_CHAT_MODEL_H
