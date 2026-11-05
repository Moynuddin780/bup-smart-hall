#include "services/movement.hpp"

#include <algorithm>
#include <cmath>

#include "app/objects.hpp"
#include "core/config.hpp"
#include "services/constants.hpp"
#include "services/settings.hpp"

namespace movement {

using models::MovementLog;
using view::Dict;
using view::Value;

std::map<int64_t, MovementLog> last_direction_map(const std::string& hall) {
    std::map<int64_t, MovementLog> out;
    db::each("SELECT m.* FROM movement_logs m JOIN (SELECT user_id, MAX(id) AS mid FROM movement_logs WHERE hall = ? "
             "GROUP BY user_id) latest ON m.id = latest.mid",
             {hall}, [&](const db::Row& r) {
                 auto l = MovementLog::from_row(r);
                 out[l.user_id] = l;
             });
    return out;
}

std::vector<MovementLog> inside_list(const std::string& hall) {
    std::vector<std::pair<std::string, MovementLog>> rows;
    for (auto& [uid, l] : last_direction_map(hall)) {
        if (l.direction != "in") continue;
        auto u = app::obj::cached_user(uid);
        rows.emplace_back(u ? u->full_name : "", l);
    }
    std::stable_sort(rows.begin(), rows.end(), [](auto& a, auto& b) { return a.first < b.first; });
    std::vector<MovementLog> out;
    for (auto& [_, l] : rows) out.push_back(l);
    return out;
}

Value HallStats::value() const {
    return Dict::make({{"total", total}, {"currently_in", currently_in}, {"today_in", today_in}, {"today_out", today_out}});
}

HallStats hall_stats(const std::string& hall) {
    HallStats s;
    auto start = core::DateTime::combine(core::now().date, core::Time{});
    db::each("SELECT direction, COUNT(id) FROM movement_logs WHERE hall = ? AND timestamp >= ? GROUP BY direction",
             {hall, start}, [&](const db::Row& r) {
                 if (r.s(0) == "in") s.today_in = r.i(1);
                 else if (r.s(0) == "out") s.today_out = r.i(1);
             });
    s.total = db::scalar_int("SELECT COUNT(*) FROM student_profiles s JOIN users u ON s.user_id = u.id WHERE s.hall = ? AND u.is_active = 1",
                             {hall});
    for (auto& [_, l] : last_direction_map(hall)) s.currently_in += l.direction == "in";
    return s;
}

int late_hour() { return settings::get_int("late_hour", core::config().default_late_hour); }

MovementLog add_log(const models::User& user, const std::string& hall, const std::string& direction,
                    std::optional<core::DateTime> at_in, std::optional<double> confidence, const std::string& method,
                    std::optional<std::string> logged_by) {
    auto at = at_in ? *at_in : core::now();
    MovementLog log;
    log.user_id = user.id;
    log.hall = hall;
    log.direction = direction;
    log.timestamp = at;
    log.confidence = confidence;
    log.method = method;
    log.logged_by = logged_by;
    db::Transaction tx;
    models::insert(log);
    int lh = late_hour();
    if (at.time.hour >= lh || at.time.hour < 5) {
        std::string verb = direction == "in" ? "entered" : "left";
        models::Alert a;
        a.hall = hall;
        a.level = direction == "out" ? "danger" : "warning";
        a.user_id = user.id;
        a.title = std::string("Late-night ") + (direction == "out" ? "exit" : "entry") + ": " + user.full_name;
        a.message = user.full_name + " (" + user.username + ") " + verb + " " + consts::hall(hall)->name + " at " +
                    core::strftime(at, "%I:%M %p") + " — after the " + std::to_string(lh) + ":00 curfew.";
        a.created_at = at;
        models::insert(a);
    }
    tx.commit();
    return log;
}

std::optional<core::TimeDelta> away_duration(int64_t user_id, const std::string& hall) {
    auto last = db::one<MovementLog>("SELECT * FROM movement_logs WHERE user_id = ? AND hall = ? ORDER BY id DESC LIMIT 1",
                                     {user_id, hall}, MovementLog::from_row);
    if (last && last->direction == "out") return core::now() - last->timestamp;
    return std::nullopt;
}

std::string fmt_delta(const std::optional<core::TimeDelta>& td) {
    if (!td) return "";
    int64_t mins = static_cast<int64_t>(std::floor(td->total_seconds() / 60.0));
    if (mins < 60) return std::to_string(mins) + " min";
    int64_t hours = mins / 60;
    if (hours < 48) return std::to_string(hours) + " h " + std::to_string(mins % 60) + " m";
    return std::to_string(hours / 24) + " days";
}

std::vector<MovementLog> recent(const std::vector<std::string>& halls, int limit) {
    if (halls.empty()) return {};
    db::Params p;
    for (auto& h : halls) p.emplace_back(h);
    p.emplace_back(limit);
    return db::all<MovementLog>("SELECT * FROM movement_logs WHERE hall IN (" + db::placeholders(halls.size()) +
                                    ") ORDER BY timestamp DESC LIMIT ?",
                                p, MovementLog::from_row);
}

Value daily_series(const std::string& hall, int days) {
    core::Date today = core::now().date;
    auto start = core::DateTime::combine(today.add_days(-(days - 1)), core::Time{});
    std::map<std::pair<std::string, std::string>, int64_t> m;
    db::each("SELECT date(timestamp), direction, COUNT(*) FROM movement_logs WHERE hall = ? AND timestamp >= ? "
             "GROUP BY date(timestamp), direction",
             {hall, start}, [&](const db::Row& r) { m[{r.s(0), r.s(1)}] = r.i(2); });
    Value::List out;
    for (int i = 0; i < days; ++i) {
        core::Date d = today.add_days(-(days - 1 - i));
        out.push_back(Dict::make({{"date", core::strftime(d, "%a %d")}, {"in", m[{d.iso(), "in"}]}, {"out", m[{d.iso(), "out"}]}}));
    }
    return Value(std::move(out));
}

}  // namespace movement
