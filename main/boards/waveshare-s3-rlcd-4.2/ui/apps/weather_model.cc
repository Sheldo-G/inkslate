// 天气模型实现（工单 12，工单 58 迁移 QWeather v1）：图标映射 / 降级状态机 /
// 文案格式化 / QWeather v1 解析（v7 遗留解析保留为 test-only 新旧并行验证参照）。
// 纯逻辑零硬件依赖（include 审计约束）；宿主断言测试见 ui/tests/test_framework.cc §17，
// 固定响应样例见 ui/tests/qweather_fixtures.h。
#include "ui/apps/weather_model.h"

#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace rlcd_ui {
namespace {

// ==================== 最小 JSON 解析器 ====================
// 递归下降，仅覆盖 RFC 8259 常用子集（对象/数组/字符串含转义/数字/布尔/null）。
// 自研而非引 cJSON 的原因：解析层要保持纯函数可进宿主测试/模拟器（与
// worldclock_model 自研 POSIX TZ 解析同一决策模式）；深度上限防恶意嵌套爆栈。
struct JsonNode {
    enum class Type : uint8_t { kNull, kBool, kNumber, kString, kArray, kObject };
    Type type = Type::kNull;
    bool boolean = false;
    double number = 0.0;
    std::string str;                 // kString 值
    std::string key;                 // kObject 直接子节点的成员名
    std::vector<JsonNode> children;  // kArray 元素 / kObject 成员
};

void AppendUtf8(std::string* out, unsigned cp) {
    if (cp < 0x80) {
        out->push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
        out->push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        out->push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out->push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out->push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out->push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out->push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

class JsonParser {
public:
    explicit JsonParser(const char* text) : s_(text) {}

    // 完整解析一个 JSON 值；尾部允许空白，不允许其它字符。
    bool Parse(JsonNode* out) {
        if (out == nullptr || s_ == nullptr) {
            return false;
        }
        SkipWs();
        if (!ParseValue(out, 0)) {
            return false;
        }
        SkipWs();
        return *s_ == '\0';
    }

private:
    static constexpr int kMaxDepth = 24;
    const char* s_;

    void SkipWs() {
        while (*s_ == ' ' || *s_ == '\t' || *s_ == '\n' || *s_ == '\r') {
            ++s_;
        }
    }
    bool MatchLiteral(const char* lit) {
        const size_t n = std::strlen(lit);
        if (std::strncmp(s_, lit, n) == 0) {
            s_ += n;
            return true;
        }
        return false;
    }
    bool ParseValue(JsonNode* node, int depth) {
        if (depth > kMaxDepth) {
            return false;
        }
        switch (*s_) {
            case '{': return ParseObject(node, depth);
            case '[': return ParseArray(node, depth);
            case '"':
                node->type = JsonNode::Type::kString;
                return ParseString(&node->str);
            case 't':
                if (MatchLiteral("true")) { node->type = JsonNode::Type::kBool; node->boolean = true; return true; }
                return false;
            case 'f':
                if (MatchLiteral("false")) { node->type = JsonNode::Type::kBool; node->boolean = false; return true; }
                return false;
            case 'n':
                if (MatchLiteral("null")) { node->type = JsonNode::Type::kNull; return true; }
                return false;
            default:
                return ParseNumber(node);
        }
    }
    bool ParseObject(JsonNode* node, int depth) {
        ++s_;  // '{'
        node->type = JsonNode::Type::kObject;
        node->children.clear();
        SkipWs();
        if (*s_ == '}') { ++s_; return true; }
        while (true) {
            SkipWs();
            JsonNode member;
            if (*s_ != '"') return false;
            if (!ParseString(&member.key)) return false;
            SkipWs();
            if (*s_ != ':') return false;
            ++s_;
            SkipWs();
            if (!ParseValue(&member, depth + 1)) return false;
            node->children.push_back(std::move(member));
            SkipWs();
            if (*s_ == ',') { ++s_; continue; }
            if (*s_ == '}') { ++s_; return true; }
            return false;
        }
    }
    bool ParseArray(JsonNode* node, int depth) {
        ++s_;  // '['
        node->type = JsonNode::Type::kArray;
        node->children.clear();
        SkipWs();
        if (*s_ == ']') { ++s_; return true; }
        while (true) {
            SkipWs();
            JsonNode item;
            if (!ParseValue(&item, depth + 1)) return false;
            node->children.push_back(std::move(item));
            SkipWs();
            if (*s_ == ',') { ++s_; continue; }
            if (*s_ == ']') { ++s_; return true; }
            return false;
        }
    }
    bool ParseHex4(unsigned* out) {
        unsigned v = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = s_[i];
            unsigned d;
            if (c >= '0' && c <= '9') d = static_cast<unsigned>(c - '0');
            else if (c >= 'a' && c <= 'f') d = static_cast<unsigned>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') d = static_cast<unsigned>(c - 'A' + 10);
            else return false;
            v = (v << 4) | d;
        }
        s_ += 4;
        *out = v;
        return true;
    }
    bool ParseString(std::string* out) {
        if (*s_ != '"') return false;
        ++s_;
        out->clear();
        while (true) {
            const char c = *s_;
            if (c == '\0') return false;
            if (c == '"') { ++s_; return true; }
            if (c != '\\') {
                out->push_back(c);
                ++s_;
                continue;
            }
            ++s_;
            const char e = *s_;
            if (e == '\0') return false;
            ++s_;
            switch (e) {
                case '"': out->push_back('"'); break;
                case '\\': out->push_back('\\'); break;
                case '/': out->push_back('/'); break;
                case 'b': out->push_back('\b'); break;
                case 'f': out->push_back('\f'); break;
                case 'n': out->push_back('\n'); break;
                case 'r': out->push_back('\r'); break;
                case 't': out->push_back('\t'); break;
                case 'u': {
                    unsigned cp = 0;
                    if (!ParseHex4(&cp)) return false;
                    // 代理对合并（\uD800-\uDBFF 后跟 \uDC00-\uDFFF）
                    if (cp >= 0xD800 && cp <= 0xDBFF && s_[0] == '\\' && s_[1] == 'u') {
                        const char* save = s_;
                        s_ += 2;
                        unsigned low = 0;
                        if (ParseHex4(&low) && low >= 0xDC00 && low <= 0xDFFF) {
                            cp = 0x10000u + ((cp - 0xD800u) << 10) + (low - 0xDC00u);
                        } else {
                            s_ = save;  // 孤立高位代理：按原值编码（容错）
                        }
                    }
                    AppendUtf8(out, cp);
                    break;
                }
                default: return false;
            }
        }
    }
    bool ParseNumber(JsonNode* node) {
        char* end = nullptr;
        const double v = std::strtod(s_, &end);
        if (end == s_) return false;
        s_ = end;
        node->type = JsonNode::Type::kNumber;
        node->number = v;
        return true;
    }
};

// ---------- JSON 取值小工具 ----------

const JsonNode* JGet(const JsonNode* node, const char* key) {
    if (node == nullptr || node->type != JsonNode::Type::kObject) {
        return nullptr;
    }
    for (const JsonNode& child : node->children) {
        if (child.key == key) {
            return &child;
        }
    }
    return nullptr;
}

// 字符串字段；缺失/非字符串 → ""
std::string JStr(const JsonNode* node, const char* key) {
    const JsonNode* f = JGet(node, key);
    if (f != nullptr && f->type == JsonNode::Type::kString) {
        return f->str;
    }
    return "";
}

// 数值字段：兼容 JSON 数字与数字字符串（v7 的数值字段全部是字符串，
// 空串/非数字 → false）。
bool JNum(const JsonNode* node, const char* key, double* out) {
    const JsonNode* f = JGet(node, key);
    if (f == nullptr) return false;
    if (f->type == JsonNode::Type::kNumber) {
        *out = f->number;
        return true;
    }
    if (f->type == JsonNode::Type::kString && !f->str.empty()) {
        char* end = nullptr;
        const double v = std::strtod(f->str.c_str(), &end);
        if (end != f->str.c_str()) {
            *out = v;
            return true;
        }
    }
    return false;
}

// 顶层对象解析 + code=="200" 校验（v7/GeoAPI 状态码是字符串）。
// 工单 58 后仅 v7 遗留解析（test-only）与 GeoAPI（ParseCityLookup，不在停服
// 清单）使用——v1 成功响应无 code 信封，各 v1 解析函数走结构校验。
bool ParseOkRoot(const std::string& json, JsonNode* root) {
    if (json.empty() || root == nullptr) {
        return false;
    }
    JsonParser parser(json.c_str());
    if (!parser.Parse(root) || root->type != JsonNode::Type::kObject) {
        return false;
    }
    return JStr(root, "code") == "200";
}

// ---------- v1 单位换算小工具（工单 58：v1 仅公制、单位标注在同级 .unit；
// 换算纪律全部入解析层，展示层契约不变——官方"单位"页 2026-12-26 核对） ----------

// 嵌套 {value, unit} 对象字段：value 兼容 JSON 数字与数字字符串（JNum），
// unit 回写字符串（缺失 → ""）。value 缺失/非数字/非对象 → false。
bool JValueUnit(const JsonNode* parent, const char* key, double* value, std::string* unit) {
    const JsonNode* obj = JGet(parent, key);
    if (obj == nullptr || obj->type != JsonNode::Type::kObject) {
        return false;
    }
    if (!JNum(obj, "value", value)) {
        return false;
    }
    if (unit != nullptr) {
        *unit = JStr(obj, "unit");
    }
    return true;
}

// 温度 .unit 校验：v1 仅公制摄氏（"°C"）；unit 缺失按公制默认接受，
// 其它 unit（如未来英制）视为缺字段 → 逐项降级哨兵（"不要假设"纪律）。
bool TempUnitOk(const std::string& unit) {
    return unit.empty() || unit == "°C";
}

// 风速 → km/h：unit "m/s" ×3.6（公告映射表：v1 默认 m/s）/ "km/h" 直通；
// unit 缺失按公制默认 m/s（官方单位页保证 v1 仅公制——与 TempUnitOk 同款
// 决策）；非空未知 unit → false（调用方回退 -1 缺失哨兵，"不要假设"纪律）。
bool SpeedToKmh(double value, const std::string& unit, float* out_kmh) {
    if (unit.empty() || unit == "m/s") {
        *out_kmh = static_cast<float>(value * 3.6);
        return true;
    }
    if (unit == "km/h") {
        *out_kmh = static_cast<float>(value);
        return true;
    }
    return false;
}

// 能见度 → km 整数：unit "m" /1000（公告映射表：v1 为米）/ "km" 直通；
// unit 缺失按公制默认 m；非空未知 → false
bool VisibilityToKm(double value, const std::string& unit, int* out_km) {
    if (unit.empty() || unit == "m") {
        *out_km = static_cast<int>(std::lround(value / 1000.0));
        return true;
    }
    if (unit == "km") {
        *out_km = static_cast<int>(std::lround(value));
        return true;
    }
    return false;
}

// [0,1] 比率字段（湿度/云量/降水概率）→ 整数百分比：×100 四舍五入，夹取
// 0..100（上游越界防御）；字段缺失/非数值 → false（调用方保持 -1/0 哨兵）。
bool RatioToPercent(const JsonNode* node, const char* key, int* out_percent) {
    double v = 0;
    if (!JNum(node, key, &v)) {
        return false;
    }
    int p = static_cast<int>(std::lround(v * 100.0));
    *out_percent = p < 0 ? 0 : (p > 100 ? 100 : p);
    return true;
}

// ---------- 文本级扫描（工单 49：7d/24h 逐元素流式解析） ----------
// 全量 DOM 的瞬态峰值是天气拉取窗口内部内存谷点的根因：24h 响应 ≈360 个
// JsonNode ≈30KB 内部 SRAM 小分配（CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=2048
// 规则下 <2048B 全落内部 RAM），真机实测把 fetch 谷点压到 19344B（<20480B
// 安全线，evidence/t49 复现日志 HeapProbe 时间线：谷点出现在 24h 解析窗口）。
// 对策：大数组不再建整树——文本级定位顶层 code 与目标数组，数组元素逐个建
// 小 DOM（峰值 = 单元素 ~2KB，解析完即释放）。字段提取仍走同一 JsonParser/
// JStr/JNum，语义与全量 DOM 版一致；差异仅在"整文合法性校验"放宽为"顶层
// code 成员 + 逐元素解析"——非法 JSON 依旧拿不到 code=="200" 或有效元素，
// 全部宿主拒绝样例（broken/empty/denied/no-temp）行为不变。

// 跳空白；越界返回 npos
size_t SkipWsPos(const std::string& s, size_t i) {
    while (i < s.size()) {
        const char c = s[i];
        if (c != ' ' && c != '\t' && c != '\n' && c != '\r') {
            return i;
        }
        ++i;
    }
    return std::string::npos;
}

// 读一个 JSON 字符串 token（s[i] 必须是 '"'）；返回 token 结束后的位置，
// 内容写入 out。未闭合返回 npos。转义按"原样复制转义后字符"处理——本扫描
// 器只用于定位 ASCII 键名与 code 值，字段级提取（含 \u 转义）仍由
// JsonParser 承担；hex 数字不含 '"'/'\\'，简化不破坏 token 边界判定。
size_t ReadJsonStringRaw(const std::string& s, size_t i, std::string* out) {
    if (i >= s.size() || s[i] != '"') {
        return std::string::npos;
    }
    ++i;
    out->clear();
    while (i < s.size()) {
        const char c = s[i];
        if (c == '"') {
            return i + 1;
        }
        if (c == '\\') {
            if (i + 1 >= s.size()) {
                return std::string::npos;
            }
            out->push_back(s[i + 1]);
            i += 2;
            continue;
        }
        out->push_back(c);
        ++i;
    }
    return std::string::npos;
}

// 顶层对象（括号深度 1）内查找成员 key，返回其值的首个非空白字符位置；
// 未找到返回 npos。深度 >1 的同名嵌套键与深度 1 的值字符串（后随非 ':'）
// 都不会误命中。
size_t FindTopLevelMemberValue(const std::string& json, const char* key) {
    int depth = 0;
    size_t i = 0;
    std::string text;
    while (i < json.size()) {
        const char c = json[i];
        if (c == '"') {
            const int token_depth = depth;
            const size_t next = ReadJsonStringRaw(json, i, &text);
            if (next == std::string::npos) {
                return std::string::npos;
            }
            if (token_depth == 1 && text == key) {
                size_t j = SkipWsPos(json, next);
                if (j != std::string::npos && json[j] == ':') {
                    j = SkipWsPos(json, j + 1);
                    if (j != std::string::npos) {
                        return j;
                    }
                }
            }
            i = next;
            continue;
        }
        if (c == '{' || c == '[') {
            ++depth;
        } else if (c == '}' || c == ']') {
            --depth;
        }
        ++i;
    }
    return std::string::npos;
}

// 顶层 code 成员值是否为字符串 "200"（与 ParseOkRoot 的 JStr 判定同语义：
// 仅认字符串形态；缺失/数字/其它值一律 false）
bool TopLevelCodeIs200(const std::string& json) {
    const size_t pos = FindTopLevelMemberValue(json, "code");
    if (pos == std::string::npos || pos >= json.size() || json[pos] != '"') {
        return false;
    }
    std::string value;
    if (ReadJsonStringRaw(json, pos, &value) == std::string::npos) {
        return false;
    }
    return value == "200";
}

// 迭代顶层数组的对象元素：value_pos = FindTopLevelMemberValue 的返回位置
// （必须是 '['）。逐元素以原文（含花括号）回调 on_element(text, len)；
// 回调返回 false 提前停止扫描（视为正常结束）。数组元素位上的非对象值
// 跳过（与全量 DOM 版"非对象元素 continue"一致）。
// 返回 false = 值不是数组 / 文本截断未闭合 / 无任何对象元素。
template <typename Fn>
bool ForEachArrayObject(const std::string& json, size_t value_pos, Fn&& on_element) {
    size_t i = SkipWsPos(json, value_pos);
    if (i == std::string::npos || json[i] != '[') {
        return false;
    }
    ++i;
    bool any_object = false;
    while (true) {
        i = SkipWsPos(json, i);
        if (i == std::string::npos) {
            return false;  // 未闭合
        }
        const char c = json[i];
        if (c == ']') {
            break;
        }
        if (c == ',') {
            ++i;
            continue;
        }
        if (c == '{') {
            // 花括号配平定位元素结尾（字符串/转义感知）
            int depth = 0;
            size_t j = i;
            bool in_str = false;
            bool esc = false;
            bool closed = false;
            for (; j < json.size(); ++j) {
                const char ch = json[j];
                if (in_str) {
                    if (esc) {
                        esc = false;
                    } else if (ch == '\\') {
                        esc = true;
                    } else if (ch == '"') {
                        in_str = false;
                    }
                    continue;
                }
                if (ch == '"') {
                    in_str = true;
                } else if (ch == '{' || ch == '[') {
                    ++depth;
                } else if (ch == '}' || ch == ']') {
                    --depth;
                    if (depth <= 0) {
                        closed = (depth == 0);
                        ++j;
                        break;
                    }
                }
            }
            if (!closed) {
                return false;  // 截断/畸形
            }
            any_object = true;
            if (!on_element(&json[i], j - i)) {
                return true;  // 回调请求停止
            }
            i = j;
            continue;
        }
        // 非对象元素：跳到同深度的 ',' 或数组自身的 ']'
        bool in_str = false;
        bool esc = false;
        int depth = 0;
        size_t j = i;
        for (; j < json.size(); ++j) {
            const char ch = json[j];
            if (in_str) {
                if (esc) {
                    esc = false;
                } else if (ch == '\\') {
                    esc = true;
                } else if (ch == '"') {
                    in_str = false;
                }
                continue;
            }
            if (ch == '"') {
                in_str = true;
            } else if (ch == '{' || ch == '[') {
                ++depth;
            } else if (ch == '}' || ch == ']') {
                if (depth == 0) {
                    break;  // 数组自身收尾
                }
                --depth;
            } else if (ch == ',' && depth == 0) {
                break;
            }
        }
        if (j == i) {
            return false;  // 零步进：畸形文本
        }
        i = j;
    }
    return any_object;
}

// ISO8601（"2026-12-05T09:30+08:00"）或裸 "HH:MM" → "HH:MM"；无法识别 → ""
std::string ExtractHHMM(const std::string& value) {
    auto is_hhmm = [](const std::string& s, size_t p) {
        return s.size() >= p + 5 && std::isdigit(static_cast<unsigned char>(s[p])) &&
               std::isdigit(static_cast<unsigned char>(s[p + 1])) && s[p + 2] == ':' &&
               std::isdigit(static_cast<unsigned char>(s[p + 3])) &&
               std::isdigit(static_cast<unsigned char>(s[p + 4]));
    };
    if (is_hhmm(value, 0)) {
        return value.substr(0, 5);
    }
    const size_t t = value.find('T');
    if (t != std::string::npos && is_hhmm(value, t + 1)) {
        return value.substr(t + 1, 5);
    }
    return "";
}

std::string TrimSpaces(const std::string& s) {
    size_t b = 0;
    size_t e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return s.substr(b, e - b);
}

const char* const kWeekCn[7] = {"周日", "周一", "周二", "周三", "周四", "周五", "周六"};

}  // namespace

// ==================== 图标映射（工单 12 验收：归并规则） ====================

WeatherIcon WeatherIconFromCode(int code) {
    if (code == 100) return WeatherIcon::kClear;             // 晴
    if (code >= 101 && code <= 103) return WeatherIcon::kPartly;  // 多云/少云/晴间多云
    // 3xx 雨系（雷阵雨 302/303/304、冻雨 313 归雨）；4xx 雪系（雨夹雪 404、
    // 雨雪天气 405、阵雨夹雪 406 归雪）；5xx 雾系（霾/扬沙/浮尘/沙尘暴归雾）。
    // 范围式映射：官方明示现象代码会增改，段内新代码沿用大类，不炸图标。
    if (code >= 300 && code < 400) return WeatherIcon::kRain;
    if (code >= 400 && code < 500) return WeatherIcon::kSnow;
    if (code >= 500 && code < 600) return WeatherIcon::kFog;
    // 104 阴 + 900 热 / 901 冷 / 999 未知 / 越界 → 阴（中性兜底）
    return WeatherIcon::kOvercast;
}

WeatherIcon WeatherIconFromText(const char* text) {
    if (text == nullptr) {
        return WeatherIcon::kOvercast;
    }
    const std::string t(text);
    auto has = [&t](const char* kw) { return t.find(kw) != std::string::npos; };
    if (has("雪")) return WeatherIcon::kSnow;  // 雨夹雪/阵雨夹雪：含雪归雪（先于雨判定）
    if (has("雨")) return WeatherIcon::kRain;  // 雷阵雨/冻雨/毛毛雨
    if (has("雾") || has("霾") || has("沙") || has("尘")) return WeatherIcon::kFog;
    if (has("多云") || has("少云")) return WeatherIcon::kPartly;  // "晴间多云"归多云
    if (has("晴")) return WeatherIcon::kClear;
    return WeatherIcon::kOvercast;  // 阴/热/冷/未知/英文文案 → 中性兜底
}

// ==================== 风向映射（工单 58：v1 compass 16 方位代码 → 中文八向） ====================

std::string WindDirCnFromCompass(const char* compass) {
    if (compass == nullptr) {
        return "";
    }
    const std::string c(compass);
    // 半向归邻近主向：与 wind.direction.degree 的 45° 扇区四舍五入等价
    //（nne 22.5°→东北、ene 67.5°→东、nnw 337.5°→北——决策见 weather_model.h）。
    // v7 windDir 即中文八向 + "风"字，本映射保持 services.h wind_dir 契约，
    // 消费端（FormatWeatherWind/ComposeWeatherMetrics/home WindDirCompass）零改动。
    static const struct {
        const char* code;
        const char* cn;
    } kMap[] = {
        {"n", "北风"},     {"nne", "东北风"}, {"ne", "东北风"}, {"ene", "东风"},
        {"e", "东风"},     {"ese", "东南风"}, {"se", "东南风"}, {"sse", "南风"},
        {"s", "南风"},     {"ssw", "西南风"}, {"sw", "西南风"}, {"wsw", "西风"},
        {"w", "西风"},     {"wnw", "西北风"}, {"nw", "西北风"}, {"nnw", "北风"},
    };
    for (const auto& e : kMap) {
        if (c == e.code) {
            return e.cn;
        }
    }
    return "";  // none / vrb / 未知代码 / 空：无风向（v7 "无风向"语义同款）
}

// ==================== 降级状态机 ====================

WeatherStatus ClassifyWeatherStatus(bool has_data, bool configured, int64_t age_seconds) {
    if (has_data) {
        // age<0（墙钟未同步/数据时刻未知）按新鲜处理，不误报"缓存"
        return (age_seconds > kWeatherFreshSeconds) ? WeatherStatus::kStale
                                                    : WeatherStatus::kLive;
    }
    return configured ? WeatherStatus::kNoData : WeatherStatus::kUnconfigured;
}

// ==================== 文案格式化 ====================

std::string FormatWeatherTemp(float temp_c) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%d°", static_cast<int>(std::lroundf(temp_c)));
    return buf;  // lroundf(-0.2f) → -0.0f → int 0 → "0°"（无"-0°"）
}

std::string FormatWeatherHumidity(int percent) {
    char buf[24];
    if (percent < 0) {
        std::snprintf(buf, sizeof(buf), "湿度 --");
    } else {
        std::snprintf(buf, sizeof(buf), "湿度 %d%%", percent);
    }
    return buf;
}

std::string FormatWeatherUv(int uv_index) {
    char buf[24];
    if (uv_index < 0) {
        std::snprintf(buf, sizeof(buf), "UV --");
    } else {
        std::snprintf(buf, sizeof(buf), "UV %d", uv_index);
    }
    return buf;
}

std::string FormatWeatherWind(const std::string& dir, float speed_kmh) {
    const bool has_dir = !dir.empty();
    const bool has_speed = speed_kmh >= 0.0f;
    char buf[64];
    if (has_dir && has_speed) {
        std::snprintf(buf, sizeof(buf), "%s %dkm/h", dir.c_str(),
                      static_cast<int>(std::lroundf(speed_kmh)));
        return buf;
    }
    if (has_dir) {
        return dir;  // 中文风向自带"风"字（v7 windDir / v1 compass 映射同款形态）
    }
    if (has_speed) {
        std::snprintf(buf, sizeof(buf), "风速 %dkm/h", static_cast<int>(std::lroundf(speed_kmh)));
        return buf;
    }
    return "风 --";
}

std::string FormatWeatherStamp(int64_t fetched_unix, int64_t now_unix,
                               int tz_offset_seconds, const char* update_hhmm) {
    // 契约/根因见 weather_model.h 声明处注释（工单 40：nano-printf 无 %lld 支持，
    // 本函数只用 %d/%02d——设备/宿主/模拟器三端行为一致）。
    char buf[80];
    if (fetched_unix <= 0 || now_unix < 0 || now_unix < fetched_unix) {
        // 墙钟未同步 / 数据时刻未知 / 时钟回拨：退化为展示上游 HH:MM
        if (update_hhmm == nullptr || update_hhmm[0] == '\0') {
            return "";
        }
        std::snprintf(buf, sizeof(buf), "%s 更新", update_hhmm);
        return buf;
    }
    const int64_t age = now_unix - fetched_unix;
    const char* prefix = (age > kWeatherFreshSeconds) ? "缓存 · " : "";
    // 本地化（floor 除，负偏移/1970 前也正确）
    auto floor_div = [](int64_t a, int64_t b) {
        const int64_t q = a / b;
        return (a % b != 0 && (a < 0) != (b < 0)) ? q - 1 : q;
    };
    const int64_t local = fetched_unix + tz_offset_seconds;
    const int64_t local_days = floor_div(local, 86400);
    const int sec_of_day = static_cast<int>(local - local_days * 86400);
    const int hh = sec_of_day / 3600;
    const int mm = (sec_of_day % 3600) / 60;
    if (local_days == floor_div(now_unix + tz_offset_seconds, 86400)) {
        std::snprintf(buf, sizeof(buf), "%s更新于 %02d:%02d", prefix, hh, mm);
        return buf;
    }
    int y = 0, mo = 0, d = 0;
    CivilFromEpochDays(static_cast<int>(local_days), &y, &mo, &d);
    std::snprintf(buf, sizeof(buf), "%s%02d-%02d %02d:%02d 更新", prefix, mo, d, hh, mm);
    return buf;
}

std::string FormatForecastWeekday(int days_from_today, int weekday) {
    if (days_from_today == 0) return "今天";
    if (days_from_today == 1) return "明天";
    if (weekday >= 0 && weekday <= 6) return kWeekCn[weekday];
    if (days_from_today >= 2) return std::to_string(days_from_today) + "天后";
    return "";
}

WeatherMetricCells ComposeWeatherMetrics(const WeatherNow& now) {
    // 图标化短值格（工单 48 R2 终选头部消费）：去掉中文标签（"湿度"/"UV" 语义
    // 由 12×10 图标承载），值压缩到格宽 ≤66px；"--" 占位纪律（缺字段不空串）。
    WeatherMetricCells c;
    char buf[32];
    if (now.humidity_percent >= 0) {
        std::snprintf(buf, sizeof(buf), "%d%%", now.humidity_percent);
        c.humidity = buf;
    } else {
        c.humidity = "--";
    }
    if (now.uv_index >= 0) {
        std::snprintf(buf, sizeof(buf), "UV%d", now.uv_index);
        c.uv = buf;
    } else {
        c.uv = "UV--";
    }
    // 风：风向 + 取整风速（"东北风33"；中文风向自带"风"字，不再拼接）；
    // 只有一项则显示其一（FormatWeatherWind 同语义），均缺 "--"。
    const bool has_dir = !now.wind_dir.empty();
    const bool has_speed = now.wind_speed_kmh >= 0.0f;
    if (has_dir && has_speed) {
        std::snprintf(buf, sizeof(buf), "%s%d", now.wind_dir.c_str(),
                      static_cast<int>(std::lroundf(now.wind_speed_kmh)));
        c.wind = buf;
    } else if (has_dir) {
        c.wind = now.wind_dir;
    } else if (has_speed) {
        std::snprintf(buf, sizeof(buf), "%dkm/h",
                      static_cast<int>(std::lroundf(now.wind_speed_kmh)));
        c.wind = buf;
    } else {
        c.wind = "--";
    }
    c.sunrise = now.sunrise;
    c.sunset = now.sunset;
    return c;
}

int EpochDaysFromDate(int year, int month, int day) {
    // days_from_civil（Howard Hinnant 算法，公有领域）
    year -= (month <= 2) ? 1 : 0;
    const int era = (year >= 0 ? year : year - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(year - era * 400);
    const unsigned doy = static_cast<unsigned>(153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 +
                         static_cast<unsigned>(day) - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return static_cast<int>(era * 146097LL + static_cast<long long>(doe) - 719468LL);
}

int WeekdayFromDate(int year, int month, int day) {
    long long wd = (static_cast<long long>(EpochDaysFromDate(year, month, day)) + 4) % 7;
    if (wd < 0) wd += 7;  // 1970-01-01 = 周四(4)，0=周日
    return static_cast<int>(wd);
}

void CivilFromEpochDays(int epoch_days, int* year, int* month, int* day) {
    // civil_from_days（Howard Hinnant 算法，公有领域；worldclock_model 同源，
    // EpochDaysFromDate 的逆）。out 参数不允许为空——调用方均为栈上局部变量。
    long long z = static_cast<long long>(epoch_days) + 719468;
    const long long era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = static_cast<unsigned>(z - era * 146097);           // [0,146096]
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const long long y = static_cast<long long>(yoe) + era * 400;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);           // [0,365]
    const unsigned mp = (5 * doy + 2) / 153;                                // [0,11]
    const unsigned d = doy - (153 * mp + 2) / 5 + 1;                        // [1,31]
    const unsigned m = mp + (mp < 10 ? 3 : static_cast<unsigned>(-9));      // [1,12]
    *year = static_cast<int>(y + (m <= 2));
    *month = static_cast<int>(m);
    *day = static_cast<int>(d);
}

bool IsWeatherPlaceholder(const std::string& value) {
    const std::string trimmed = TrimSpaces(value);
    if (trimmed.empty()) {
        return true;
    }
    // secret_config.h.example 出厂占位："your_qweather_api_key_here" / "your_host.re..."
    return trimmed.rfind("your_", 0) == 0;
}

std::string WeatherCityOr(SettingsStore* store) {
    if (store == nullptr) {
        return kWeatherDefaultCity;
    }
    const std::string city =
        TrimSpaces(store->GetString(kWeatherSettingsNs, kWeatherCityKey, kWeatherDefaultCity));
    return city.empty() ? std::string(kWeatherDefaultCity) : city;
}

// ==================== QWeather v1 响应解析（工单 58） ====================
//
// v1 无 code 信封：成功 = HTTP 200 + 数据结构就绪（HTTP 层 4xx/5xx 由
// qweather_client HttpGet 拒绝，不到达本段；problem+json 错误 body 无
// current/days/hours 结构 → 被下方结构/关键字段校验自然拒绝）。
// 请求侧纪律：localTime=true（时间字段为本地形态）+ lang=zh——见 qweather_client.cc。

bool ParseWeatherCurrent(const std::string& json, WeatherNow* out) {
    if (out == nullptr || json.empty()) {
        return false;
    }
    JsonNode root;
    JsonParser parser(json.c_str());
    if (!parser.Parse(&root) || root.type != JsonNode::Type::kObject) {
        return false;
    }
    // 关键字段：temperature.value（.unit 校验 °C）+ condition.text——缺失整体判
    // 失败（out 不修改；v7 时代 temp+text 同款纪律）。v1 响应为顶层平铺结构
    //（无 now 包裹对象），current 数据即 root 成员。
    double temp = 0;
    std::string unit;
    if (!JValueUnit(&root, "temperature", &temp, &unit) || !TempUnitOk(unit)) {
        return false;
    }
    const JsonNode* cond = JGet(&root, "condition");
    const std::string text = (cond != nullptr) ? JStr(cond, "text") : std::string();
    if (text.empty()) {
        return false;
    }
    WeatherNow parsed;  // 各哨兵默认值见 services.h（-1/空 = 缺字段逐项降级）
    parsed.temp_c = static_cast<float>(temp);
    parsed.text = text;
    double v = 0;
    // 体感温度（嵌套 .value/.unit；缺失/单位不符 → 回退实况温度，v7 同款）
    parsed.feels_like_c = (JValueUnit(&root, "feelsLike", &v, &unit) && TempUnitOk(unit))
                              ? static_cast<float>(v)
                              : parsed.temp_c;
    // 天气现象代码（condition.code 字符串 "101"；JNum 兼容数字/字符串双形态。
    // 工单 58 三查②：与 v7 icon 同一码表，WeatherIconFromCode 零修改）
    parsed.icon_code = JNum(cond, "code", &v) ? static_cast<int>(std::lround(v)) : -1;
    // 湿度/云量：[0,1] 比率 → %（工单 53 哨兵语义保持：缺失 → -1 逐项降级）
    int pct = 0;
    if (RatioToPercent(&root, "humidity", &pct)) {
        parsed.humidity_percent = pct;
    }
    if (RatioToPercent(&root, "cloudCover", &pct)) {
        parsed.cloud_percent = pct;
    }
    // 风：16 方位代码 → 中文八向（契约不变）；速度 m/s → km/h（.unit 校验）
    const JsonNode* wind = JGet(&root, "wind");
    if (wind != nullptr) {
        const JsonNode* dir = JGet(wind, "direction");
        if (dir != nullptr) {
            const std::string compass = JStr(dir, "compass");
            parsed.wind_dir = WindDirCnFromCompass(compass.c_str());
        }
        float kmh = 0;
        if (JValueUnit(wind, "speed", &v, &unit) && SpeedToKmh(v, unit, &kmh)) {
            parsed.wind_speed_kmh = kmh;
        }
    }
    // 气压：v1 为海平面气压 hPa（v7 是站点气压——v1 无站点字段，票 58 落档）
    if (JValueUnit(&root, "pressure", &v, &unit) && (unit.empty() || unit == "hPa")) {
        parsed.pressure_hpa = static_cast<int>(std::lround(v));
    }
    // 能见度：米 → km（取整）
    int km = 0;
    if (JValueUnit(&root, "visibility", &v, &unit) && VisibilityToKm(v, unit, &km)) {
        parsed.visibility_km = km;
    }
    // UV：v1 current 自带 uvIndex [0,15]（工单 58 撤销 v7"借 7d 今日条目回填"）
    if (JNum(&root, "uvIndex", &v)) {
        parsed.uv_index = static_cast<int>(std::lround(v));
    }
    // 数据时刻：validTime（localTime=true 本地形态 "...T09:30+08:00"；
    // ExtractHHMM 对 UTC "Z" 形态同样取 T 后 HH:MM，两形态兼容）
    parsed.update_time = ExtractHHMM(JStr(&root, "validTime"));
    parsed.valid = true;
    *out = parsed;  // 全部字段就绪后一次性覆盖（失败路径不触碰 out）
    return true;
}

bool ParseWeatherDaily(const std::string& json, int max_days,
                       std::vector<WeatherForecastDay>* out_days,
                       WeatherNow* today_supplement) {
    if (out_days == nullptr || max_days <= 0) {
        return false;
    }
    // 工单 49 逐元素流式解析模式沿用（v1 daily 元素字段更多，全量 DOM 瞬态
    // 更大——峰值纪律不变：单元素小 DOM 解析完即释放）。v1 数组名 days（v7 daily）。
    const size_t days_pos = FindTopLevelMemberValue(json, "days");
    if (days_pos == std::string::npos) {
        return false;  // 无 days 成员（problem+json 错误 body 同走此分支拒绝）
    }
    std::vector<WeatherForecastDay> days;
    std::string elem;      // 元素缓冲复用（容量随首元素增长，后续零分配）
    JsonNode d;            // 元素 DOM 复用（ParseObject 自清 children，容量跨元素保留）
    bool supplement_done = (today_supplement == nullptr);
    const bool ok = ForEachArrayObject(json, days_pos,
                                       [&](const char* text, size_t len) -> bool {
        if (static_cast<int>(days.size()) >= max_days) {
            return false;  // 停止扫描（v7 版 break 语义）
        }
        elem.assign(text, len);
        JsonParser parser(elem.c_str());
        if (!parser.Parse(&d) || d.type != JsonNode::Type::kObject) {
            return true;  // 畸形元素跳过（v7 版非对象 continue 语义）
        }
        WeatherForecastDay day;
        // 日期：forecastStartTime 首 10 字符（localTime=true 本地日期；v7 fxDate
        // 为裸 "YYYY-MM-DD"，v1 为 date-time——UTC 形态会错一天，故必须 localTime）
        int y = 0, m = 0, dd = 0;
        const std::string fs = JStr(&d, "forecastStartTime");
        if (fs.size() >= 10 && std::sscanf(fs.c_str(), "%d-%d-%d", &y, &m, &dd) == 3) {
            day.year = y;
            day.month = m;
            day.day = dd;
        }
        // 全全天极值（票 58 决策：temperatureMax/Min.value；白天/夜间分段不采用——
        // v7 tempMax/Min 即全全天语义，daytime [07:00,19:00) 会丢早晚极值）
        double v = 0;
        std::string unit;
        if (JValueUnit(&d, "temperatureMax", &v, &unit) && TempUnitOk(unit)) {
            day.temp_max_c = static_cast<float>(v);
        }
        if (JValueUnit(&d, "temperatureMin", &v, &unit) && TempUnitOk(unit)) {
            day.temp_min_c = static_cast<float>(v);
        }
        // 白天现象（对位 v7 iconDay/textDay——5 列预报带展示白天天气）
        const JsonNode* daytime = JGet(&d, "daytime");
        const JsonNode* cond = (daytime != nullptr) ? JGet(daytime, "condition") : nullptr;
        if (cond != nullptr) {
            day.icon_code = JNum(cond, "code", &v) ? static_cast<int>(std::lround(v)) : -1;
            day.text_day = JStr(cond, "text");
        }
        days.push_back(day);
        // 今天条目回填日出日落（astro.sunrise/sunset 为 date-time 形态，
        // ExtractHHMM 取 HH:MM；UV 已由 ParseWeatherCurrent 直填不再经此——票 58）
        if (!supplement_done) {
            supplement_done = true;
            const JsonNode* astro = JGet(&d, "astro");
            if (astro != nullptr) {
                const std::string sunrise = ExtractHHMM(JStr(astro, "sunrise"));
                const std::string sunset = ExtractHHMM(JStr(astro, "sunset"));
                if (!sunrise.empty()) today_supplement->sunrise = sunrise;
                if (!sunset.empty()) today_supplement->sunset = sunset;
            }
        }
        return true;
    });
    if (!ok || days.empty()) {
        return false;  // 零结果 / 非法：out 不修改
    }
    *out_days = std::move(days);
    return true;
}

bool ParseWeatherHourly(const std::string& json, int max_hours,
                        std::vector<WeatherHour>* out_hours) {
    if (out_hours == nullptr || max_hours <= 0) {
        return false;
    }
    // 工单 49 流式解析沿用；v1 数组名 hours（v7 hourly），元素字段为嵌套形态。
    // 订阅/额度类错误（HTTP 403 NO CREDIT 等）由 HttpGet 在 HTTP 层拒绝，
    // 折线图区降级隐藏语义与 v7 时代一致（票 44/53 契约）。
    const size_t hours_pos = FindTopLevelMemberValue(json, "hours");
    if (hours_pos == std::string::npos) {
        return false;
    }
    std::vector<WeatherHour> hours;
    std::string elem;
    JsonNode h;
    const bool ok = ForEachArrayObject(json, hours_pos,
                                       [&](const char* text, size_t len) -> bool {
        if (static_cast<int>(hours.size()) >= max_hours) {
            return false;  // 停止扫描（v7 版 break 语义）
        }
        elem.assign(text, len);
        JsonParser parser(elem.c_str());
        if (!parser.Parse(&h) || h.type != JsonNode::Type::kObject) {
            return true;
        }
        // 温度是折线图必要字段：缺失/单位不符该条跳过（不占 max 名额，v7 同款）
        double temp = 0;
        std::string unit;
        if (!JValueUnit(&h, "temperature", &temp, &unit) || !TempUnitOk(unit)) {
            return true;
        }
        WeatherHour hour;
        hour.temp_c = static_cast<float>(temp);
        const std::string hhmm = ExtractHHMM(JStr(&h, "forecastTime"));
        if (hhmm.size() >= 2) {
            hour.hour = std::atoi(hhmm.substr(0, 2).c_str());
        }
        // 降水概率：precipitation.probability [0,1] → %（缺失按 0，越界夹取——
        // v7 pop 0-100 字符串的同款纪律，换算入解析层）
        const JsonNode* precip = JGet(&h, "precipitation");
        double p = 0;
        if (precip != nullptr && JNum(precip, "probability", &p)) {
            int pop = static_cast<int>(std::lround(p * 100.0));
            hour.pop = pop < 0 ? 0 : (pop > 100 ? 100 : pop);
        }
        const JsonNode* cond = JGet(&h, "condition");
        if (cond != nullptr) {
            double v = 0;
            hour.icon_code = JNum(cond, "code", &v) ? static_cast<int>(std::lround(v)) : -1;
            hour.text = JStr(cond, "text");
        }
        hours.push_back(hour);
        return true;
    });
    if (!ok || hours.empty()) {
        return false;
    }
    *out_hours = std::move(hours);
    return true;
}

// ==================== QWeather v7 遗留解析（test-only 参照，工单 58） ====================
// 新旧并行验证专用（设备代码零调用）；退役计划见 weather_model.h 声明处注释。

bool ParseWeatherNowV7(const std::string& json, WeatherNow* out) {
    if (out == nullptr) {
        return false;
    }
    JsonNode root;
    if (!ParseOkRoot(json, &root)) {
        return false;
    }
    const JsonNode* now = JGet(&root, "now");
    if (now == nullptr || now->type != JsonNode::Type::kObject) {
        return false;
    }
    double temp = 0;
    const std::string text = JStr(now, "text");
    if (!JNum(now, "temp", &temp) || text.empty()) {
        return false;  // 关键字段缺失：整体判失败（out 不修改）
    }
    WeatherNow parsed;
    parsed.temp_c = static_cast<float>(temp);
    parsed.text = text;
    double v = 0;
    parsed.feels_like_c = JNum(now, "feelsLike", &v) ? static_cast<float>(v) : parsed.temp_c;
    parsed.humidity_percent = JNum(now, "humidity", &v) ? static_cast<int>(std::lround(v)) : -1;
    parsed.wind_dir = JStr(now, "windDir");
    parsed.wind_speed_kmh = JNum(now, "windSpeed", &v) ? static_cast<float>(v) : -1.0f;
    parsed.icon_code = JNum(now, "icon", &v) ? static_cast<int>(std::lround(v)) : -1;
    // 工单 53：气压 hPa / 能见度 km / 云量 %（官方文档双确认单位；v7 字符串数值；
    // cloud 可 null → JNum false → -1 逐项降级哨兵）
    parsed.pressure_hpa = JNum(now, "pressure", &v) ? static_cast<int>(std::lround(v)) : -1;
    parsed.visibility_km = JNum(now, "vis", &v) ? static_cast<int>(std::lround(v)) : -1;
    parsed.cloud_percent = JNum(now, "cloud", &v) ? static_cast<int>(std::lround(v)) : -1;
    std::string hhmm = ExtractHHMM(JStr(now, "obsTime"));
    if (hhmm.empty()) {
        hhmm = ExtractHHMM(JStr(&root, "updateTime"));
    }
    parsed.update_time = hhmm;
    parsed.valid = true;
    *out = parsed;  // 全部字段就绪后一次性覆盖（失败路径不触碰 out）
    return true;
}

bool ParseWeather7dV7(const std::string& json, int max_days,
                      std::vector<WeatherForecastDay>* out_days,
                      WeatherNow* today_supplement) {
    if (out_days == nullptr || max_days <= 0) {
        return false;
    }
    // 工单 49：逐元素流式解析（不再建全量 DOM），语义与旧版一致
    if (!TopLevelCodeIs200(json)) {
        return false;
    }
    const size_t daily_pos = FindTopLevelMemberValue(json, "daily");
    if (daily_pos == std::string::npos) {
        return false;
    }
    std::vector<WeatherForecastDay> days;
    std::string elem;      // 元素缓冲复用（容量随首元素增长，后续零分配）
    JsonNode d;            // 元素 DOM 复用（ParseObject 自清 children，容量跨元素保留）
    bool supplement_done = (today_supplement == nullptr);
    const bool ok = ForEachArrayObject(json, daily_pos,
                                       [&](const char* text, size_t len) -> bool {
        if (static_cast<int>(days.size()) >= max_days) {
            return false;  // 停止扫描（旧版 break 语义）
        }
        elem.assign(text, len);
        JsonParser parser(elem.c_str());
        if (!parser.Parse(&d) || d.type != JsonNode::Type::kObject) {
            return true;  // 畸形元素跳过（旧版非对象 continue 语义）
        }
        WeatherForecastDay day;
        int y = 0, m = 0, dd = 0;
        const std::string fx = JStr(&d, "fxDate");
        if (fx.size() >= 10 && std::sscanf(fx.c_str(), "%d-%d-%d", &y, &m, &dd) == 3) {
            day.year = y;
            day.month = m;
            day.day = dd;
        }
        double v = 0;
        day.temp_max_c = JNum(&d, "tempMax", &v) ? static_cast<float>(v) : 0.0f;
        day.temp_min_c = JNum(&d, "tempMin", &v) ? static_cast<float>(v) : 0.0f;
        day.icon_code = JNum(&d, "iconDay", &v) ? static_cast<int>(std::lround(v)) : -1;
        day.text_day = JStr(&d, "textDay");
        days.push_back(day);
        // 今天条目回填 UV/日出日落（旧版取 daily[0]；首个可解析对象元素等价——
        // 7d 元素无跳过路径，首元素必入 days，失败路径不触碰 supplement）
        if (!supplement_done) {
            supplement_done = true;
            if (JNum(&d, "uvIndex", &v)) {
                today_supplement->uv_index = static_cast<int>(std::lround(v));
            }
            const std::string sunrise = ExtractHHMM(JStr(&d, "sunrise"));
            const std::string sunset = ExtractHHMM(JStr(&d, "sunset"));
            if (!sunrise.empty()) today_supplement->sunrise = sunrise;
            if (!sunset.empty()) today_supplement->sunset = sunset;
        }
        return true;
    });
    if (!ok || days.empty()) {
        return false;  // 零结果 / 非法：out 不修改
    }
    *out_days = std::move(days);
    return true;
}

bool ParseWeather24hV7(const std::string& json, int max_hours,
                       std::vector<WeatherHour>* out_hours) {
    if (out_hours == nullptr || max_hours <= 0) {
        return false;
    }
    // 工单 49：逐元素流式解析——全量 DOM（24 条 ≈360 节点 ≈30KB 内部 SRAM）
    // 是 fetch 窗口内存谷点根因；元素级 DOM 峰值 ~2KB。语义与旧版一致
    // （含 402/403 订阅档拒绝形态：code!="200"）。
    if (!TopLevelCodeIs200(json)) {
        return false;
    }
    const size_t hourly_pos = FindTopLevelMemberValue(json, "hourly");
    if (hourly_pos == std::string::npos) {
        return false;
    }
    std::vector<WeatherHour> hours;
    std::string elem;
    JsonNode h;
    const bool ok = ForEachArrayObject(json, hourly_pos,
                                       [&](const char* text, size_t len) -> bool {
        if (static_cast<int>(hours.size()) >= max_hours) {
            return false;  // 停止扫描（旧版 break 语义）
        }
        elem.assign(text, len);
        JsonParser parser(elem.c_str());
        if (!parser.Parse(&h) || h.type != JsonNode::Type::kObject) {
            return true;
        }
        double temp = 0;
        if (!JNum(&h, "temp", &temp)) {
            return true;  // 温度是折线图必要字段：缺失该条跳过（不占 max 名额）
        }
        WeatherHour hour;
        hour.temp_c = static_cast<float>(temp);
        const std::string hhmm = ExtractHHMM(JStr(&h, "fxTime"));
        if (hhmm.size() >= 2) {
            hour.hour = std::atoi(hhmm.substr(0, 2).c_str());
        }
        double v = 0;
        if (JNum(&h, "pop", &v)) {
            int pop = static_cast<int>(std::lround(v));
            hour.pop = pop < 0 ? 0 : (pop > 100 ? 100 : pop);  // 越界夹取
        }
        hour.icon_code = JNum(&h, "icon", &v) ? static_cast<int>(std::lround(v)) : -1;
        hour.text = JStr(&h, "text");
        hours.push_back(hour);
        return true;
    });
    if (!ok || hours.empty()) {
        return false;
    }
    *out_hours = std::move(hours);
    return true;
}

bool ParseCityLookup(const std::string& json, double* out_lat, double* out_lon,
                     std::string* out_name, std::string* out_id) {
    if (out_lat == nullptr && out_lon == nullptr && out_name == nullptr && out_id == nullptr) {
        return false;
    }
    JsonNode root;
    if (!ParseOkRoot(json, &root)) {
        return false;
    }
    const JsonNode* locations = JGet(&root, "location");
    if (locations == nullptr || locations->type != JsonNode::Type::kArray ||
        locations->children.empty()) {
        return false;
    }
    const JsonNode& first = locations->children[0];
    double lat = 0, lon = 0;
    if (!JNum(&first, "lat", &lat) || !JNum(&first, "lon", &lon)) {
        return false;
    }
    if (out_lat != nullptr) *out_lat = lat;
    if (out_lon != nullptr) *out_lon = lon;
    if (out_name != nullptr) *out_name = JStr(&first, "name");
    if (out_id != nullptr) *out_id = JStr(&first, "id");
    return true;
}

}  // namespace rlcd_ui
