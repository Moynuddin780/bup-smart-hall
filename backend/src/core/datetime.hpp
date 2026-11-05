// Naive local dates and times with Python `datetime` semantics (what the database stores).
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace core {

struct TimeDelta {
    int64_t us = 0;
    static TimeDelta seconds(double s) { return {static_cast<int64_t>(s * 1'000'000.0)}; }
    static TimeDelta minutes(int64_t m) { return {m * 60'000'000LL}; }
    static TimeDelta hours(int64_t h) { return {h * 3'600'000'000LL}; }
    static TimeDelta days(int64_t d) { return {d * 86'400'000'000LL}; }
    double total_seconds() const { return static_cast<double>(us) / 1e6; }
    int64_t whole_days() const;       // Python timedelta.days (floor)
    auto operator<=>(const TimeDelta&) const = default;
    TimeDelta operator-() const { return {-us}; }
    TimeDelta operator+(TimeDelta o) const { return {us + o.us}; }
    TimeDelta operator-(TimeDelta o) const { return {us - o.us}; }
};

struct Date {
    int year = 1970, month = 1, day = 1;
    static Date from_days(int64_t days_since_epoch);
    int64_t days() const;                       // days since 1970-01-01
    Date add_days(int64_t n) const { return from_days(days() + n); }
    int weekday() const;                        // Monday = 0 (Python)
    Date first_of_month() const { return {year, month, 1}; }
    Date next_month() const;                    // first day of the following month
    int days_in_month() const;
    std::string iso() const;                    // YYYY-MM-DD
    static std::optional<Date> parse(std::string_view s);   // strict YYYY-MM-DD (fromisoformat)
    static bool valid(int y, int m, int d);
    auto operator<=>(const Date&) const = default;
    TimeDelta operator-(const Date& o) const { return TimeDelta::days(days() - o.days()); }
};

struct Time {
    int hour = 0, minute = 0, second = 0, micro = 0;
    int64_t micros_of_day() const { return ((hour * 60LL + minute) * 60 + second) * 1'000'000LL + micro; }
    static Time from_micros(int64_t us);
    std::string iso() const;                    // HH:MM:SS[.ffffff]
    static std::optional<Time> parse_hm(std::string_view s);   // "HH:MM"
    auto operator<=>(const Time&) const = default;
};

struct DateTime {
    Date date;
    Time time;
    static DateTime combine(Date d, Time t) { return {d, t}; }
    static DateTime from_micros(int64_t us_since_epoch);
    int64_t micros() const { return date.days() * 86'400'000'000LL + time.micros_of_day(); }
    std::string iso() const;                    // Python isoformat(): YYYY-MM-DDTHH:MM:SS[.ffffff]
    std::string db() const;                     // SQLAlchemy SQLite storage: YYYY-MM-DD HH:MM:SS.ffffff
    static std::optional<DateTime> parse(std::string_view s);  // db format, ISO 'T', optional micros
    auto operator<=>(const DateTime& o) const { return micros() <=> o.micros(); }
    bool operator==(const DateTime& o) const { return micros() == o.micros(); }
    DateTime operator+(TimeDelta d) const { return from_micros(micros() + d.us); }
    DateTime operator-(TimeDelta d) const { return from_micros(micros() - d.us); }
    TimeDelta operator-(const DateTime& o) const { return {micros() - o.micros()}; }
};

// Python-compatible strftime (C locale): %a %A %b %B %d %m %y %Y %H %I %M %S %p %f %j %Z %z %%
std::string strftime(const DateTime& dt, std::string_view fmt);
std::string strftime(const Date& d, std::string_view fmt);
std::string strftime(const Time& t, std::string_view fmt);

// ── clock ────────────────────────────────────────────────────────────────────
// Local wall-clock time. Tests can pin it (SMARTHALL_TESTING only) through set_fake_now.
DateTime now();
inline Date today() { return now().date; }
DateTime real_now();
void set_fake_now(std::optional<DateTime> t);

}  // namespace core
