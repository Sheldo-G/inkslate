// 录音机域命令实现（工单 34 自 control_plane.cc 原样搬移：处理函数/回执文案/
// 日志格式串逐字节不变；仅全局指针改为 control_context 访问器）。
#include "ui/host/control/recorder_commands.h"

#include <cstdio>
#include <string>

#include "custom_lcd_display.h"  // NotifyUserActivity
#include "managers/recorder_manager.h"  // rec 串口命令（工单 16，与录音机页同源）
#include "ui/apps/recorder_model.h"  // StateText / FormatDuration / FormatSize
#include "ui/apps/recorder_page.h"   // RecorderPage::kPageId（rec start/play 导航决策）
#include "ui/framework/ui_router.h"
#include "ui/host/control/command_registry.h"
#include "ui/host/control/control_context.h"

#define TAG "ControlPlane"

namespace rlcd_ui {
namespace host {
namespace control {
namespace {

// 录音机命令（工单 16，真机验收入口）：与录音机页共用 RecorderManager 单例
//（旁路采集/WAV 落盘/守卫链同一实现，spec 用户故事 43 同源分发）。
// start/play 成功后自动跳录音机页（与 pomo start 的导航决策同款）。
// 下标语义：play/del 的 <n> 为 1 基序号（对应 rec list 输出行号）。
std::string HandleRecorder(const std::string& arg) {
    const size_t space = arg.find(' ');
    const std::string sub = arg.substr(0, space);
    const std::string rest = (space == std::string::npos) ? "" : arg.substr(space + 1);

    auto& rec = RecorderManager::getInstance();

    if (sub == "start") {
        std::string message;
        const bool ok = rec.startRecording(&message);
        if (ok) {
            if (Display() != nullptr) {
                Display()->NotifyUserActivity();
            }
            if (Router() != nullptr) {
                Router()->NavigateTo(rlcd_ui::RecorderPage::kPageId);  // 自动跳页
            }
        }
        return message.empty() ? (ok ? "录音已开始" : "录音启动失败") : message;
    }
    if (sub == "stop") {
        if (rec.getState() == RecorderManager::IDLE) {
            return "当前没有在录音";
        }
        rec.stopRecording();
        return rec.getLastMessage();  // "已保存 rec_NNNN.wav（MM:SS）" / 错误文案
    }
    if (sub == "list") {
        const auto entries = rec.listRecordings();
        if (entries.empty()) {
            return rec.isSdAvailable() ? "暂无录音（/sdcard/record 为空）" : "无 SD 卡";
        }
        std::string out = "录音列表（" + std::to_string(entries.size()) + " 条）:";
        size_t idx = 0;
        for (const auto& e : entries) {
            ++idx;
            out += "\n  " + std::to_string(idx) + ". " + e.name + "  " +
                   rlcd_ui::RecorderModel::FormatDuration(e.duration_seconds) + "  " +
                   rlcd_ui::RecorderModel::FormatSize(e.size_bytes);
        }
        return out;
    }
    if (sub == "play") {
        int n = 0;
        if (std::sscanf(rest.c_str(), "%d", &n) != 1 || n < 1) {
            return "用法: rec play <序号>（见 rec list）";
        }
        std::string message;
        const bool ok = rec.playRecording(static_cast<size_t>(n - 1), &message);
        if (ok) {
            if (Display() != nullptr) {
                Display()->NotifyUserActivity();
            }
            if (Router() != nullptr) {
                Router()->NavigateTo(rlcd_ui::RecorderPage::kPageId);
            }
        }
        return message;
    }
    if (sub == "stopplay") {
        if (rec.getState() != RecorderManager::PLAYING) {
            return "当前没有在播放";
        }
        rec.stopPlayback();
        return rec.getLastMessage();
    }
    if (sub == "del") {
        int n = 0;
        if (std::sscanf(rest.c_str(), "%d", &n) != 1 || n < 1) {
            return "用法: rec del <序号>（见 rec list）";
        }
        const bool ok = rec.deleteRecording(static_cast<size_t>(n - 1));
        return rec.getLastMessage() + (ok ? "" : "（失败）");
    }
    if (sub == "tap") {
        int secs = 5;
        if (!rest.empty() && std::sscanf(rest.c_str(), "%d", &secs) < 1) {
            return "用法: rec tap [秒1-60]（旁路自诊断，日志前缀 [RECTAP]）";
        }
        std::string message;
        rec.startDiagCapture(secs, &message);
        return message;
    }
    if (sub == "status" || sub.empty()) {
        const auto state = rec.getState();
        char buf[256];
        std::snprintf(buf, sizeof(buf),
                      "录音机：%s | SD %s | 已录 %s | 电平 %d | 播放#%d %s/%s | drop %uB | 消息: %s",
                      rlcd_ui::RecorderModel::StateText(
                          static_cast<rlcd_ui::RecorderState>(state)),
                      rec.isSdAvailable() ? "已挂载" : "无卡",
                      rlcd_ui::RecorderModel::FormatDuration(rec.getElapsedMs() / 1000).c_str(),
                      rec.getLevel(), rec.getPlayingIndex() + 1,
                      rlcd_ui::RecorderModel::FormatDuration(rec.getPlaybackPosMs() / 1000)
                          .c_str(),
                      rlcd_ui::RecorderModel::FormatDuration(rec.getPlaybackTotalMs() / 1000)
                          .c_str(),
                      static_cast<unsigned>(rec.getDropBytes()),
                      rec.getLastMessage().c_str());
        return buf;
    }
    return "用法: rec [status|start|stop|list|play <序号>|stopplay|del <序号>|tap [秒]]";
}

// help 片段（与拆分前 HelpText 对应段逐字节一致）
const char* RecorderHelpFragment() {
    return " | rec [status|start|stop|list|play <序号>|stopplay|del <序号>|tap [秒]]"
           "（录音机；tap=旁路自诊断，工单 16）";
}

}  // namespace

void RegisterRecorderCommands() {
    RegisterCommand("rec", HandleRecorder, false);
    RegisterCommand("recorder", HandleRecorder, false);
    RegisterHelpFragment(RecorderHelpFragment());
}

}  // namespace control
}  // namespace host
}  // namespace rlcd_ui
