// 备忘域命令实现（工单 43）：MCP self.memo.* 与串口 memo 共用同一组处理函数。
//
// 校验/格式化全部走 MemoModel（与备忘 App/主页右列/设备存储/Web 配置页同一
// 契约实现，spec 用户故事 43）。存储 = DeviceMemo()（NvsMemoStore：ns "memo"）。
// 变更后 NotifyMemoChanged：主页经 PostTask 即时置脏（备忘 App 250ms 轮询
// 签名比较自动同步，无需失效通知；与 menuview/cal 同款投递模式）。
#include "ui/host/control/memo_commands.h"

#include <esp_log.h>

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "custom_lcd_display.h"  // NotifyUserActivity
#include "mcp_server.h"          // McpServer::AddTool / PropertyList
#include "ui/apps/home_page.h"
#include "ui/apps/memo_model.h"
#include "ui/framework/page.h"
#include "ui/framework/page_registry.h"
#include "ui/framework/ui_router.h"
#include "ui/host/control/command_registry.h"
#include "ui/host/control/control_context.h"
#include "ui/host/device_services.h"  // DeviceMemo

#define TAG "ControlPlane"

namespace rlcd_ui {
namespace host {
namespace control {
namespace {

// 备忘变更 → 主页右列即时失效（备忘 App 轮询自同步；Web 页无需通知）
void NotifyMemoChanged() {
    if (Display() != nullptr) {
        Display()->NotifyUserActivity();
    }
    if (Router() != nullptr && Registry() != nullptr) {
        rlcd_ui::Page* page = Registry()->Find(rlcd_ui::HomePage::kPageId);
        if (page != nullptr) {
            auto* home = static_cast<rlcd_ui::HomePage*>(page);
            Router()->PostTask([home] { home->InvalidateData(); });
        }
    }
}

std::string HandleMemoAdd(const std::string& raw_content) {
    const std::string content = rlcd_ui::MemoModel::TrimContent(raw_content);
    if (!rlcd_ui::MemoModel::ValidateContent(content.c_str())) {
        return std::string("内容无效：需非空且不超过 48 字节（约 16 个汉字）");
    }
    if (!rlcd_ui::host::DeviceMemo()->Add(content)) {
        return std::string("添加失败：备忘已满（最多 8 条），请先完成/删除一些（memo list 查看）");
    }
    NotifyMemoChanged();
    const size_t total = rlcd_ui::host::DeviceMemo()->List().size();
    return "已添加备忘：" + content + "（当前共 " + std::to_string(total) + " 条）";
}

std::string HandleMemoList() {
    return rlcd_ui::MemoModel::FormatListText(rlcd_ui::host::DeviceMemo()->List());
}

std::string HandleMemoDone(const std::string& arg) {
    const int idx = std::atoi(TrimLower(arg).c_str());
    if (idx < 1) {
        return "用法: memo done <序号>（1 起始；先 memo list 查看编号）";
    }
    const std::vector<rlcd_ui::MemoItem> items = rlcd_ui::host::DeviceMemo()->List();
    if (static_cast<size_t>(idx) > items.size()) {
        return "序号无效：当前共 " + std::to_string(items.size()) + " 条备忘（memo list 查看）";
    }
    const size_t index = static_cast<size_t>(idx - 1);
    if (items[index].done) {
        return "第 " + std::to_string(idx) + " 条已是完成状态: " + items[index].content;
    }
    if (!rlcd_ui::host::DeviceMemo()->SetDone(index, true)) {
        return "勾选失败，请重试";
    }
    NotifyMemoChanged();
    return "已完成备忘: " + items[index].content + "（备忘 App 内双击可撤销）";
}

std::string HandleMemoClear() {
    rlcd_ui::host::DeviceMemo()->Clear();
    NotifyMemoChanged();
    return "已清空全部备忘";
}

// 串口 `memo` 子命令分发（raw_arg 保留原始大小写：备忘内容不走 TrimLower）
std::string HandleMemo(const std::string& raw_arg) {
    const size_t space = raw_arg.find(' ');
    const std::string sub =
        TrimLower(space == std::string::npos ? raw_arg : raw_arg.substr(0, space));
    std::string rest = (space == std::string::npos) ? "" : raw_arg.substr(space + 1);
    rest = TrimArg(rest);

    if (sub.empty() || sub == "list" || sub == "ls") {
        return HandleMemoList();
    }
    if (sub == "clear") {
        return HandleMemoClear();
    }
    if (sub == "done" || sub == "check") {
        return HandleMemoDone(rest);
    }
    if (sub == "add") {
        if (rest.empty()) {
            return "用法: memo add <内容>（无日期待办；带日期时间的提醒用 cal add）";
        }
        return HandleMemoAdd(rest);
    }
    return "未知 memo 子命令：'" + sub +
           "'。用法: memo add <内容> | memo list | memo done <序号> | memo clear";
}

const char* MemoHelpFragment() {
    return " | memo add <内容> / memo list / memo done <序号> / memo clear"
           "（备忘待办；无日期无提醒，带时间的提醒用 cal）";
}

}  // namespace

void RegisterMemoCommands() {
    RegisterCommand("memo", HandleMemo, true);  // 备忘内容保留原始大小写
    RegisterHelpFragment(MemoHelpFragment());
}

void RegisterMemoMcpTools() {
    auto& mcp_server = McpServer::GetInstance();

    // ===== 备忘（工单 43）：无日期无提醒的纯待办清单（与日程职责分离） =====
    mcp_server.AddTool("self.memo.add",
        "Add a DATELESS todo/memo item to the device's memo list (shown on the home "
        "dashboard right column and the memo app; persisted in NVS, max 8 items).\n"
        "Use when user says: '记一下买牛奶', '帮我记个事', '加个待办', 'remember to buy "
        "milk'. NOTE the boundary with self.calendar.add: memos have NO date and NO "
        "reminder - if the user mentions a time/date or wants a reminder alert, use "
        "self.calendar.add instead.\n"
        "Args:\n"
        "  `content`: short text, <= 48 bytes (~16 Chinese chars).",
        PropertyList({
            Property("content", kPropertyTypeString),
        }),
        [](const PropertyList& properties) -> ReturnValue {
            std::string content;
            try { content = properties["content"].value<std::string>(); } catch (...) {
                content = "";
            }
            std::string result = HandleMemoAdd(content);
            // 工单 51（审计 P2 日志隐私）：正文/结果文本只记长度——串口日志留存
            // 不再保留备忘个人内容（result 含正文回显，一并遮蔽）
            ESP_LOGI(TAG, "MCP self.memo.add(len=%u) -> %u chars",
                     static_cast<unsigned>(content.size()),
                     static_cast<unsigned>(result.size()));
            return result;
        });

    mcp_server.AddTool("self.memo.list",
        "List all memo/todo items with 1-based indexes and [x]/[ ] done marks.\n"
        "Use when user asks: '我的备忘有什么', '待办列表', 'what is on my todo list'.",
        PropertyList(),
        [](const PropertyList&) -> ReturnValue {
            std::string result = HandleMemoList();
            ESP_LOGI(TAG, "MCP self.memo.list -> %zu chars", result.size());
            return result;
        });

    mcp_server.AddTool("self.memo.done",
        "Mark ONE memo item as done (checked off; the item stays in the list and "
        "disappears from the home dashboard right column). Call self.memo.list first "
        "to find the index.\n"
        "Use when user says: '第一条完成了', '买牛奶做完了勾掉', 'mark the first todo done'.\n"
        "Args:\n"
        "  `index`: 1-based position in the self.memo.list output (integer, 1..8).",
        PropertyList({
            Property("index", kPropertyTypeInteger, 1, 8),
        }),
        [](const PropertyList& properties) -> ReturnValue {
            int index = 0;
            try { index = properties["index"].value<int>(); } catch (...) { index = 0; }
            std::string result = HandleMemoDone(std::to_string(index));
            // 工单 51（审计 P2 日志隐私）：结果文本含条目正文回显，只记长度
            ESP_LOGI(TAG, "MCP self.memo.done(%d) -> %u chars", index,
                     static_cast<unsigned>(result.size()));
            return result;
        });

    mcp_server.AddTool("self.memo.clear",
        "Clear ALL memo items including done ones (cannot be undone).\n"
        "Use when user says: '清空备忘', '删掉所有待办', 'clear my todo list'.",
        PropertyList(),
        [](const PropertyList&) -> ReturnValue {
            std::string result = HandleMemoClear();
            ESP_LOGI(TAG, "MCP self.memo.clear -> %s", result.c_str());
            return result;
        });
}

}  // namespace control
}  // namespace host
}  // namespace rlcd_ui
