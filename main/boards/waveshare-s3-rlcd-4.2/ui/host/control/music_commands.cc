// 音乐域命令实现（工单 34 自 control_plane.cc 原样搬移：处理函数/回执文案/
// 日志格式串逐字节不变；仅全局指针改为 control_context 访问器）。
#include "ui/host/control/music_commands.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "application.h"  // PlayMusicFromUrl / StopMusicPlayback（AI 推流串口触发）
#include "custom_lcd_display.h"  // NotifyUserActivity
#include "ui/apps/music_model.h"  // 工单 15：MusicModel（文案/模式）+ MusicSource/Feed 接口
#include "ui/apps/music_page.h"   // 工单 15：MusicPage::kPageId（music play/stream 导航）
#include "ui/framework/ui_router.h"
#include "ui/host/control/command_registry.h"
#include "ui/host/control/control_context.h"
#include "ui/host/device_services.h"  // DeviceMusic / DeviceMusicFeed

#define TAG "ControlPlane"

namespace rlcd_ui {
namespace host {
namespace control {
namespace {

// 音乐命令（工单 15，真机验收入口）：本地 SD 播放控制 + AI 推流触发。
// - 本地控制走 DeviceMusic()（→ MusicPlayer，与页面/删除节奏同一 MusicEngine）；
// - `music stream` = AI 推流的串口等价触发（application.cc PlayMusicFromUrl，
//   与语音"放首歌"同一链路），真机验收主力（无需 SD 卡）；
// - 导航决策与页面一致：play/stream 自动跳音乐页（对位 pomodoro start 语义）。
// 返回文案供串口回执，spec 用户故事 43"语音/串口/按键同一分发"。
std::string HandleMusicLocal(const std::string& sub, const std::string& rest) {
    auto* music = rlcd_ui::host::DeviceMusic();
    if (music == nullptr) {
        return "音乐服务未就绪";
    }
    if (sub == "scan") {
        if (!music->SdReady()) {
            return "SD 卡未挂载：本地音乐不可用（插卡后 music scan；AI 推流 music stream 无需 SD 卡）";
        }
        auto tracks = music->ListTracks();
        std::string out = "已扫描 /sdcard/music：共 " + std::to_string(tracks.size()) + " 首";
        for (size_t i = 0; i < tracks.size() && i < 20; ++i) {
            out += "\n  " + std::to_string(i) + ". " + rlcd_ui::MusicModel::DisplayName(tracks[i]);
        }
        return out;
    }
    if (sub == "play") {
        int index = 0;
        if (!rest.empty()) {
            index = std::atoi(rest.c_str());
        }
        if (!music->SdReady()) {
            return "SD 卡未挂载，无法本地播放（AI 推流用 music stream <url>）";
        }
        music->ListTracks();  // 播放前重扫（与页面 OnEnter 同语义）
        const auto snap0 = music->GetSnapshot();
        if (index < 0 || static_cast<size_t>(index) >= snap0.track_count) {
            return "曲目序号无效（music scan 查看列表，0 起始）";
        }
        music->PlayAt(static_cast<size_t>(index));
        if (Display() != nullptr) Display()->NotifyUserActivity();
        if (Router() != nullptr) Router()->NavigateTo(rlcd_ui::MusicPage::kPageId);
        return "本地播放：第 " + std::to_string(index) + " 首";
    }
    if (sub == "pause") {
        music->TogglePause();
        return music->GetSnapshot().state == rlcd_ui::LocalMusicState::kPaused ? "已暂停" : "已恢复";
    }
    if (sub == "next") {
        music->Next();
        return "已切下一曲";
    }
    if (sub == "stop") {
        music->Stop();
        if (Router() != nullptr &&
            std::string(Router()->GetCurrentPageId()) == rlcd_ui::MusicPage::kPageId) {
            // 与页面仲裁一致：本地停播后音乐页回落列表视图（这里不强制退页，
            // 交给页面 ArbitrateViews；仅刷新用户活动）
        }
        return "本地播放已停止";
    }
    if (sub == "mode") {
        if (rest.empty()) {
            return std::string("当前播放模式: ") + rlcd_ui::MusicModel::ModeText(music->GetMode()) +
                   "（music mode once|next|loop 切换）";
        }
        rlcd_ui::MusicPlayMode mode;
        if (!rlcd_ui::MusicModel::ParseModeKey(rest, &mode)) {
            return "未知模式：'" + rest + "'。用法: music mode once|next|loop";
        }
        music->SetMode(mode);
        // 持久化（与页面 KEY 双击同一 NVS 契约 ns=music key=mode）
        rlcd_ui::host::DeviceSettings()->SetString(
            rlcd_ui::MusicModel::kSettingsNs, rlcd_ui::MusicModel::kModeKey,
            rlcd_ui::MusicModel::ModeKey(mode));
        return std::string("播放模式已切换: ") + rlcd_ui::MusicModel::ModeText(mode);
    }
    if (sub == "status") {
        const auto snap = music->GetSnapshot();
        const std::string track = snap.track_path.empty()
                                      ? std::string("(无)")
                                      : rlcd_ui::MusicModel::DisplayName(snap.track_path);
        char buf[320];
        std::snprintf(buf, sizeof(buf),
                      "本地: %s | 模式:%s | 曲目 %d/%u | %s | 让路:%s | SD:%s",
                      rlcd_ui::MusicModel::StateText(snap),
                      rlcd_ui::MusicModel::ModeText(snap.mode),
                      snap.track_index + 1, static_cast<unsigned>(snap.track_count),
                      track.c_str(),
                      snap.yielded ? "是" : "否",
                      music->SdReady() ? "已挂载" : "未挂载");
        std::string out = buf;
        const auto stream = rlcd_ui::host::DeviceMusicFeed()->GetStream();
        out += stream.active
                   ? "\n推流: 播放中 " + stream.title + " - " + stream.artist
                   : "\n推流: 空闲（music stream <url> [title] [artist] [lyric_url] 触发）";
        return out;
    }
    return "用法: music scan|play [序号]|pause|next|stop|mode [once|next|loop]|status";
}

std::string HandleMusic(const std::string& raw_arg) {
    const size_t space = raw_arg.find(' ');
    const std::string sub =
        TrimLower(space == std::string::npos ? raw_arg : raw_arg.substr(0, space));
    const std::string rest = (space == std::string::npos) ? "" : raw_arg.substr(space + 1);

    // AI 推流（application.cc PlayMusicFromUrl 的串口等价触发，真机验收主力）
    if (sub == "stream") {
        // 解析：<url> [title] [artist] [lyric_url]（空格分隔；url 必填）
        std::vector<std::string> tokens;
        size_t start = 0;
        while (start < rest.size()) {
            size_t sp = rest.find(' ', start);
            if (sp == std::string::npos) sp = rest.size();
            if (sp > start) tokens.push_back(rest.substr(start, sp - start));
            start = sp + 1;
        }
        if (tokens.empty()) {
            return "用法: music stream <url> [title] [artist] [lyric_url]（=语音\"放首歌\"）";
        }
        const std::string url = tokens[0];
        const std::string title = tokens.size() > 1 ? tokens[1] : "未知歌曲";
        const std::string artist = tokens.size() > 2 ? tokens[2] : "未知歌手";
        const std::string lyric_url = tokens.size() > 3 ? tokens[3] : "";
        if (Display() != nullptr) Display()->NotifyUserActivity();
        const bool ok =
            Application::GetInstance().PlayMusicFromUrl(url, title, artist, "", lyric_url);
        return ok ? "AI 推流已启动（自动切音乐页歌词视图）: " + title
                  : "AI 推流启动失败（防重播/URL 无效/任务创建失败）";
    }
    if (sub == "streamstop") {
        // 工单 65：有界等待（5s）——弱网下推流收尾可被组件 3.6.3 EspSsl 阻塞
        // recv 挂起（第三轮真机复测实证：streamstop 无界等待挂死 ControlPlane，
        // 后续命令全丢）。停止标志已置位，任务迟到收尾自清理；超时返回异步
        // 形态应答（停止请求语义不变，调用线程存活）。根治属 3.8.x 升级票。
        if (Application::GetInstance().StopMusicPlayback(true, 5000)) {
            return "AI 推流已停止";
        }
        return "停止指令已下发：网络慢，推流正在后台收尾（稍后自动完成）";
    }
    return HandleMusicLocal(sub, TrimLower(rest));
}

// help 片段（与拆分前 HelpText 对应段逐字节一致）
const char* MusicHelpFragment() {
    return " | music scan|play [序号]|pause|next|stop|mode [once|next|loop]|status"
           "（本地 SD 播放，工单 15）"
           " | music stream <url> [title] [artist] [lyric_url] | streamstop"
           "（AI 推流，=语音放歌，工单 15）";
}

}  // namespace

void RegisterMusicCommands() {
    RegisterCommand("music", HandleMusic, true);  // 工单 15：URL 保留原文
    RegisterHelpFragment(MusicHelpFragment());
}

}  // namespace control
}  // namespace host
}  // namespace rlcd_ui
