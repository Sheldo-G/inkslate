// 番茄钟页纯逻辑视图模型（工单 13）。
//
// 文案与迁移前实现保持一致（独立事实来源见 ui/tests/test_framework.cc 第 10 节）：
// - 倒计时格式 = PomodoroManager::getRemainingTimeStr 的 "%02d:%02d"；
// - 进度千分比 = 旧 data_update_task.cc 番茄钟轮询的 ((total-remaining)*1000)/total；
// - 运行/暂停态卡片文案 = 旧 data_update_task.cc 的番茄钟覆盖文案（逐字保留）。
#include "ui/apps/pomodoro_model.h"

#include <cstdio>

namespace rlcd_ui {

constexpr int PomodoroModel::kMinutesPresets[];
constexpr uint32_t PomodoroModel::kFinishedBannerMs;

std::string PomodoroModel::FormatCountdown(int seconds) {
    if (seconds < 0) {
        seconds = 0;
    }
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%02d:%02d", seconds / 60, seconds % 60);
    return std::string(buf);
}

int PomodoroModel::ProgressPermille(int remaining_seconds, int total_seconds) {
    if (total_seconds <= 0) {
        return 0;  // 与旧轮询一致：total>0 才计算
    }
    if (remaining_seconds > total_seconds) {
        return 0;
    }
    if (remaining_seconds < 0) {
        return 1000;
    }
    return ((total_seconds - remaining_seconds) * 1000) / total_seconds;
}

int PomodoroModel::NextPresetMinutes(int current_minutes) {
    for (size_t i = 0; i < kMinutesPresetCount; ++i) {
        if (kMinutesPresets[i] > current_minutes) {
            return kMinutesPresets[i];
        }
    }
    return kMinutesPresets[0];  // 超过最大档（或恰为最大档）回绕首档
}

int PomodoroModel::ClampMinutes(int minutes) {
    if (minutes < 1) return 1;
    if (minutes > 120) return 120;
    return minutes;
}

const char* PomodoroModel::StateText(PomodoroState state) {
    switch (state) {
        case PomodoroState::kCounting: return "专注中";
        case PomodoroState::kPaused:   return "已暂停";
        case PomodoroState::kIdle:
        default:                       return "番茄钟 · 准备就绪";
    }
}

const char* PomodoroModel::CardEmotion(PomodoroState state, bool chat_active) {
    switch (state) {
        case PomodoroState::kCounting: return "专注";
        case PomodoroState::kPaused:   return "暂停";
        case PomodoroState::kIdle:
        default:                       return chat_active ? "对话" : "待命";
    }
}

std::string PomodoroModel::CardStatus(const PomodoroSnapshot& snap, bool noise_available,
                                      bool chat_active) {
    switch (snap.state) {
        case PomodoroState::kCounting:
            if (!snap.white_noise_enabled) return "专注进行中（白噪音已关）";
            return noise_available ? "白噪音播放中，专注进行中"   // 旧覆盖文案
                                   : "专注进行中（白噪音不可用）";  // 降级提示
        case PomodoroState::kPaused:
            return "已暂停，说「继续番茄钟」可恢复";  // 旧覆盖文案
        case PomodoroState::kIdle:
        default:
            if (chat_active) return "AI 对话中…";
            return "说「开始番茄钟」启动，或长按KEY";  // 47 R2 B4 审视：修剪孤行换行
    }
}

std::string PomodoroModel::InfoText(const PomodoroSnapshot& snap, bool noise_available) {
    char buf[96];
    if (snap.state == PomodoroState::kIdle) {
        // 空闲态 = 待启动设定（页面把待选分钟/白噪音开关合成快照传入）
        if (!snap.white_noise_enabled) {
            std::snprintf(buf, sizeof(buf), "设定 %d 分钟 · 白噪音关", snap.minutes);
        } else if (!noise_available) {
            std::snprintf(buf, sizeof(buf), "设定 %d 分钟 · 白噪音不可用（无SD卡）", snap.minutes);
        } else {
            std::snprintf(buf, sizeof(buf), "设定 %d 分钟 · 白噪音开", snap.minutes);
        }
        return buf;
    }
    // 运行/暂停态 = 本轮设定
    if (!snap.white_noise_enabled) {
        std::snprintf(buf, sizeof(buf), "共 %d 分钟 · 白噪音已关", snap.minutes);
    } else if (!noise_available) {
        std::snprintf(buf, sizeof(buf), "共 %d 分钟 · 白噪音不可用", snap.minutes);
    } else {
        std::snprintf(buf, sizeof(buf), "共 %d 分钟 · 白噪音播放中", snap.minutes);
    }
    return buf;
}

const char* PomodoroModel::FinishedStateText() { return "时间到！专注完成"; }
const char* PomodoroModel::FinishedCardStatus() {
    return "本轮专注完成，休息一下吧";
}

}  // namespace rlcd_ui
