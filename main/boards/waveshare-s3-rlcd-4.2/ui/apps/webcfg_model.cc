// Web 配置页纯逻辑实现（工单 08）。契约见 webcfg_model.h 头注释。
#include "ui/apps/webcfg_model.h"

#include <cstring>

#include "ui/apps/settings_model.h"  // 值类 key 分类的单一事实来源（同一校验路径）

namespace rlcd_ui {
namespace {

// 去首尾空白（不改动中间内容：SSID/Key 可能含内部空格）
std::string Trim(const std::string& s) {
    size_t begin = 0;
    size_t end = s.size();
    while (begin < end && (s[begin] == ' ' || s[begin] == '\t' || s[begin] == '\r' ||
                           s[begin] == '\n')) {
        ++begin;
    }
    while (end > begin && (s[end - 1] == ' ' || s[end - 1] == '\t' ||
                           s[end - 1] == '\r' || s[end - 1] == '\n')) {
        --end;
    }
    return s.substr(begin, end - begin);
}

// 文本类配置 key 契约表（工单 11/12 消费同名 ns/key；ui/README §2.12 记录）。
// 与工单 11 已落地实现一致：ns="ui"（设置默认命名空间）+ 点分 key。
// max_len：QWeather Key 通常 ~32 字符、Host ~40；城市名 UTF-8 中文 3 字节/字，
// 64 字节 ≈ 21 个汉字，足够且防呆。
// 注意（工单 12 修正）：NVS key 上限 15 字符（NVS_KEY_NAME_MAX_SIZE-1）。
// "weather.api_host"（16）超限——真机 nvs_set_str 返回 KEY_TOO_LONG，
// Settings::SetString 的 ESP_ERROR_CHECK 会 abort。故 Web/REST key 保持
// "weather.api_host"（配置页 HTML/REST 契约零改动），NVS 落盘 key 用
// "weather.apihost"（15）。消费方一律经 WebConfigModel::Get/SetTextValue
// 以 web_key 访问，物理 key 不外泄。
const WebConfigModel::TextKey kTextKeys[] = {
    {"weather.api_key", "ui", "weather.api_key", 64},
    {"weather.api_host", "ui", "weather.apihost", 128},
    {"weather.city", "ui", "weather.city", 64},
    {"clock.city1", "ui", "clock.city1", 64},
    {"clock.city2", "ui", "clock.city2", 64},
    {"clock.city3", "ui", "clock.city3", 64},
};

constexpr size_t kTextKeyCount = sizeof(kTextKeys) / sizeof(kTextKeys[0]);

}  // namespace

std::string WebConfigModel::BuildUrl(const std::string& ip, uint16_t port) {
    const std::string trimmed = Trim(ip);
    if (trimmed.empty()) {
        return "";
    }
    std::string url = "http://" + trimmed + "/";
    if (port != 80) {
        url = "http://" + trimmed + ":" + std::to_string(port) + "/";
    }
    return url;
}

bool WebConfigModel::Open(uint32_t now_ms) {
    running_ = true;
    last_request_ms_ = now_ms;
    request_count_ = 0;
    return true;
}

void WebConfigModel::NotifyRequest(uint32_t now_ms) {
    if (!running_) {
        return;
    }
    last_request_ms_ = now_ms;
    ++request_count_;
}

bool WebConfigModel::Tick(uint32_t now_ms) {
    if (!running_) {
        return false;
    }
    // 无符号减法：uint32 回绕时差值依旧正确（~49.7 天周期内至多误判一次）
    const uint32_t elapsed = now_ms - last_request_ms_;
    if (elapsed < kIdleTimeoutMs) {
        return false;
    }
    running_ = false;
    return true;
}

void WebConfigModel::Close() {
    running_ = false;
}

uint32_t WebConfigModel::IdleRemainingMs(uint32_t now_ms) const {
    if (!running_) {
        return 0;
    }
    const uint32_t elapsed = now_ms - last_request_ms_;
    return elapsed >= kIdleTimeoutMs ? 0 : kIdleTimeoutMs - elapsed;
}

// ---------- 配置项 → 命令分发的映射表 ----------

const WebConfigModel::TextKey* WebConfigModel::FindTextKey(const char* web_key) {
    if (web_key == nullptr || web_key[0] == '\0') {
        return nullptr;
    }
    for (size_t i = 0; i < kTextKeyCount; ++i) {
        if (std::strcmp(kTextKeys[i].web_key, web_key) == 0) {
            return &kTextKeys[i];
        }
    }
    return nullptr;
}

std::string WebConfigModel::TextKeysList() {
    std::string keys;
    for (size_t i = 0; i < kTextKeyCount; ++i) {
        if (!keys.empty()) {
            keys += ", ";
        }
        keys += kTextKeys[i].web_key;
    }
    return keys;
}

WebConfigModel::KeyKind WebConfigModel::ClassifyKey(const char* web_key) {
    if (web_key == nullptr || web_key[0] == '\0') {
        return KeyKind::kUnknown;
    }
    if (FindTextKey(web_key) != nullptr) {
        return KeyKind::kText;
    }
    if (std::strcmp(web_key, "wifi.ssid") == 0 || std::strcmp(web_key, "wifi.password") == 0) {
        return KeyKind::kWifi;
    }
    if (std::strncmp(web_key, "calendar.", 9) == 0) {
        const char* sub = web_key + 9;
        if (std::strcmp(sub, "list") == 0 || std::strcmp(sub, "add") == 0 ||
            std::strcmp(sub, "remove") == 0 || std::strcmp(sub, "clear") == 0) {
            return KeyKind::kCalendar;
        }
        return KeyKind::kUnknown;
    }
    if (std::strcmp(web_key, "system.reboot") == 0) {
        return KeyKind::kReboot;
    }
    // 值类设置 key：与设置页/MCP/串口同一张条目表（单一事实来源，防契约漂移）。
    // 动作/信息类 key（wifi/sdcard/sysinfo/version/textcfg）不走 Web 分发。
    const SettingsModel::Entry* entry = SettingsModel::FindEntry(web_key);
    if (entry != nullptr &&
        (entry->kind == SettingsModel::Kind::kInt || entry->kind == SettingsModel::Kind::kChoice)) {
        return KeyKind::kSettings;
    }
    return KeyKind::kUnknown;
}

bool WebConfigModel::SetTextValue(SettingsStore* store, const char* web_key,
                                  const std::string& value, std::string* error) {
    auto fail = [error](const std::string& msg) {
        if (error != nullptr) {
            *error = msg;
        }
        return false;
    };
    const TextKey* tk = FindTextKey(web_key);
    if (tk == nullptr) {
        return fail(std::string("未知文本配置项 '") + (web_key != nullptr ? web_key : "") +
                    "'。可用: " + TextKeysList());
    }
    if (store == nullptr) {
        return fail("设置存储不可用");
    }
    const std::string trimmed = Trim(value);
    if (trimmed.size() > tk->max_len) {
        return fail(std::string(tk->web_key) + " 超长（最大 " +
                    std::to_string(tk->max_len) + " 字节，收到 " +
                    std::to_string(trimmed.size()) + "）");
    }
    store->SetString(tk->ns, tk->nvs_key, trimmed);
    return true;
}

std::string WebConfigModel::GetTextValue(SettingsStore* store, const char* web_key) {
    const TextKey* tk = FindTextKey(web_key);
    if (tk == nullptr || store == nullptr) {
        return "";
    }
    return store->GetString(tk->ns, tk->nvs_key, "");
}

}  // namespace rlcd_ui
