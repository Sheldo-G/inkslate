// 世界时钟纯逻辑实现（工单 11；工单 45 增昼夜晨昏线/日出日落）。
// POSIX TZ 解析/换算、内置城市表、等距圆柱投影、三城市配置模型、昼夜地图
// 合成纯函数。渲染在 apps/worldclock_page.cc；本文件零 LVGL/硬件依赖。
#include "ui/apps/worldclock_model.h"

#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#include "lunar/solar_position.h"
#include "ui/apps/home_model.h"  // WeekAbbr（全仓唯一星期表，pre-v1.2 清理轮去重）

namespace rlcd_ui {
namespace {

// ---------- civil 历法（Howard Hinnant 公开算法，自写实现） ----------

int64_t DaysFromCivil(int y, unsigned m, unsigned d) {
    y -= m <= 2;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);            // [0,399]
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;  // [0,365]
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;           // [0,146096]
    return era * 146097 + static_cast<int64_t>(doe) - 719468;
}

void CivilFromDays(int64_t z, int* year, int* month, int* day) {
    z += 719468;
    const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = static_cast<unsigned>(z - era * 146097);        // [0,146096]
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const int y = static_cast<int>(yoe) + static_cast<int>(era * 400);
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);         // [0,365]
    const unsigned mp = (5 * doy + 2) / 153;                              // [0,11]
    const unsigned d = doy - (153 * mp + 2) / 5 + 1;                      // [1,31]
    const unsigned m = mp + (mp < 10 ? 3 : -9);                           // [1,12]
    *year = y + (m <= 2);
    *month = static_cast<int>(m);
    *day = static_cast<int>(d);
}

bool IsLeap(int y) { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; }

int DaysInMonth(int y, int m) {
    static const int kDays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (m == 2 && IsLeap(y)) return 29;
    return kDays[m - 1];
}

int WeekdayOfCivil(int y, int m, int d) {
    const int64_t z = DaysFromCivil(y, static_cast<unsigned>(m), static_cast<unsigned>(d));
    return static_cast<int>(((z % 7) + 7 + 4) % 7);  // 1970-01-01 = 周四 → 0=周日
}

// 规则日期 → 该年内的 epoch 日（UTC 日零点基准，返回距 1970-01-01 的天数）
int64_t RuleDayOfYearEpoch(const PosixTz::Rule& rule, int year) {
    int month = 1, day = 1;
    switch (rule.kind) {
        case PosixTz::Rule::Kind::kMonthWeekDay: {
            const int first_wd = WeekdayOfCivil(year, rule.month, 1);
            int dom = 1 + ((rule.weekday - first_wd + 7) % 7);  // 首个匹配日
            if (rule.week >= 5) {
                const int dim = DaysInMonth(year, rule.month);
                dom = dim - ((WeekdayOfCivil(year, rule.month, dim) - rule.weekday + 7) % 7);
            } else {
                dom += 7 * (rule.week - 1);
                const int dim = DaysInMonth(year, rule.month);
                if (dom > dim) dom = dim - ((WeekdayOfCivil(year, rule.month, dim) -
                                             rule.weekday + 7) % 7);
            }
            month = rule.month;
            day = dom;
            break;
        }
        case PosixTz::Rule::Kind::kJulianNoLeap: {
            int doy = rule.day_of_year;  // 1..365，不计闰日
            if (IsLeap(year) && doy >= 60) ++doy;
            month = 1;
            day = doy;
            while (day > DaysInMonth(year, month)) {
                day -= DaysInMonth(year, month);
                ++month;
            }
            break;
        }
        case PosixTz::Rule::Kind::kDayOfYear: {
            int doy = rule.day_of_year + 1;  // n: 0..365，Jan1=0
            month = 1;
            day = doy;
            while (day > DaysInMonth(year, month)) {
                day -= DaysInMonth(year, month);
                ++month;
            }
            break;
        }
    }
    return DaysFromCivil(year, static_cast<unsigned>(month), static_cast<unsigned>(day));
}

// ---------- POSIX TZ 文法解析小工具 ----------

bool ParseOffset(const char* s, size_t* pos, int* out_seconds) {
    size_t i = *pos;
    int sign = 1;
    if (s[i] == '+' || s[i] == '-') {
        if (s[i] == '-') sign = -1;
        ++i;
    }
    if (!std::isdigit(static_cast<unsigned char>(s[i]))) return false;
    int hh = 0;
    while (std::isdigit(static_cast<unsigned char>(s[i]))) {
        hh = hh * 10 + (s[i] - '0');
        ++i;
    }
    int mm = 0, ss = 0;
    if (s[i] == ':') {
        ++i;
        if (!std::isdigit(static_cast<unsigned char>(s[i])) ||
            !std::isdigit(static_cast<unsigned char>(s[i + 1]))) {
            return false;
        }
        mm = (s[i] - '0') * 10 + (s[i + 1] - '0');
        i += 2;
        if (s[i] == ':') {
            ++i;
            if (!std::isdigit(static_cast<unsigned char>(s[i])) ||
                !std::isdigit(static_cast<unsigned char>(s[i + 1]))) {
                return false;
            }
            ss = (s[i] - '0') * 10 + (s[i + 1] - '0');
            i += 2;
        }
    }
    if (hh > 24 || mm > 59 || ss > 59) return false;
    *out_seconds = sign * (hh * 3600 + mm * 60 + ss);
    *pos = i;
    return true;
}

bool ParseRule(const char* s, size_t* pos, PosixTz::Rule* out) {
    size_t i = *pos;
    PosixTz::Rule rule;
    if (s[i] == 'J') {
        ++i;
        int n = 0;
        if (!std::isdigit(static_cast<unsigned char>(s[i]))) return false;
        while (std::isdigit(static_cast<unsigned char>(s[i]))) n = n * 10 + (s[i++] - '0');
        if (n < 1 || n > 365) return false;
        rule.kind = PosixTz::Rule::Kind::kJulianNoLeap;
        rule.day_of_year = n;
    } else if (s[i] == 'M') {
        ++i;
        int m = 0;
        if (!std::isdigit(static_cast<unsigned char>(s[i]))) return false;
        while (std::isdigit(static_cast<unsigned char>(s[i]))) m = m * 10 + (s[i++] - '0');
        if (m < 1 || m > 12 || s[i] != '.') return false;
        ++i;
        int w = 0;
        if (!std::isdigit(static_cast<unsigned char>(s[i]))) return false;
        while (std::isdigit(static_cast<unsigned char>(s[i]))) w = w * 10 + (s[i++] - '0');
        if (w < 1 || w > 5 || s[i] != '.') return false;
        ++i;
        int d = 0;
        if (!std::isdigit(static_cast<unsigned char>(s[i]))) return false;
        while (std::isdigit(static_cast<unsigned char>(s[i]))) d = d * 10 + (s[i++] - '0');
        if (d > 6) return false;
        rule.kind = PosixTz::Rule::Kind::kMonthWeekDay;
        rule.month = m;
        rule.week = w;
        rule.weekday = d;
    } else if (std::isdigit(static_cast<unsigned char>(s[i]))) {
        int n = 0;
        while (std::isdigit(static_cast<unsigned char>(s[i]))) n = n * 10 + (s[i++] - '0');
        if (n > 365) return false;
        rule.kind = PosixTz::Rule::Kind::kDayOfYear;
        rule.day_of_year = n;
    } else {
        return false;
    }
    // 可选 /time（可负、可超 24h：如 /26 = 次日 02:00）
    if (s[i] == '/') {
        ++i;
        int sign = 1;
        if (s[i] == '+' || s[i] == '-') {
            if (s[i] == '-') sign = -1;
            ++i;
        }
        int hh = 0;
        if (!std::isdigit(static_cast<unsigned char>(s[i]))) return false;
        while (std::isdigit(static_cast<unsigned char>(s[i]))) hh = hh * 10 + (s[i++] - '0');
        int mm = 0, ss = 0;
        if (s[i] == ':') {
            ++i;
            if (!std::isdigit(static_cast<unsigned char>(s[i])) ||
                !std::isdigit(static_cast<unsigned char>(s[i + 1]))) {
                return false;
            }
            mm = (s[i] - '0') * 10 + (s[i + 1] - '0');
            i += 2;
        }
        if (hh > 167 || mm > 59 || ss > 59) return false;
        rule.time_seconds = sign * (hh * 3600 + mm * 60 + ss);
    }
    *out = rule;
    *pos = i;
    return true;
}

bool ParseName(const char* s, size_t* pos) {
    size_t i = *pos;
    if (s[i] == '<') {
        ++i;
        size_t start = i;
        while (s[i] != '\0' && s[i] != '>') ++i;
        if (s[i] != '>' || i == start) return false;
        *pos = i + 1;
        return true;
    }
    size_t start = i;
    while (std::isalpha(static_cast<unsigned char>(s[i]))) ++i;
    if (i - start < 3) return false;  // POSIX：至少 3 字母
    *pos = i;
    return true;
}

std::string NormalizeName(const std::string& raw) {
    // 去首尾空白；英文侧小写并丢弃空格/连字符/点（"New York" == "newyork"）；
    // 中文（非 ASCII）原样保留，仅去首尾空白。
    size_t b = 0, e = raw.size();
    while (b < e && std::isspace(static_cast<unsigned char>(raw[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(raw[e - 1]))) --e;
    std::string body = raw.substr(b, e - b);
    bool has_ascii_letter = false;
    bool has_non_ascii = false;
    for (char c : body) {
        if (static_cast<unsigned char>(c) > 0x7F) has_non_ascii = true;
        else if (std::isalpha(static_cast<unsigned char>(c))) has_ascii_letter = true;
    }
    if (has_non_ascii && !has_ascii_letter) {
        return body;  // 纯中文：精确匹配
    }
    std::string out;
    for (char c : body) {
        if (std::isspace(static_cast<unsigned char>(c)) || c == '-' || c == '.') continue;
        out += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

bool MatchNormalized(const std::string& normalized, const char* candidate) {
    return NormalizeName(candidate) == normalized;
}

}  // namespace

// ==================== PosixTz ====================

bool PosixTz::Parse(const char* tz_string, PosixTz* out) {
    if (tz_string == nullptr || out == nullptr) return false;
    const std::string s = tz_string;
    if (s.empty()) {
        *out = PosixTz();  // UTC
        return true;
    }
    size_t i = 0;
    if (!ParseName(s.c_str(), &i)) return false;
    PosixTz tz;
    if (!ParseOffset(s.c_str(), &i, &tz.std_offset_seconds)) return false;
    tz.dst_offset_seconds = tz.std_offset_seconds - 3600;  // 缺省快一小时
    if (s[i] == '\0') {
        *out = tz;
        return true;
    }
    // 可选 dst 名 + 可选 dst offset；有名无规则 = DST 永不生效（glibc 同语义）
    size_t save = i;
    bool has_dst_name = false;
    if (ParseName(s.c_str(), &i)) {
        has_dst_name = true;
        if (s[i] != ',' && s[i] != '\0' &&
            !ParseOffset(s.c_str(), &i, &tz.dst_offset_seconds)) {
            return false;
        }
    } else {
        i = save;
    }
    if (s[i] != ',') {
        if (s[i] != '\0') return false;
        *out = tz;  // 无切换规则：has_dst 保持 false
        return true;
    }
    if (!has_dst_name) return false;  // 有规则必须有 dst 名
    ++i;
    if (!ParseRule(s.c_str(), &i, &tz.dst_start)) return false;
    if (s[i] != ',') return false;
    ++i;
    if (!ParseRule(s.c_str(), &i, &tz.dst_end)) return false;
    if (s[i] != '\0') return false;
    tz.has_dst = true;
    *out = tz;
    return true;
}

PosixTz::LocalTime PosixTz::ToLocal(int64_t unix_seconds) const {
    LocalTime lt;
    const auto floor_div = [](int64_t a, int64_t b) {
        return (a >= 0 ? a : a - b + 1) / b;
    };
    const int64_t local_std = unix_seconds - std_offset_seconds;
    int year, month, day;
    CivilFromDays(floor_div(local_std, 86400), &year, &month, &day);
    bool dst = false;
    if (has_dst) {
        // 切换点在 UTC 轴：start 按当地标准时间解释、end 按当地夏令时间解释
        const int64_t start_utc =
            RuleDayOfYearEpoch(dst_start, year) * 86400 + dst_start.time_seconds +
            std_offset_seconds;
        const int64_t end_utc =
            RuleDayOfYearEpoch(dst_end, year) * 86400 + dst_end.time_seconds +
            dst_offset_seconds;
        if (start_utc < end_utc) {
            dst = (unix_seconds >= start_utc && unix_seconds < end_utc);
        } else {
            dst = (unix_seconds >= start_utc || unix_seconds < end_utc);  // 南半球跨年
        }
    }
    const int64_t local = unix_seconds - (dst ? dst_offset_seconds : std_offset_seconds);
    const int64_t days = (local >= 0 ? local : local - 86400 + 1) / 86400;  // floor
    int64_t rem = local - days * 86400;
    CivilFromDays(days, &lt.year, &lt.month, &lt.day);
    lt.hour = static_cast<int>(rem / 3600);
    lt.minute = static_cast<int>((rem % 3600) / 60);
    lt.second = static_cast<int>(rem % 60);
    lt.weekday = static_cast<int>(((days % 7) + 7 + 4) % 7);
    lt.dst = dst;
    return lt;
}

// ==================== 内置城市表（>=30；POSIX TZ 串含 M 规则处理 DST） ====================
//
// 时区规则取各国现行法定时区（2026 视角）：无 DST 国家用纯 offset；有 DST 的用
// POSIX M 规则（EU/US/AU/NZ/IL/EG 等）。以色列"3/23 后周五"等不可精确表达者用
// tzdata 官方近似串（M3.4.4/26）。数据来源：IANA tzdata 规则人工核对。
const WorldCity kWorldCities[] = {
    // 中文名, 英文名, 别名, 纬度, 经度, POSIX TZ
    {"北京", "Beijing", "", 39.90f, 116.41f, "CST-8"},
    {"上海", "Shanghai", "", 31.23f, 121.47f, "CST-8"},
    {"广州", "Guangzhou", "Canton", 23.13f, 113.26f, "CST-8"},
    {"深圳", "Shenzhen", "", 22.54f, 114.06f, "CST-8"},
    {"台北", "Taipei", "", 25.03f, 121.57f, "CST-8"},
    {"香港", "Hong Kong", "HK", 22.32f, 114.17f, "HKT-8"},
    {"东京", "Tokyo", "", 35.68f, 139.69f, "JST-9"},
    {"首尔", "Seoul", "", 37.57f, 126.98f, "KST-9"},
    {"新德里", "New Delhi", "德里,Delhi", 28.61f, 77.21f, "IST-5:30"},
    {"孟买", "Mumbai", "Bombay", 19.08f, 72.88f, "IST-5:30"},
    {"曼谷", "Bangkok", "", 13.76f, 100.50f, "ICT-7"},
    {"河内", "Hanoi", "", 21.03f, 105.85f, "ICT-7"},
    {"雅加达", "Jakarta", "", -6.21f, 106.85f, "WIB-7"},
    {"新加坡", "Singapore", "", 1.35f, 103.82f, "SGT-8"},
    {"吉隆坡", "Kuala Lumpur", "", 3.14f, 101.69f, "MYT-8"},
    {"马尼拉", "Manila", "", 14.60f, 120.98f, "PHT-8"},
    {"迪拜", "Dubai", "", 25.20f, 55.27f, "GST-4"},
    {"利雅得", "Riyadh", "", 24.71f, 46.68f, "AST-3"},
    {"多哈", "Doha", "", 25.29f, 51.53f, "AST-3"},
    {"德黑兰", "Tehran", "", 35.69f, 51.39f, "IRST-3:30"},
    {"卡拉奇", "Karachi", "", 24.86f, 67.01f, "PKT-5"},
    {"伊斯坦布尔", "Istanbul", "", 41.01f, 28.98f, "TRT-3"},
    {"耶路撒冷", "Jerusalem", "", 31.77f, 35.21f, "IST-2IDT,M3.4.4/26,M10.5.0"},
    {"莫斯科", "Moscow", "", 55.76f, 37.62f, "MSK-3"},
    {"圣彼得堡", "Saint Petersburg", "", 59.94f, 30.31f, "MSK-3"},
    {"开罗", "Cairo", "", 30.04f, 31.24f, "EET-2EEST,M4.5.5,M10.5.5"},
    {"内罗毕", "Nairobi", "", -1.29f, 36.82f, "EAT-3"},
    {"约翰内斯堡", "Johannesburg", "", -26.20f, 28.05f, "SAST-2"},
    {"开普敦", "Cape Town", "", -33.92f, 18.42f, "SAST-2"},
    {"拉各斯", "Lagos", "", 6.52f, 3.38f, "WAT-1"},
    {"伦敦", "London", "", 51.51f, -0.13f, "GMT0BST,M3.5.0/1,M10.5.0"},
    {"都柏林", "Dublin", "", 53.35f, -6.26f, "IST-1GMT0,M3.5.0/1,M10.5.0"},
    {"里斯本", "Lisbon", "", 38.72f, -9.14f, "WET0WEST,M3.5.0/1,M10.5.0"},
    {"雷克雅未克", "Reykjavik", "", 64.15f, -21.94f, "GMT0"},
    {"巴黎", "Paris", "", 48.86f, 2.35f, "CET-1CEST,M3.5.0,M10.5.0/3"},
    {"柏林", "Berlin", "", 52.52f, 13.40f, "CET-1CEST,M3.5.0,M10.5.0/3"},
    {"马德里", "Madrid", "", 40.42f, -3.70f, "CET-1CEST,M3.5.0,M10.5.0/3"},
    {"罗马", "Rome", "", 41.90f, 12.50f, "CET-1CEST,M3.5.0,M10.5.0/3"},
    {"阿姆斯特丹", "Amsterdam", "", 52.37f, 4.90f, "CET-1CEST,M3.5.0,M10.5.0/3"},
    {"维也纳", "Vienna", "", 48.21f, 16.37f, "CET-1CEST,M3.5.0,M10.5.0/3"},
    {"布拉格", "Prague", "", 50.08f, 14.44f, "CET-1CEST,M3.5.0,M10.5.0/3"},
    {"华沙", "Warsaw", "", 52.23f, 21.01f, "CET-1CEST,M3.5.0,M10.5.0/3"},
    {"斯德哥尔摩", "Stockholm", "", 59.33f, 18.07f, "CET-1CEST,M3.5.0,M10.5.0/3"},
    {"奥斯陆", "Oslo", "", 59.91f, 10.75f, "CET-1CEST,M3.5.0,M10.5.0/3"},
    {"哥本哈根", "Copenhagen", "", 55.68f, 12.57f, "CET-1CEST,M3.5.0,M10.5.0/3"},
    {"苏黎世", "Zurich", "", 47.38f, 8.54f, "CET-1CEST,M3.5.0,M10.5.0/3"},
    {"赫尔辛基", "Helsinki", "", 60.17f, 24.94f, "EET-2EEST,M3.5.0/3,M10.5.0/4"},
    {"雅典", "Athens", "", 37.98f, 23.73f, "EET-2EEST,M3.5.0/3,M10.5.0/4"},
    {"纽约", "New York", "NYC", 40.71f, -74.01f, "EST5EDT,M3.2.0,M11.1.0"},
    {"波士顿", "Boston", "", 42.36f, -71.06f, "EST5EDT,M3.2.0,M11.1.0"},
    {"华盛顿", "Washington", "DC", 38.91f, -77.04f, "EST5EDT,M3.2.0,M11.1.0"},
    {"多伦多", "Toronto", "", 43.65f, -79.38f, "EST5EDT,M3.2.0,M11.1.0"},
    {"芝加哥", "Chicago", "", 41.88f, -87.63f, "CST6CDT,M3.2.0,M11.1.0"},
    {"休斯敦", "Houston", "", 29.76f, -95.37f, "CST6CDT,M3.2.0,M11.1.0"},
    {"墨西哥城", "Mexico City", "", 19.43f, -99.13f, "CST6"},
    {"丹佛", "Denver", "", 39.74f, -104.99f, "MST7MDT,M3.2.0,M11.1.0"},
    {"凤凰城", "Phoenix", "", 33.45f, -112.07f, "MST7"},
    {"洛杉矶", "Los Angeles", "LA", 34.05f, -118.24f, "PST8PDT,M3.2.0,M11.1.0"},
    {"温哥华", "Vancouver", "", 49.28f, -123.12f, "PST8PDT,M3.2.0,M11.1.0"},
    {"安克雷奇", "Anchorage", "", 61.22f, -149.90f, "AKST9AKDT,M3.2.0,M11.1.0"},
    {"檀香山", "Honolulu", "", 21.31f, -157.86f, "HST10"},
    {"圣保罗", "Sao Paulo", "圣保禄", -23.55f, -46.63f, "BRT-3"},
    {"里约热内卢", "Rio de Janeiro", "里约", -22.91f, -43.17f, "BRT-3"},
    {"布宜诺斯艾利斯", "Buenos Aires", "", -34.60f, -58.38f, "ART-3"},
    {"悉尼", "Sydney", "", -33.87f, 151.21f, "AEST-10AEDT,M10.1.0,M4.1.0/3"},
    {"墨尔本", "Melbourne", "", -37.81f, 144.96f, "AEST-10AEDT,M10.1.0,M4.1.0/3"},
    {"堪培拉", "Canberra", "", -35.28f, 149.13f, "AEST-10AEDT,M10.1.0,M4.1.0/3"},
    {"布里斯班", "Brisbane", "", -27.47f, 153.03f, "AEST-10"},
    {"阿德莱德", "Adelaide", "", -34.93f, 138.60f, "ACST-9:30ACDT,M10.1.0,M4.1.0/3"},
    {"珀斯", "Perth", "", -31.95f, 115.86f, "AWST-8"},
    {"奥克兰", "Auckland", "", -36.85f, 174.76f, "NZST-12NZDT,M9.5.0,M4.1.0/3"},
};
const size_t kWorldCityCount = sizeof(kWorldCities) / sizeof(kWorldCities[0]);

const WorldCity* FindCity(const std::string& name) {
    const std::string q = NormalizeName(name);
    if (q.empty()) return nullptr;
    for (size_t i = 0; i < kWorldCityCount; ++i) {
        const WorldCity& c = kWorldCities[i];
        if (MatchNormalized(q, c.zh)) return &c;
        if (MatchNormalized(q, c.en)) return &c;
        // 别名表（逗号分隔）
        const char* a = c.aliases;
        while (a != nullptr && *a != '\0') {
            const char* comma = std::strchr(a, ',');
            const std::string one =
                (comma != nullptr) ? std::string(a, comma - a) : std::string(a);
            if (MatchNormalized(q, one.c_str())) return &c;
            a = (comma != nullptr) ? comma + 1 : nullptr;
        }
    }
    return nullptr;
}

std::string CityCandidates(const std::string& query) {
    const std::string q = NormalizeName(query);
    std::string hits;
    for (size_t i = 0; i < kWorldCityCount; ++i) {
        const WorldCity& c = kWorldCities[i];
        const std::string zh = c.zh;
        std::string en = c.en;
        for (char& ch : en) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        const bool hit = !q.empty() && (zh.find(query) != std::string::npos ||
                                        zh.find(q) != std::string::npos ||
                                        en.find(q) != std::string::npos);
        if (hit) {
            if (!hits.empty()) hits += "、";
            hits += zh;
        }
    }
    if (!hits.empty()) return hits;
    for (size_t i = 0; i < kWorldCityCount; ++i) {
        if (i > 0) hits += "、";
        hits += kWorldCities[i].zh;
    }
    return hits;
}

MapPoint ProjectLatLon(float lat, float lon) {
    constexpr float kScale = static_cast<float>(kMapWidth) / 360.0f;  // 10/9 px/度
    if (lat > kMapLatTop) lat = kMapLatTop;
    if (lat < kMapLatBottom) lat = kMapLatBottom;
    if (lon < -180.0f) lon = -180.0f;
    if (lon > 180.0f) lon = 180.0f;
    MapPoint p;
    p.x = static_cast<int>(std::lround((lon + 180.0f) * kScale));
    p.y = static_cast<int>(std::lround((kMapLatTop - lat) * kScale));
    if (p.x < 0) p.x = 0;
    if (p.x >= kMapWidth) p.x = kMapWidth - 1;
    if (p.y < 0) p.y = 0;
    if (p.y >= kMapHeight) p.y = kMapHeight - 1;
    return p;
}

// ==================== 昼夜晨昏线与城市日出日落（工单 45） ====================
//
// 太阳位置 = lunar/solar_position（VSOP 截断，与节气引擎同源；精度断言见
// test/host/lunar/solar_position_test.cc）。昼夜分级边界：天顶角 90.833°
// （= 90° + 大气折射 34' + 太阳视半径 16'，与日出日落定义同参）/ 96°（民用
// 晨昏限）。抖动矩阵与 scripts/generate_world_map.py 同款 Bayer 4×4。

namespace {
constexpr double kDegToRad = 0.01745329251994329577;
// cos(90.833°) = −sin(0.833°)；cos(96°)。分级阈值（避免每像素 acos）。
constexpr double kCosZenithDay = -0.0145392;   // cos(90.833°)
constexpr double kCosZenithCivil = -0.1045285; // cos(96°)

// ProjectLatLon 逆变换的度每像素（等距圆柱投影经纬同比例：360°/400px = 0.9）
constexpr float kDegPerPixel = 360.0f / kMapWidth;

// 夜半球 Bayer 4×4 抖动阈值（t = (Bayer值+0.5)/16 ∈ (0,1)；t < 阈值 → 白点）。
// ComposeNightPixel 与 ComposeNightMap 两处共用——单一来源防改一漏一
//（pre-v1.2 清理轮提命名常量，数值与既有实现逐位一致）。
constexpr double kDitherLandCivil = 10.0 / 16.0;  // 陆地·民用晨昏：10/16 白点（0.625）
constexpr double kDitherLandNight = 4.0 / 16.0;   // 陆地·夜：4/16 白点（0.25）
constexpr double kDitherOcean = 1.0 / 16.0;       // 海洋·晨昏/夜：1/16 稀疏白点（0.0625）

// Bayer 4×4 阈值矩阵（与地图资产生成器同一数组，海岸线/夜半球视觉一致）
constexpr int kBayer4[4][4] = {
    {0, 8, 2, 10},
    {12, 4, 14, 6},
    {3, 11, 1, 9},
    {15, 7, 13, 5},
};

// 夜半球像素点状化判定（工单 51 延后项 5：ComposeNightPixel 与 ComposeNightMap
// 内层判定段结构去重——两者仅剩 level 来源差异：逐像素三角 vs 行/列预计算，
// 整形判定单一来源，渲染逐位一致由既有 TestWorldClockNightDitherCompose /
// TestWorldClockComposeNightMap 断言守门）。
// level==0（白天）由调用方直接返回 base 不进本函数；坐标负值经 & 3 落 0..3
// （补码语义，确定性）。
inline uint16_t DitherNightPixel(int x, int y, uint16_t base_pixel, int level) {
    const double t = (kBayer4[y & 3][x & 3] + 0.5) / 16.0;
    if (base_pixel >= 0x8000) {
        // 陆地白 → 点状化：晨昏保留 10/16、夜 4/16（阈值 < n/16 ⇔ Bayer 值 < n）
        return (t < (level == 1 ? kDitherLandCivil : kDitherLandNight)) ? 0xFFFF : 0x0000;
    }
    // 海洋黑 → 晨昏/夜加 1/16 稀疏白点（海洋区昼夜可辨，晨昏线全域清晰）
    return (t < kDitherOcean) ? 0xFFFF : 0x0000;
}
}  // namespace

DayNightState ComputeDayNight(int64_t unix_seconds) {
    const SunPosition sp = SolarPosition::At(unix_seconds);
    DayNightState st;
    st.declination_deg = sp.declination_deg;
    st.subsolar_lon_deg = sp.subsolar_longitude_deg;
    return st;
}

int NightLevelAtLatLon(float lat, float lon, const DayNightState& state) {
    const double phi = lat * kDegToRad;
    const double dec = state.declination_deg * kDegToRad;
    double h = static_cast<double>(lon) - state.subsolar_lon_deg;
    while (h > 180.0) h -= 360.0;
    while (h < -180.0) h += 360.0;
    // cos z = sinφ·sinδ + cosφ·cosδ·cos H（球面天文基本式）
    const double cos_z = std::sin(phi) * std::sin(dec) +
                         std::cos(phi) * std::cos(dec) * std::cos(h * kDegToRad);
    if (cos_z >= kCosZenithDay) return 0;    // z ≤ 90.833° 白天
    if (cos_z >= kCosZenithCivil) return 1;  // 90.833° < z ≤ 96° 民用晨昏
    return 2;                                // z > 96° 夜
}

int NightLevelAtPixel(int x, int y, const DayNightState& state) {
    if (x < 0) x = 0;
    if (x >= kMapWidth) x = kMapWidth - 1;
    if (y < 0) y = 0;
    if (y >= kMapHeight) y = kMapHeight - 1;
    // ProjectLatLon 的逆变换（像素中心）：kDegPerPixel = 360/400 度每像素
    const float lon = (static_cast<float>(x) + 0.5f) * kDegPerPixel - 180.0f;
    const float lat = kMapLatTop - (static_cast<float>(y) + 0.5f) * kDegPerPixel;
    return NightLevelAtLatLon(lat, lon, state);
}

uint16_t ComposeNightPixel(int x, int y, uint16_t base_pixel,
                           const DayNightState& state) {
    const int level = NightLevelAtPixel(x, y, state);
    if (level == 0) {
        return base_pixel;  // 白天：原样
    }
    return DitherNightPixel(x, y, base_pixel, level);
}

void ComposeNightMap(const DayNightState& state, const uint8_t* base_rgb565,
                     uint8_t* out_rgb565, int out_stride_bytes,
                     const MapPoint* markers, int marker_count,
                     int quiet_radius) {
    if (base_rgb565 == nullptr || out_rgb565 == nullptr) return;

    // 行/列预计算：cos z = a_row + b_row × cosh_col（64k 像素仅 ~720 次三角）
    const double dec = state.declination_deg * kDegToRad;
    const double sin_dec = std::sin(dec);
    const double cos_dec = std::cos(dec);
    double cos_h[kMapWidth];
    for (int x = 0; x < kMapWidth; ++x) {
        const float lon = (static_cast<float>(x) + 0.5f) * kDegPerPixel - 180.0f;
        double h = static_cast<double>(lon) - state.subsolar_lon_deg;
        while (h > 180.0) h -= 360.0;
        while (h < -180.0) h += 360.0;
        cos_h[x] = std::cos(h * kDegToRad);
    }

    for (int y = 0; y < kMapHeight; ++y) {
        const float lat = kMapLatTop - (static_cast<float>(y) + 0.5f) * kDegPerPixel;
        const double phi = lat * kDegToRad;
        const double a_row = std::sin(phi) * sin_dec;
        const double b_row = std::cos(phi) * cos_dec;
        const uint8_t* src = base_rgb565 + static_cast<size_t>(y) * kMapWidth * 2;
        uint8_t* dst = out_rgb565 + static_cast<size_t>(y) * out_stride_bytes;
        for (int x = 0; x < kMapWidth; ++x) {
            const uint16_t base_px =
                static_cast<uint16_t>(src[x * 2] | (src[x * 2 + 1] << 8));
            const double cos_z = a_row + b_row * cos_h[x];
            int level;
            if (cos_z >= kCosZenithDay) {
                level = 0;
            } else if (cos_z >= kCosZenithCivil) {
                level = 1;
            } else {
                level = 2;
            }
            uint16_t v = base_px;
            if (level != 0) {
                v = DitherNightPixel(x, y, base_px, level);  // 工单 51 延后项 5：判定段同源
            }
            dst[x * 2] = static_cast<uint8_t>(v & 0xFF);
            dst[x * 2 + 1] = static_cast<uint8_t>(v >> 8);
        }
    }

    // 城市标点静区：半径内恢复 base（白天语义），标点/名称不被夜填充吞没
    if (markers != nullptr && quiet_radius > 0) {
        const int r2 = quiet_radius * quiet_radius;
        for (int m = 0; m < marker_count; ++m) {
            const int cx = markers[m].x;
            const int cy = markers[m].y;
            for (int y = cy - quiet_radius; y <= cy + quiet_radius; ++y) {
                if (y < 0 || y >= kMapHeight) continue;
                const int dy = y - cy;
                for (int x = cx - quiet_radius; x <= cx + quiet_radius; ++x) {
                    if (x < 0 || x >= kMapWidth) continue;
                    const int dx = x - cx;
                    if (dx * dx + dy * dy > r2) continue;
                    const size_t si = (static_cast<size_t>(y) * kMapWidth + x) * 2;
                    uint8_t* dst =
                        out_rgb565 + static_cast<size_t>(y) * out_stride_bytes + x * 2;
                    dst[0] = base_rgb565[si];
                    dst[1] = base_rgb565[si + 1];
                }
            }
        }
    }
}

// ==================== WorldClockModel ====================

const char* const WorldClockModel::kCityKeys[3] = {"clock.city1", "clock.city2",
                                                   "clock.city3"};
const char* const WorldClockModel::kDefaultCities[3] = {"北京", "新德里", "柏林"};

WorldClockModel::WorldClockModel(SettingsStore* store) : store_(store) {
    for (int i = 0; i < 3; ++i) {
        cities_[i] = FindCity(kDefaultCities[i]);
    }
}

void WorldClockModel::Reload() {
    for (int i = 0; i < 3; ++i) {
        const WorldCity* fallback = FindCity(kDefaultCities[i]);
        if (store_ == nullptr) {
            cities_[i] = fallback;
            continue;
        }
        const std::string name =
            store_->GetString(kSettingsNs, kCityKeys[i], kDefaultCities[i]);
        const WorldCity* c = FindCity(name);
        cities_[i] = (c != nullptr) ? c : fallback;  // 未知/残留名回退缺省
    }
}

const WorldCity* WorldClockModel::city(size_t slot) const {
    if (slot >= 3 || cities_[slot] == nullptr) {
        return FindCity(kDefaultCities[0]);
    }
    return cities_[slot];
}

bool WorldClockModel::SetCities(const std::string& c1, const std::string& c2,
                                const std::string& c3, std::string* error) {
    const std::string names[3] = {c1, c2, c3};
    const WorldCity* resolved[3] = {nullptr, nullptr, nullptr};
    for (int i = 0; i < 3; ++i) {
        resolved[i] = FindCity(names[i]);
        if (resolved[i] == nullptr) {
            if (error != nullptr) {
                *error = "未知城市：'" + names[i] + "'。候选：" + CityCandidates(names[i]);
            }
            return false;  // 整体拒绝：不部分写
        }
    }
    if (store_ != nullptr) {
        for (int i = 0; i < 3; ++i) {
            store_->SetString(kSettingsNs, kCityKeys[i], resolved[i]->zh);
        }
    }
    for (int i = 0; i < 3; ++i) {
        cities_[i] = resolved[i];
    }
    return store_ != nullptr;
}

bool WorldClockModel::ParseCityArgs(const std::string& args, std::string out[3],
                                    std::string* error) {
    // 分词（空白），贪心最长匹配归并为恰好 3 个城市（兼容多词英文名）
    std::vector<std::string> tokens;
    size_t i = 0;
    while (i < args.size()) {
        while (i < args.size() && std::isspace(static_cast<unsigned char>(args[i]))) ++i;
        size_t start = i;
        while (i < args.size() && !std::isspace(static_cast<unsigned char>(args[i]))) ++i;
        if (i > start) tokens.push_back(args.substr(start, i - start));
    }
    if (tokens.empty()) {
        if (error != nullptr) *error = "缺少城市参数。用法: clock cities <c1> <c2> <c3>";
        return false;
    }
    size_t t = 0;
    int slot = 0;
    while (t < tokens.size() && slot < 3) {
        int matched = 0;
        for (int span = 3; span >= 1; --span) {
            if (t + span > tokens.size()) continue;
            std::string joined = tokens[t];
            for (int k = 1; k < span; ++k) joined += " " + tokens[t + k];
            if (FindCity(joined) != nullptr) {
                matched = span;
                out[slot++] = joined;
                break;
            }
        }
        if (matched == 0) {
            if (error != nullptr) {
                *error = "未知城市：'" + tokens[t] + "'。候选：" + CityCandidates(tokens[t]);
            }
            return false;
        }
        t += static_cast<size_t>(matched);
    }
    if (slot != 3 || t != tokens.size()) {
        if (error != nullptr) {
            *error = "需要恰好 3 个城市名。用法: clock cities <c1> <c2> <c3>";
        }
        return false;
    }
    return true;
}

PosixTz::LocalTime WorldClockModel::CityLocalTime(const WorldCity& city,
                                                  int64_t unix_seconds) {
    PosixTz tz;
    if (!PosixTz::Parse(city.posix_tz, &tz)) {
        tz = PosixTz();  // 解析失败按 UTC（不崩）
    }
    return tz.ToLocal(unix_seconds);
}

std::string WorldClockModel::FormatTime(const PosixTz::LocalTime& t) {
    char buf[8];
    std::snprintf(buf, sizeof(buf), "%02d:%02d", t.hour, t.minute);
    return buf;
}

std::string WorldClockModel::FormatDate(const PosixTz::LocalTime& t) {
    // 工单 45 R2（用户验收批注）：星期改英文缩写（除城市名外页面全英文化）；
    // 星期表 = home_model.h WeekAbbr 单一来源（pre-v1.2 清理轮去重）
    char buf[24];
    std::snprintf(buf, sizeof(buf), "%02d-%02d %s", t.month, t.day,
                  WeekAbbr(t.weekday % 7));
    return buf;
}

std::string WorldClockModel::FormatUtcOffset(const WorldCity& city,
                                             int64_t unix_seconds) {
    PosixTz tz;
    if (!PosixTz::Parse(city.posix_tz, &tz)) tz = PosixTz();
    const PosixTz::LocalTime lt = tz.ToLocal(unix_seconds);
    const int east_seconds = -(lt.dst ? tz.dst_offset_seconds : tz.std_offset_seconds);
    const int sign = east_seconds < 0 ? -1 : 1;
    const int abs_s = east_seconds * sign;
    char buf[16];
    if ((abs_s % 3600) == 0) {
        std::snprintf(buf, sizeof(buf), "UTC%c%d", sign < 0 ? '-' : '+', abs_s / 3600);
    } else {
        std::snprintf(buf, sizeof(buf), "UTC%c%d:%02d", sign < 0 ? '-' : '+',
                      abs_s / 3600, (abs_s % 3600) / 60);
    }
    return buf;
}

// ---- 工单 45：城市日出日落/昼长 + UTC 行 ----

CitySunInfo WorldClockModel::CitySunInfoFor(const WorldCity& city,
                                            int64_t unix_seconds) {
    CitySunInfo info;
    PosixTz tz;
    if (!PosixTz::Parse(city.posix_tz, &tz)) tz = PosixTz();  // 解析失败按 UTC
    const PosixTz::LocalTime lt = tz.ToLocal(unix_seconds);
    // 当地民用日正午（UTC epoch）作为太阳正午搜索 hint：与真太阳正午偏差
    // ≤ |时区子午线 − 经度|/15° + 均时差（现实时区 ≤ ~3.5h），牛顿迭代必收敛
    // 到"今天"的正午（最近的解）。DST 切换日午夜 ±1h 的 day_secs 近似不影响
    // hint 落点。
    const int64_t day_secs = lt.hour * 3600LL + lt.minute * 60LL + lt.second;
    const int64_t hint = unix_seconds - day_secs + 43200;
    const SolarPosition::SunTimes st =
        SolarPosition::SunTimesForDay(city.lat, city.lon, hint);
    info.valid = true;
    if (st.kind == SolarPosition::DayLight::kPolarDay) {
        info.polar_day = true;
        info.day_length_minute = 1440;
        return info;
    }
    if (st.kind == SolarPosition::DayLight::kPolarNight) {
        info.polar_night = true;
        info.day_length_minute = 0;
        return info;
    }
    // 升降时刻 → 当地墙钟（PosixTz 换算，DST 正确；与城市行时间同一口径）
    const PosixTz::LocalTime sr = tz.ToLocal(st.sunrise_unix);
    const PosixTz::LocalTime ss = tz.ToLocal(st.sunset_unix);
    info.sunrise_minute = sr.hour * 60 + sr.minute;
    info.sunset_minute = ss.hour * 60 + ss.minute;
    info.day_length_minute =
        static_cast<int>(std::lround(st.day_length_hours * 60.0));
    return info;
}

std::string WorldClockModel::FormatSunrise(const CitySunInfo& info) {
    if (!info.valid || info.polar_day || info.polar_night) return "";
    // 钳位到墙钟值域（0..1439 分）：unsigned 取模后 GCC 可证 %02u 恒 2 字符，
    // 消 -Werror=format-truncation（设备构建 xtensa 工具链）
    const unsigned m = static_cast<unsigned>(info.sunrise_minute) % 1440u;
    char buf[8];
    std::snprintf(buf, sizeof(buf), "%02u:%02u", m / 60, m % 60);
    return buf;
}

std::string WorldClockModel::FormatSunset(const CitySunInfo& info) {
    if (!info.valid || info.polar_day || info.polar_night) return "";
    const unsigned m = static_cast<unsigned>(info.sunset_minute) % 1440u;
    char buf[8];
    std::snprintf(buf, sizeof(buf), "%02u:%02u", m / 60, m % 60);
    return buf;
}

std::string WorldClockModel::FormatSunSpan(const CitySunInfo& info) {
    if (!info.valid) return "--";
    if (info.polar_day) return "POLAR DAY";
    if (info.polar_night) return "POLAR NIGHT";
    return "";  // 正常态：出/落图标+数字两组合，无整行兜底文案
}

std::string WorldClockModel::FormatDayLength(const CitySunInfo& info) {
    if (!info.valid) return "--";
    const unsigned dl = static_cast<unsigned>(info.day_length_minute) % 1441u;
    char buf[8];
    std::snprintf(buf, sizeof(buf), "%02u:%02u", dl / 60, dl % 60);
    return buf;
}

std::string WorldClockModel::FormatUtcLine(int64_t unix_seconds) {
    // 工单 45 R2（用户批注）：星期英文缩写（与 FormatDate 同款）；
    // 星期表 = home_model.h WeekAbbr 单一来源（pre-v1.2 清理轮去重）
    const PosixTz utc;  // 空规则 = UTC0
    const PosixTz::LocalTime t = utc.ToLocal(unix_seconds);
    char buf[40];
    std::snprintf(buf, sizeof(buf), "%02d:%02d %02d-%02d %s", t.hour, t.minute,
                  t.month, t.day, WeekAbbr(t.weekday % 7));
    return buf;
}

}  // namespace rlcd_ui
