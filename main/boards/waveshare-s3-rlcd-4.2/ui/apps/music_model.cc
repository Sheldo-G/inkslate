// 音乐 App 双源纯逻辑（工单 15）：MusicEngine 播放状态机 + MusicModel 文案/格式化。
// 硬件无关、宿主可测（断言见 ui/tests/test_framework.cc "工单 15" 节）。
// 真机绑定 managers/music_player.cc + ui/host/device_services.cc；
// 模拟器绑定 sim/core/mock_services.cc——两端共用本文件同一状态机。
#include "ui/apps/music_model.h"

#include <cctype>
#include <cstdio>

namespace rlcd_ui {

// ==================== MusicEngine ====================

void MusicEngine::SetTracks(std::vector<std::string> tracks) {
    // 重扫同步：正在播放的曲目尽量按路径保持（SD 热插拔/串口 rescan 不打断播放）；
    // 找不到（文件被外部删除）→ 停止。选中位钳位到新列表。
    std::string playing_path;
    if (state_ != LocalMusicState::kStopped && playing_index_ >= 0 &&
        playing_index_ < static_cast<int>(tracks_.size())) {
        playing_path = tracks_[playing_index_];
    }
    const uint32_t position = position_ms_;
    const uint32_t duration = duration_ms_;
    const LocalMusicState state = state_;

    tracks_ = std::move(tracks);

    int new_index = -1;
    if (!playing_path.empty()) {
        for (size_t i = 0; i < tracks_.size(); ++i) {
            if (tracks_[i] == playing_path) {
                new_index = static_cast<int>(i);
                break;
            }
        }
    }
    if (new_index >= 0) {
        // 同一曲目续播：下标可能变化，但播放态/进度/代数不动（文件不用重开）
        playing_index_ = new_index;
        state_ = state;
        position_ms_ = position;
        duration_ms_ = duration;
    } else {
        if (state_ != LocalMusicState::kStopped) {
            ++generation_;  // 播放被打断：解码任务据此关闭旧文件
        }
        state_ = LocalMusicState::kStopped;
        playing_index_ = -1;
        position_ms_ = 0;
        duration_ms_ = 0;
    }
    if (selected_ >= static_cast<int>(tracks_.size())) {
        selected_ = tracks_.empty() ? 0 : static_cast<int>(tracks_.size()) - 1;
    }
}

bool MusicEngine::RemoveTrackAt(size_t index) {
    if (index >= tracks_.size()) {
        return false;
    }
    const int removed = static_cast<int>(index);
    if (state_ != LocalMusicState::kStopped && playing_index_ == removed) {
        // 删除正在播放的曲目：停止（换代 → 解码任务关文件后退出/待命）
        Stop();
    } else if (playing_index_ > removed) {
        --playing_index_;
    }
    tracks_.erase(tracks_.begin() + removed);
    if (selected_ > removed) {
        --selected_;
    }
    if (selected_ >= static_cast<int>(tracks_.size())) {
        selected_ = tracks_.empty() ? 0 : static_cast<int>(tracks_.size()) - 1;
    }
    return true;
}

void MusicEngine::MoveSelection(int delta) {
    if (tracks_.empty()) {
        return;
    }
    const int n = static_cast<int>(tracks_.size());
    selected_ = ((selected_ + delta) % n + n) % n;  // 双向环绕
}

void MusicEngine::SelectAt(int index) {
    if (index < 0 || index >= static_cast<int>(tracks_.size())) {
        return;
    }
    selected_ = index;
}

bool MusicEngine::PlayAt(int index) {
    if (index < 0 || index >= static_cast<int>(tracks_.size())) {
        return false;
    }
    state_ = LocalMusicState::kPlaying;
    playing_index_ = index;
    selected_ = index;
    position_ms_ = 0;
    duration_ms_ = 0;  // 时长由播放侧打开文件后 SetTrackDuration 重新测定
    ++generation_;
    return true;
}

void MusicEngine::TogglePause() {
    if (state_ == LocalMusicState::kPlaying) {
        state_ = LocalMusicState::kPaused;
    } else if (state_ == LocalMusicState::kPaused) {
        state_ = LocalMusicState::kPlaying;
    }
    // kStopped：无操作（播放入口是 PlayAt/NextManual）
}

void MusicEngine::Stop() {
    if (state_ != LocalMusicState::kStopped) {
        ++generation_;
    }
    state_ = LocalMusicState::kStopped;
    playing_index_ = -1;
    position_ms_ = 0;
    duration_ms_ = 0;
}

void MusicEngine::NextManual() {
    if (tracks_.empty()) {
        return;
    }
    if (state_ == LocalMusicState::kStopped) {
        PlayAt(selected_);  // 停止态：播放选中曲
        return;
    }
    const int next = MusicModel::ManualNextIndex(playing_index_, static_cast<int>(tracks_.size()));
    PlayAt(next);  // 保持播放态，换曲从头播（PlayAt 内部换代）
}

void MusicEngine::OnTrackEnded() {
    if (state_ != LocalMusicState::kPlaying || tracks_.empty()) {
        return;  // 暂停/停止态收到 EOF（竞态防御）：不决策
    }
    const int next =
        MusicModel::ResolveTrackEnd(mode_, playing_index_, static_cast<int>(tracks_.size()));
    if (next < 0) {
        Stop();
        return;
    }
    playing_index_ = next;
    selected_ = next;
    position_ms_ = 0;
    duration_ms_ = 0;
    ++generation_;  // 自动切曲：解码任务重开新文件
}

void MusicEngine::SetYielded(bool yielded) {
    yielded_ = yielded;
}

void MusicEngine::Tick(uint32_t delta_ms) {
    if (state_ == LocalMusicState::kPlaying && !yielded_) {
        position_ms_ += delta_ms;
    }
}

void MusicEngine::SetTrackDuration(uint32_t ms) {
    duration_ms_ = ms;
}

MusicPlayMode MusicEngine::CycleMode() {
    mode_ = MusicModel::NextMode(mode_);
    return mode_;
}

const std::string* MusicEngine::current_track() const {
    if (playing_index_ < 0 || playing_index_ >= static_cast<int>(tracks_.size())) {
        return nullptr;
    }
    return &tracks_[playing_index_];
}

LocalMusicSnapshot MusicEngine::GetSnapshot() const {
    LocalMusicSnapshot s;
    s.state = state_;
    s.mode = mode_;
    s.track_index = playing_index_;
    s.selected = selected_;
    s.track_count = tracks_.size();
    s.position_ms = position_ms_;
    s.duration_ms = duration_ms_;
    s.yielded = yielded_;
    const std::string* track = current_track();
    if (track != nullptr) {
        s.track_path = *track;
    }
    return s;
}

// ==================== MusicModel ====================

MusicPlayMode MusicModel::NextMode(MusicPlayMode mode) {
    switch (mode) {
        case MusicPlayMode::kOnce: return MusicPlayMode::kNext;
        case MusicPlayMode::kNext: return MusicPlayMode::kLoop;
        case MusicPlayMode::kLoop: return MusicPlayMode::kOnce;
    }
    return MusicPlayMode::kLoop;  // 非法值兜底（-Wswitch 已覆盖全部枚举，此为防御）
}

const char* MusicModel::ModeText(MusicPlayMode mode) {
    switch (mode) {
        case MusicPlayMode::kOnce: return "单曲";
        case MusicPlayMode::kNext: return "顺序";
        case MusicPlayMode::kLoop: return "循环";
    }
    return "循环";
}

const char* MusicModel::ModeKey(MusicPlayMode mode) {
    switch (mode) {
        case MusicPlayMode::kOnce: return "once";
        case MusicPlayMode::kNext: return "next";
        case MusicPlayMode::kLoop: return "loop";
    }
    return "loop";
}

bool MusicModel::ParseModeKey(const std::string& key, MusicPlayMode* out) {
    if (out == nullptr) {
        return false;
    }
    if (key == "once") { *out = MusicPlayMode::kOnce; return true; }
    if (key == "next") { *out = MusicPlayMode::kNext; return true; }
    if (key == "loop") { *out = MusicPlayMode::kLoop; return true; }
    return false;
}

int MusicModel::ResolveTrackEnd(MusicPlayMode mode, int index, int count) {
    if (count <= 0 || index < 0 || index >= count) {
        return -1;
    }
    switch (mode) {
        case MusicPlayMode::kOnce:
            return -1;  // 单曲：播完即停
        case MusicPlayMode::kNext:
            return (index + 1 < count) ? index + 1 : -1;  // 顺序：末尾停止
        case MusicPlayMode::kLoop:
            return (index + 1) % count;  // 循环：回绕
    }
    return -1;
}

int MusicModel::ManualNextIndex(int index, int count) {
    if (count <= 0) {
        return -1;
    }
    if (index < 0) {
        return 0;  // 停止态手动下一曲 → 从头
    }
    return (index + 1) % count;
}

void MusicModel::SplitLyric(const std::string& raw, std::string* prev,
                            std::string* cur, std::string* next) {
    // legacy CustomLcdDisplay::SetMusicLyric 同款拆分算法（行为零回归）：
    // "上一句\n当前句\n下一句"；仅一个 \n → prev+cur；无 \n（错误提示等）→ 只落 cur。
    std::string p, c, n;
    const size_t first_nl = raw.find('\n');
    if (first_nl != std::string::npos) {
        p = raw.substr(0, first_nl);
        const size_t second_nl = raw.find('\n', first_nl + 1);
        if (second_nl != std::string::npos) {
            c = raw.substr(first_nl + 1, second_nl - first_nl - 1);
            n = raw.substr(second_nl + 1);
        } else {
            c = raw.substr(first_nl + 1);
        }
    } else {
        c = raw;
    }
    if (prev != nullptr) *prev = std::move(p);
    if (cur != nullptr) *cur = std::move(c);
    if (next != nullptr) *next = std::move(n);
}

std::string MusicModel::FormatPosition(uint32_t position_ms, uint32_t duration_ms) {
    // legacy SetMusicProgress 同款语义：duration<=1 视为"无总时长"（推流无歌词时
    // application.cc 传 (0,1)），只显示已播时长。
    char buf[32];
    if (duration_ms > 1) {
        if (position_ms > duration_ms) {
            position_ms = duration_ms;
        }
        std::snprintf(buf, sizeof(buf), "%02lu:%02lu / %02lu:%02lu",
                      static_cast<unsigned long>(position_ms / 60000),
                      static_cast<unsigned long>((position_ms / 1000) % 60),
                      static_cast<unsigned long>(duration_ms / 60000),
                      static_cast<unsigned long>((duration_ms / 1000) % 60));
    } else {
        std::snprintf(buf, sizeof(buf), "%02lu:%02lu",
                      static_cast<unsigned long>(position_ms / 60000),
                      static_cast<unsigned long>((position_ms / 1000) % 60));
    }
    return buf;
}

int MusicModel::ProgressPermille(uint32_t position_ms, uint32_t duration_ms) {
    if (duration_ms <= 1) {
        return 0;  // 无总时长：进度条不动（legacy 同款）
    }
    if (position_ms >= duration_ms) {
        return 1000;
    }
    return static_cast<int>(static_cast<uint64_t>(position_ms) * 1000 / duration_ms);
}

std::string MusicModel::DisplayName(const std::string& path) {
    size_t begin = path.find_last_of('/');
    begin = (begin == std::string::npos) ? 0 : begin + 1;
#if defined(_WIN32)
    // 宿主测试可能喂 Windows 风格路径；设备侧只有 '/'
    const size_t back = path.find_last_of('\\');
    if (back != std::string::npos && back + 1 > begin) {
        begin = back + 1;
    }
#endif
    std::string name = path.substr(begin);
    const size_t dot = name.find_last_of('.');
    if (dot != std::string::npos && dot > 0) {
        std::string ext = name.substr(dot + 1);
        for (char& c : ext) {
            c = static_cast<char>(::tolower(static_cast<unsigned char>(c)));
        }
        if (ext == "mp3" || ext == "wav") {
            name = name.substr(0, dot);
        }
    }
    return name;
}

const char* MusicModel::StateText(const LocalMusicSnapshot& snap) {
    switch (snap.state) {
        case LocalMusicState::kPlaying:
            return snap.yielded ? "会话中 · 自动暂停" : "播放中";
        case LocalMusicState::kPaused:
            return "已暂停";
        case LocalMusicState::kStopped:
            return "已停止";
    }
    return "已停止";
}

const char* MusicModel::EmptyTitle(bool sd_ready) {
    return sd_ready ? "music 目录暂无歌曲" : "未插入 SD 卡";
}

const char* MusicModel::EmptyHintLine1(bool sd_ready) {
    return sd_ready ? "拷贝 mp3/wav 到 SD 卡 /sdcard/music 目录"
                    : "插入 SD 卡后可播放 /sdcard/music 的歌曲";
}

const char* MusicModel::EmptyHintLine2() {
    return "也可以对 AI 说\"放首歌\"在线收听（无需 SD 卡）";
}

}  // namespace rlcd_ui
