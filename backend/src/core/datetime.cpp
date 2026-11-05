#include "core/datetime.hpp"

#include <atomic>
#include <cstdio>
#include <ctime>
#include <mutex>

namespace core {

namespace {
const char* kDayAbbr[] = {"Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"};
const char* kDayFull[] = {"Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday", "Sunday"};
const char* kMonAbbr[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
const char* kMonFull[] = {"January", "February", "March", "April", "May", "June",
                          "July", "August", "September", "October", "November", "December"};

int64_t floordiv(int64_t a, int64_t b) { return a / b - ((a % b != 0) && ((a < 0) != (b < 0))); }

bool is_leap(int y) { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; }

bool parse_int(std::string_view s, size_t pos, size_t len, int& out) {
    if (pos + len > s.size()) return false;
    int v = 0;
    for (size_t i = pos; i < pos + len; ++i) {
        if (s[i] < '0' || s[i] > '9') return false;
        v = v * 10 + (s[i] - '0');
    }
    out = v;
    return true;
}

std::mutex g_fake_mu;
std::optional<DateTime> g_fake;
std::atomic<bool> g_has_fake{false};
}  // namespace

int64_t TimeDelta::whole_days() const { return floordiv(us, 86'400'000'000LL); }

// Howard Hinnant's civil-from-days / days-from-civil
Date Date::from_days(int64_t z) {
    z += 719468;
    const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = static_cast<unsigned>(z - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const int64_t y = static_cast<int64_t>(yoe) + era * 400;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    const unsigned d = doy - (153 * mp + 2) / 5 + 1;
    const unsigned m = mp < 10 ? mp + 3 : mp - 9;
    return {static_cast<int>(y + (m <= 2)), static_cast<int>(m), static_cast<int>(d)};
}

int64_t Date::days() const {
    const int64_t y = year - (month <= 2);
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);
    const unsigned mp = static_cast<unsigned>(month > 2 ? month - 3 : month + 9);
    const unsigned doy = (153 * mp + 2) / 5 + static_cast<unsigned>(day) - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + static_cast<int64_t>(doe) - 719468;
}

int Date::weekday() const {
    // 1970-01-01 was a Thursday (Python weekday 3)
    return static_cast<int>(((days() % 7) + 7 + 3) % 7);
}

int Date::days_in_month() const {
    static const int dm[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    return month == 2 && is_leap(year) ? 29 : dm[month - 1];
}

Date Date::next_month() const { return month == 12 ? Date{year + 1, 1, 1} : Date{year, month + 1, 1}; }

bool Date::valid(int y, int m, int d) {
    if (y < 1 || y > 9999 || m < 1 || m > 12 || d < 1) return false;
    return d <= Date{y, m, 1}.days_in_month();
}

std::string Date::iso() const {
    char buf[16];
    std::snprintf(buf, sizeof buf, "%04d-%02d-%02d", year, month, day);
    return buf;
}

std::optional<Date> Date::parse(std::string_view s) {
    int y, m, d;
    if (s.size() != 10 || s[4] != '-' || s[7] != '-') return std::nullopt;
    if (!parse_int(s, 0, 4, y) || !parse_int(s, 5, 2, m) || !parse_int(s, 8, 2, d)) return std::nullopt;
    if (!valid(y, m, d)) return std::nullopt;
    return Date{y, m, d};
}

Time Time::from_micros(int64_t us) {
    Time t;
    t.micro = static_cast<int>(us % 1'000'000);
    int64_t s = us / 1'000'000;
    t.second = static_cast<int>(s % 60);
    t.minute = static_cast<int>((s / 60) % 60);
    t.hour = static_cast<int>(s / 3600);
    return t;
}

std::string Time::iso() const {
    char buf[32];
    if (micro)
        std::snprintf(buf, sizeof buf, "%02d:%02d:%02d.%06d", hour, minute, second, micro);
    else
        std::snprintf(buf, sizeof buf, "%02d:%02d:%02d", hour, minute, second);
    return buf;
}

std::optional<Time> Time::parse_hm(std::string_view s) {
    // Python: h, m = s.split(':'); time(int(h), int(m))
    auto colon = s.find(':');
    if (colon == std::string_view::npos || s.find(':', colon + 1) != std::string_view::npos) return std::nullopt;
    auto num = [](std::string_view v, int& out) {
        while (!v.empty() && (v.front() == ' ')) v.remove_prefix(1);
        while (!v.empty() && (v.back() == ' ')) v.remove_suffix(1);
        if (v.empty() || v.size() > 4) return false;
        int x = 0;
        for (char c : v) {
            if (c < '0' || c > '9') return false;
            x = x * 10 + (c - '0');
        }
        out = x;
        return true;
    };
    int h, m;
    if (!num(s.substr(0, colon), h) || !num(s.substr(colon + 1), m)) return std::nullopt;
    if (h > 23 || m > 59) return std::nullopt;
    return Time{h, m, 0, 0};
}

DateTime DateTime::from_micros(int64_t us) {
    int64_t days = floordiv(us, 86'400'000'000LL);
    int64_t rem = us - days * 86'400'000'000LL;
    return {Date::from_days(days), Time::from_micros(rem)};
}

std::string DateTime::iso() const { return date.iso() + "T" + time.iso(); }

std::string DateTime::db() const {
    char buf[40];
    std::snprintf(buf, sizeof buf, "%04d-%02d-%02d %02d:%02d:%02d.%06d", date.year, date.month, date.day,
                  time.hour, time.minute, time.second, time.micro);
    return buf;
}

std::optional<DateTime> DateTime::parse(std::string_view s) {
    if (s.size() < 10) return std::nullopt;
    auto d = Date::parse(s.substr(0, 10));
    if (!d) return std::nullopt;
    if (s.size() == 10) return DateTime{*d, {}};
    if (s[10] != ' ' && s[10] != 'T') return std::nullopt;
    int h = 0, mi = 0, se = 0, us = 0;
    if (!parse_int(s, 11, 2, h) || s.size() < 16 || s[13] != ':' || !parse_int(s, 14, 2, mi)) return std::nullopt;
    size_t pos = 16;
    if (s.size() > pos && s[pos] == ':') {
        if (!parse_int(s, pos + 1, 2, se)) return std::nullopt;
        pos += 3;
        if (s.size() > pos && s[pos] == '.') {
            size_t start = ++pos;
            int digits = 0;
            while (pos < s.size() && s[pos] >= '0' && s[pos] <= '9') {
                if (digits < 6) {
                    us = us * 10 + (s[pos] - '0');
                    ++digits;
                }
                ++pos;
            }
            if (pos == start) return std::nullopt;
            while (digits++ < 6) us *= 10;
        }
    }
    if (h > 23 || mi > 59 || se > 59) return std::nullopt;
    return DateTime{*d, Time{h, mi, se, us}};
}

namespace {
std::string format_impl(const Date& d, const Time& t, std::string_view fmt) {
    std::string out;
    out.reserve(fmt.size() + 16);
    char buf[16];
    for (size_t i = 0; i < fmt.size(); ++i) {
        char c = fmt[i];
        if (c != '%' || i + 1 >= fmt.size()) {
            out += c;
            continue;
        }
        char f = fmt[++i];
        switch (f) {
            case 'a': out += kDayAbbr[d.weekday()]; break;
            case 'A': out += kDayFull[d.weekday()]; break;
            case 'b': case 'h': out += kMonAbbr[d.month - 1]; break;
            case 'B': out += kMonFull[d.month - 1]; break;
            case 'd': std::snprintf(buf, sizeof buf, "%02d", d.day); out += buf; break;
            case 'e': std::snprintf(buf, sizeof buf, "%2d", d.day); out += buf; break;
            case 'm': std::snprintf(buf, sizeof buf, "%02d", d.month); out += buf; break;
            case 'y': std::snprintf(buf, sizeof buf, "%02d", d.year % 100); out += buf; break;
            case 'Y': std::snprintf(buf, sizeof buf, "%d", d.year); out += buf; break;
            case 'H': std::snprintf(buf, sizeof buf, "%02d", t.hour); out += buf; break;
            case 'I': std::snprintf(buf, sizeof buf, "%02d", t.hour % 12 == 0 ? 12 : t.hour % 12); out += buf; break;
            case 'M': std::snprintf(buf, sizeof buf, "%02d", t.minute); out += buf; break;
            case 'S': std::snprintf(buf, sizeof buf, "%02d", t.second); out += buf; break;
            case 'f': std::snprintf(buf, sizeof buf, "%06d", t.micro); out += buf; break;
            case 'p': out += t.hour < 12 ? "AM" : "PM"; break;
            case 'j': {
                int doy = static_cast<int>(d.days() - Date{d.year, 1, 1}.days()) + 1;
                std::snprintf(buf, sizeof buf, "%03d", doy);
                out += buf;
                break;
            }
            case 'w': out += std::to_string((d.weekday() + 1) % 7); break;
            case 'u': out += std::to_string(d.weekday() + 1); break;
            case 'Z': case 'z': break;
            case '%': out += '%'; break;
            default: out += '%'; out += f; break;
        }
    }
    return out;
}
}  // namespace

std::string strftime(const DateTime& dt, std::string_view fmt) { return format_impl(dt.date, dt.time, fmt); }
std::string strftime(const Date& d, std::string_view fmt) { return format_impl(d, Time{}, fmt); }
std::string strftime(const Time& t, std::string_view fmt) { return format_impl(Date{1900, 1, 1}, t, fmt); }

DateTime real_now() {
    timespec ts{};
    clock_gettime(CLOCK_REALTIME, &ts);
    tm lt{};
    localtime_r(&ts.tv_sec, &lt);
    return DateTime{Date{lt.tm_year + 1900, lt.tm_mon + 1, lt.tm_mday},
                    Time{lt.tm_hour, lt.tm_min, lt.tm_sec, static_cast<int>(ts.tv_nsec / 1000)}};
}

DateTime now() {
    if (g_has_fake.load(std::memory_order_acquire)) {
        std::lock_guard lk(g_fake_mu);
        if (g_fake) return *g_fake;
    }
    return real_now();
}

void set_fake_now(std::optional<DateTime> t) {
    std::lock_guard lk(g_fake_mu);
    g_fake = t;
    g_has_fake.store(t.has_value(), std::memory_order_release);
}

}  // namespace core
