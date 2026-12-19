#ifndef RLCD_UI_FRAMEWORK_KEY_SEMANTICS_H
#define RLCD_UI_FRAMEWORK_KEY_SEMANTICS_H

#include <string>

#include "ui/framework/key_event.h"

namespace rlcd_ui {

// 按键语义标签（工单 54）：每页每视图一份 KeySemantics 声明 = 该视图键位语义的
// **单一事实源**。两个消费者同源派生，杜绝漂移（票面 Part 2）：
//   1. 底部 5×7 提示行 —— ComposeHintLine() 按固定段序拼装
//      （lead → Hold B → Hold K → 2x B → 2x K → tail，双空格分隔，全仓空格规则）；
//   2. 长按/双击文字牌 —— PlateWordFor() 取对应 word 大写（KeyFeedbackOverlay 消费）。
// 审计断言（test_framework §27 + sim render §22）：提示行文本 == ComposeHintLine(声明)，
// 文字牌词 == 声明 word 的大写形式——两处不可能各改一半。
//
// 纯数据 + 纯函数（无 LVGL/平台依赖，宿主可测）；页面声明 constexpr 常量即可
// （"页面零代码，除语义标签声明"，票面约束）。
struct KeySemantics {
    const char* lead = nullptr;         // 前导段（导航/上下文，页面手写）如 "B/K move"
    const char* boot_long = nullptr;    // BOOT 长按 word 如 "menu"（提示行 "Hold B menu"）
    const char* user_long = nullptr;    // KEY  长按 word 如 "enter"（提示行 "Hold K enter"）
    const char* boot_double = nullptr;  // BOOT 双击 word 如 "chat"（提示行 "2x B chat"）
    const char* user_double = nullptr;  // KEY  双击 word 如 "play"（提示行 "2x K play"）
    const char* tail = nullptr;         // 尾段（补充语境）如 "B cancel  4s auto"
};

// 提示行拼装（单一事实源消费者 1）：非空段按 lead / Hold B / Hold K / 2x B / 2x K /
// tail 顺序以双空格连接。word 原样小写嵌入（与既有全仓提示行文案风格一致）；
// 5×7 字体 adv 6px，400px 宽 ≤66 字符预算由各页声明自控（golden 断言见测试）。
std::string ComposeHintLine(const KeySemantics& s);

// 文字牌取词（单一事实源消费者 2）：长按/双击语义事件对应的 word；无声明返回 nullptr
//（= 该键该动作无反馈牌，如未绑定双击的页面）。仅 kLongPress/kDoubleClick 有词。
const char* SemanticsWordFor(const KeySemantics& s, Key key, KeyAction action);

// 文字牌显示词 = word 的 ASCII 大写形式（hookby 风格 NEXT/PREV；中文不会出现——
// 票面约束"单词无中文"，非 ASCII 字节原样透传不破坏 UTF-8）。
std::string PlateWordFor(const KeySemantics& s, Key key, KeyAction action);

// 语义标签公告板（进程级单例，纯数据 map）：页面在 Build/视图切换时 Publish
// 自己的 KeySemantics（经 PageChrome::SetKeySemantics 或直调）；KeyFeedbackOverlay
// 在长按/双击事件到达时按当前页 id Get 取词。值语义存储（无页面指针），
// 页面销毁后残留条目无害（同 id 重建即覆盖；模拟器壳 teardown 调 ClearAll）。
class KeySemanticsBoard {
public:
    static KeySemanticsBoard& Instance();

    void Publish(const char* page_id, const KeySemantics& sem);
    // 取页语义；未发布返回 false（out 不变）。page_id 空/未注册均安全。
    bool Get(const char* page_id, KeySemantics* out) const;
    bool Has(const char* page_id) const { KeySemantics tmp; return Get(page_id, &tmp); }
    size_t Size() const { return count_; }

    void Clear(const char* page_id);
    void ClearAll();

private:
    struct Entry {
        std::string page_id;
        KeySemantics sem;
    };
    // 页数 ≤16，线性表足够（无动态分配放大；Publish 覆盖同 id 条目）
    Entry entries_[24];
    size_t count_ = 0;
};

}  // namespace rlcd_ui

#endif  // RLCD_UI_FRAMEWORK_KEY_SEMANTICS_H
