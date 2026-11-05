#include "services/meals.hpp"

#include <cmath>

#include "app/objects.hpp"
#include "core/config.hpp"
#include "core/strings.hpp"
#include "services/constants.hpp"
#include "services/settings.hpp"

namespace meals {

using models::DiningVisit;
using models::MealPreference;
using models::MealRecord;
using view::Dict;
using view::Value;

namespace {
const char* kEligible =
    "SELECT u.id FROM users u JOIN student_profiles s ON s.user_id = u.id "
    "WHERE u.role = 'student' AND u.is_active = 1 AND s.meal_enabled = 1 AND s.hall = ?";

std::string strip_leading_zero(std::string s) {
    size_t i = 0;
    while (i < s.size() && s[i] == '0') ++i;
    return s.substr(i);
}

std::optional<MealPreference> pref_row(int64_t uid, const Date& d) {
    return db::one<MealPreference>("SELECT * FROM meal_preferences WHERE user_id = ? AND date = ?", {uid, d},
                                   MealPreference::from_row);
}
}  // namespace

// ── settings ─────────────────────────────────────────────────────────────────
std::vector<Window> get_schedule() {
    const auto& dflt = core::config().default_meal_schedule;
    auto raw = settings::get("meal_schedule");
    std::vector<Window> out;
    for (auto& k : consts::meal_keys()) {
        std::string s = dflt.at(k).start, e = dflt.at(k).end;
        if (raw && raw->is_object() && raw->contains(k) && (*raw)[k].is_object() && !(*raw)[k].empty()) {
            s = (*raw)[k].value("start", s);
            e = (*raw)[k].value("end", e);
        }
        out.push_back({k, Time::parse_hm(s).value_or(Time{}), Time::parse_hm(e).value_or(Time{})});
    }
    return out;
}

int get_cutoff_hour() { return settings::get_int("cutoff_hour", core::config().default_cutoff_hour); }
int get_grace_minutes() { return settings::get_int("service_grace_min", core::config().default_service_grace_min); }

Value schedule_display() {
    Value::List rows;
    for (auto& w : get_schedule()) {
        const auto* m = consts::meal(w.key);
        rows.push_back(Dict::make({
            {"label", m->label}, {"emoji", m->emoji}, {"icon", m->icon}, {"key", w.key},
            {"start", core::strftime(w.start, "%H:%M")}, {"end", core::strftime(w.end, "%H:%M")},
            {"range", strip_leading_zero(core::strftime(w.start, "%I:%M %p")) + " – " +
                          strip_leading_zero(core::strftime(w.end, "%I:%M %p"))},
        }));
    }
    return Value(std::move(rows));
}

// ── time helpers ─────────────────────────────────────────────────────────────
DateTime now() { return core::now(); }

std::optional<std::string> current_meal(std::optional<DateTime> at) {
    Time t = (at ? *at : now()).time;
    for (auto& w : get_schedule())
        if (w.start <= t && t <= w.end) return w.key;
    return std::nullopt;
}

std::optional<std::string> serviceable_meal(std::optional<DateTime> at) {
    DateTime a = at ? *at : now();
    auto g = core::TimeDelta::minutes(get_grace_minutes());
    for (auto& w : get_schedule()) {
        DateTime start = DateTime::combine(a.date, w.start) - g;
        DateTime end = DateTime::combine(a.date, w.end) + g;
        if (start <= a && a <= end) return w.key;
    }
    return std::nullopt;
}

std::pair<std::optional<std::string>, std::optional<DateTime>> next_meal(std::optional<DateTime> at) {
    DateTime a = at ? *at : now();
    auto sch = get_schedule();
    for (int off = 0; off < 2; ++off) {
        Date d = a.date.add_days(off);
        for (auto& w : sch) {
            DateTime start = DateTime::combine(d, w.start);
            if (start > a) return {w.key, start};
        }
    }
    return {std::nullopt, std::nullopt};
}

DateTime cutoff_for(const Date& d) { return DateTime::combine(d, Time{get_cutoff_hour(), 0, 0, 0}); }
bool is_locked(const Date& d, std::optional<DateTime> at) { return (at ? *at : now()) >= cutoff_for(d); }

Date first_editable_date(std::optional<DateTime> at) {
    DateTime a = at ? *at : now();
    return a < cutoff_for(a.date) ? a.date : a.date.add_days(1);
}

std::vector<Date> planning_dates(std::optional<DateTime> at) {
    DateTime a = at ? *at : now();
    std::vector<Date> out;
    for (int i = 0; i <= core::config().plan_days_ahead; ++i) out.push_back(a.date.add_days(i));
    return out;
}

// ── preferences ──────────────────────────────────────────────────────────────
PrefMap get_pref_map(int64_t user_id, const std::vector<Date>& dates) {
    PrefMap out;
    db::Params p{user_id};
    for (auto& d : dates) p.emplace_back(d);
    std::map<Date, MealPreference> rows;
    if (!dates.empty())
        db::each("SELECT * FROM meal_preferences WHERE user_id = ? AND date IN (" + db::placeholders(dates.size()) + ")", p,
                 [&](const db::Row& r) {
                     auto m = MealPreference::from_row(r);
                     rows[m.date] = m;
                 });
    for (auto& d : dates) {
        auto it = rows.find(d);
        for (auto& k : consts::meal_keys()) out[d][k] = it == rows.end() ? true : it->second.get(k);
    }
    return out;
}

bool has_meal_on(int64_t user_id, const Date& d, const std::string& meal) {
    auto r = pref_row(user_id, d);
    return !r || r->get(meal);
}

std::pair<bool, std::string> set_pref(int64_t user_id, const Date& d, const std::string& meal, bool value,
                                      std::optional<int64_t> actor_id, bool enforce_cutoff, int max_ahead) {
    if (max_ahead <= 0) max_ahead = core::config().plan_days_ahead;
    if (!consts::is_meal(meal)) return {false, "Invalid meal."};
    if (enforce_cutoff && is_locked(d))
        return {false, "Meals for " + core::strftime(d, "%d %b") + " are locked (deadline was " +
                           core::strftime(cutoff_for(d), "%d %b, %I:%M %p") + ")."};
    if (enforce_cutoff && d > now().date.add_days(max_ahead))
        return {false, "You can only plan " + std::to_string(max_ahead) + " days ahead."};
    for (int attempt = 0; attempt < 2; ++attempt) {
        auto r = pref_row(user_id, d);
        MealPreference m = r ? *r : MealPreference{};
        if (!r) {
            m.user_id = user_id;
            m.date = d;
        }
        m.set(meal, value);
        m.updated_by = actor_id;
        try {
            models::save(m);
            return {true, "Saved."};
        } catch (const db::ConstraintError&) {
            continue;   // created by a parallel request a moment ago — update it instead
        }
    }
    return {false, "Could not save — please try again."};
}

std::pair<int, int> set_range(int64_t user_id, const Date& start, const Date& end, const std::vector<std::string>& ms,
                              bool value, std::optional<int64_t> actor_id, bool enforce_cutoff, int max_ahead) {
    int changed = 0, skipped = 0;
    for (Date d = start; d <= end; d = d.add_days(1)) {
        for (auto& m : ms) {
            auto [ok, _] = set_pref(user_id, d, m, value, actor_id, enforce_cutoff, max_ahead);
            changed += ok;
            skipped += !ok;
        }
    }
    return {changed, skipped};
}

// ── counts ───────────────────────────────────────────────────────────────────
std::map<std::string, int64_t> planned_counts(const std::string& hall, const Date& d) {
    int64_t total = db::scalar_int(std::string("SELECT COUNT(*) FROM (") + kEligible + ")", {hall});
    std::map<std::string, int64_t> off{{"breakfast", 0}, {"lunch", 0}, {"dinner", 0}};
    db::each(std::string("SELECT SUM(breakfast = 0), SUM(lunch = 0), SUM(dinner = 0) FROM meal_preferences "
                         "WHERE date = ? AND user_id IN (") + kEligible + ")",
             {d, hall}, [&](const db::Row& r) {
                 off["breakfast"] = r.null(0) ? 0 : r.i(0);
                 off["lunch"] = r.null(1) ? 0 : r.i(1);
                 off["dinner"] = r.null(2) ? 0 : r.i(2);
             });
    std::map<std::string, int64_t> out;
    for (auto& k : consts::meal_keys()) out[k] = total - off[k];
    out["_total"] = total;
    return out;
}

const MealSummary& DaySummary::meal(const std::string& key) const {
    for (auto& m : meals)
        if (m.key == key) return m;
    return meals.front();
}

Value DaySummary::value() const {
    Value::List ms;
    for (auto& m : meals)
        ms.push_back(Dict::make({{"label", m.label}, {"emoji", m.emoji}, {"icon", m.icon}, {"key", m.key},
                                 {"start", m.start}, {"end", m.end}, {"range", m.range}, {"planned", m.planned},
                                 {"served", m.served}, {"extra", m.extra}, {"seen", m.seen}, {"no_meal", m.no_meal},
                                 {"remaining", m.remaining}, {"pct", m.pct}}));
    return Dict::make({{"hall", hall}, {"date", date}, {"locked", locked}, {"cutoff", cutoff}, {"students", students},
                       {"meals", Value(std::move(ms))}});
}

DaySummary day_summary(const std::string& hall, const Date& d) {
    auto planned = planned_counts(hall, d);
    std::map<std::string, std::pair<int64_t, int64_t>> served, seen;   // (served, extra) / (seen, no_meal)
    db::each("SELECT meal_type, entitled, COUNT(id) FROM meal_records WHERE hall = ? AND date = ? GROUP BY meal_type, entitled",
             {hall, d}, [&](const db::Row& r) {
                 auto& s = served[r.s(0)];
                 (r.i(1) ? s.first : s.second) += r.i(2);
             });
    db::each("SELECT meal_type, entitled, COUNT(id) FROM dining_visits WHERE hall = ? AND date = ? GROUP BY meal_type, entitled",
             {hall, d}, [&](const db::Row& r) {
                 auto& s = seen[r.s(0)];
                 s.first += r.i(2);
                 if (!r.i(1)) s.second += r.i(2);
             });
    DaySummary out;
    out.hall = hall;
    out.date = d;
    out.locked = is_locked(d);
    out.cutoff = cutoff_for(d);
    out.students = planned["_total"];
    auto display = schedule_display();
    for (auto& row : display.items()) {
        const auto& rd = *row.dict();
        MealSummary m;
        m.key = rd.find("key")->str();
        m.label = rd.find("label")->str();
        m.emoji = rd.find("emoji")->str();
        m.icon = rd.find("icon")->str();
        m.start = rd.find("start")->str();
        m.end = rd.find("end")->str();
        m.range = rd.find("range")->str();
        m.planned = planned[m.key];
        m.served = served[m.key].first;
        m.extra = served[m.key].second;
        m.seen = seen[m.key].first;
        m.no_meal = seen[m.key].second;
        m.remaining = std::max<int64_t>(m.planned - m.served, 0);
        m.pct = m.planned ? static_cast<int64_t>(std::nearbyint(static_cast<double>(m.served) / static_cast<double>(m.planned) * 100.0)) : 0;
        out.meals.push_back(m);
    }
    return out;
}

// ── serving ──────────────────────────────────────────────────────────────────
std::vector<StudentProfile> hall_students(const std::string& hall, bool active_only, const std::string& order) {
    std::string sql = "SELECT s.* FROM student_profiles s JOIN users u ON s.user_id = u.id WHERE s.hall = ? AND u.role = 'student'";
    if (active_only) sql += " AND u.is_active = 1";
    sql += " ORDER BY " + core::replace_all(order, "student_profiles.", "s.");
    return db::all<StudentProfile>(sql, {hall}, StudentProfile::from_row);
}

std::vector<StudentProfile> find_students(const std::string& hall, const std::string& q_in, int limit) {
    std::string q = core::trim(q_in);
    if (q.empty()) return {};
    const std::string base = "SELECT s.* FROM student_profiles s JOIN users u ON s.user_id = u.id WHERE s.hall = ? AND u.is_active = 1";
    std::string up = core::replace_all(core::replace_all(core::upper(q), "-", ""), " ", "");
    std::vector<std::string> cands{up};
    if (core::is_digits(up)) cands.push_back(consts::hall(hall)->prefix + up);
    db::Params p{hall};
    for (auto& c : cands) p.emplace_back(c);
    auto exact = db::all<StudentProfile>(base + " AND upper(s.meal_id) IN (" + db::placeholders(cands.size()) + ") ORDER BY s.id", p,
                                         StudentProfile::from_row);
    if (!exact.empty()) return exact;
    exact = db::all<StudentProfile>(base + " AND s.student_id = ? ORDER BY s.id", {hall, q}, StudentProfile::from_row);
    if (!exact.empty()) return exact;
    std::string like = "%" + q + "%";
    return db::all<StudentProfile>(base + " AND (lower(u.full_name) LIKE lower(?) OR lower(s.student_id) LIKE lower(?) "
                                          "OR lower(s.meal_id) LIKE lower(?) OR s.room_no = ?) ORDER BY s.meal_id LIMIT ?",
                                   {hall, like, like, like, q, limit}, StudentProfile::from_row);
}

MealState student_meal_state(const StudentProfile& p, const Date& d, const std::string& meal) {
    MealState st;
    st.record = db::one<MealRecord>("SELECT * FROM meal_records WHERE user_id = ? AND date = ? AND meal_type = ?",
                                    {p.user_id, d, meal}, MealRecord::from_row);
    st.visit = db::one<DiningVisit>("SELECT * FROM dining_visits WHERE user_id = ? AND date = ? AND meal_type = ?",
                                    {p.user_id, d, meal}, DiningVisit::from_row);
    st.meal_on = has_meal_on(p.user_id, d, meal) && p.meal_enabled;
    st.dining_enabled = p.meal_enabled;
    return st;
}

RecordResult record_meal(const StudentProfile& p, const Date& d, const std::string& meal, std::optional<int64_t> actor_id,
                         const std::string& method, bool allow_extra, std::optional<double> confidence,
                         std::optional<std::string> camera, std::optional<std::string> notes) {
    auto find = [&] {
        return db::one<MealRecord>("SELECT * FROM meal_records WHERE user_id = ? AND date = ? AND meal_type = ?",
                                   {p.user_id, d, meal}, MealRecord::from_row);
    };
    if (auto existing = find()) return {existing, false, "Already served."};
    bool entitled = p.meal_enabled && has_meal_on(p.user_id, d, meal);
    if (!entitled && !allow_extra) return {std::nullopt, false, "Meal is OFF for this student."};
    MealRecord rec;
    rec.user_id = p.user_id;
    rec.hall = p.hall;
    rec.date = d;
    rec.meal_type = meal;
    if (!entitled) rec.status = "unauthorized";
    else if (d == now().date && serviceable_meal() == meal) rec.status = "ate_in_dining";
    else rec.status = "took_away";   // served outside the meal window
    rec.entitled = entitled;
    rec.method = method;
    rec.served_by = actor_id;
    rec.confidence = confidence;
    rec.camera = camera;
    rec.notes = notes;
    try {
        models::insert(rec);
    } catch (const db::ConstraintError&) {   // two counters marked the same student at the same moment
        return {find(), false, "Already served."};
    }
    return {rec, true, "Served."};
}

std::pair<DiningVisit, bool> record_visit(const StudentProfile& p, const Date& d, const std::string& meal,
                                          std::optional<std::string> camera, std::optional<double> confidence,
                                          std::optional<DateTime> at_in) {
    auto find = [&] {
        return db::one<DiningVisit>("SELECT * FROM dining_visits WHERE user_id = ? AND date = ? AND meal_type = ?",
                                    {p.user_id, d, meal}, DiningVisit::from_row);
    };
    if (auto existing = find()) return {*existing, false};
    DateTime at = at_in ? *at_in : now();
    bool entitled = p.meal_enabled && has_meal_on(p.user_id, d, meal);
    DiningVisit v;
    v.user_id = p.user_id;
    v.hall = p.hall;
    v.date = d;
    v.meal_type = meal;
    v.entitled = entitled;
    v.seen_at = at;
    v.camera = camera;
    v.confidence = confidence;
    try {
        db::Transaction tx;
        models::insert(v);
        if (!entitled) {
            auto u = models::user_by_id(p.user_id);
            std::string name = u ? u->full_name : "";
            std::string why = !p.meal_enabled ? "dining is suspended for this student" : "their meal was OFF";
            models::Alert a;
            a.hall = p.hall;
            a.kind = "dining";
            a.level = "warning";
            a.user_id = p.user_id;
            a.created_at = at;
            a.title = "Came to dining without meal: " + name + " (" + p.meal_id + ")";
            a.message = name + " was recognised by " + (camera && !camera->empty() ? *camera : "a dining camera") + " at " +
                        core::strftime(at, "%I:%M %p") + " during " + consts::meal(meal)->label + " on " +
                        core::strftime(d, "%d %b") + " — " + why + ".";
            models::insert(a);
        }
        tx.commit();
    } catch (const db::ConstraintError&) {   // another camera recorded the same student a moment earlier
        auto e = find();
        if (e) return {*e, false};
        throw;
    }
    return {v, true};
}

std::vector<AttendanceRow> attendance(const std::string& hall, const Date& d, const std::string& meal) {
    auto students = hall_students(hall, true);
    std::map<int64_t, MealPreference> prefs;
    std::map<int64_t, MealRecord> recs;
    std::map<int64_t, DiningVisit> visits;
    db::each("SELECT p.* FROM meal_preferences p JOIN student_profiles s ON s.user_id = p.user_id WHERE s.hall = ? AND p.date = ?",
             {hall, d}, [&](const db::Row& r) {
                 auto m = MealPreference::from_row(r);
                 prefs[m.user_id] = m;
             });
    db::each("SELECT r.* FROM meal_records r JOIN student_profiles s ON s.user_id = r.user_id WHERE s.hall = ? AND r.date = ? AND r.meal_type = ?",
             {hall, d, meal}, [&](const db::Row& r) {
                 auto m = MealRecord::from_row(r);
                 recs[m.user_id] = m;
             });
    db::each("SELECT v.* FROM dining_visits v JOIN student_profiles s ON s.user_id = v.user_id WHERE s.hall = ? AND v.date = ? AND v.meal_type = ?",
             {hall, d, meal}, [&](const db::Row& r) {
                 auto m = DiningVisit::from_row(r);
                 visits[m.user_id] = m;
             });
    std::vector<AttendanceRow> rows;
    for (auto& s : students) {
        AttendanceRow row;
        row.p = s;
        auto pi = prefs.find(s.user_id);
        row.on = s.meal_enabled && (pi == prefs.end() || pi->second.get(meal));
        if (auto ri = recs.find(s.user_id); ri != recs.end()) row.record = ri->second;
        if (auto vi = visits.find(s.user_id); vi != visits.end()) row.visit = vi->second;
        if (row.record) row.cat = row.record->entitled ? "served" : "extra";
        else if (row.visit) row.cat = row.on ? "came" : "no_meal";
        else row.cat = row.on ? "absent" : "off";
        rows.push_back(std::move(row));
    }
    return rows;
}

std::vector<AttendanceRow> pending_students(const std::string& hall, const Date& d, const std::string& meal) {
    std::vector<AttendanceRow> out;
    for (auto& r : attendance(hall, d, meal))
        if (r.on && !r.record) out.push_back(r);
    return out;
}

Value attendance_row_value(const AttendanceRow& r) {
    return Dict::make({{"p", app::obj::profile(r.p)},
                       {"on", r.on},
                       {"record", r.record ? app::obj::meal_record(*r.record) : Value::none()},
                       {"visit", r.visit ? app::obj::visit(*r.visit) : Value::none()},
                       {"cat", r.cat}});
}

// ── service sessions ─────────────────────────────────────────────────────────
std::optional<models::ServiceSession> open_session(const std::string& hall, const Date& d, const std::string& meal) {
    return db::one<models::ServiceSession>("SELECT * FROM service_sessions WHERE hall = ? AND date = ? AND meal_type = ?",
                                           {hall, d, meal}, models::ServiceSession::from_row);
}

models::ServiceSession start_session(const std::string& hall, const std::string& meal, int64_t actor_id) {
    Date d = now().date;
    auto s = open_session(hall, d, meal);
    if (!s) {
        try {
            db::exec("INSERT INTO service_sessions (hall, date, meal_type, started_by, started_at) VALUES (?,?,?,?,?)",
                     {hall, d, meal, actor_id, core::now()});
        } catch (const db::ConstraintError&) {
        }
    } else if (!s->is_open()) {   // re-open a closed session
        db::exec("UPDATE service_sessions SET ended_at = NULL, ended_by = NULL WHERE id = ?", {s->id});
    }
    return *open_session(hall, d, meal);
}

// ── menus ────────────────────────────────────────────────────────────────────
std::map<std::pair<Date, std::string>, std::string> menus_for(const std::string& hall, const std::vector<Date>& dates) {
    std::map<std::pair<Date, std::string>, std::string> out;
    if (dates.empty()) return out;
    db::Params p{hall};
    for (auto& d : dates) p.emplace_back(d);
    db::each("SELECT * FROM daily_menus WHERE hall = ? AND date IN (" + db::placeholders(dates.size()) + ")", p,
             [&](const db::Row& r) {
                 auto m = models::DailyMenu::from_row(r);
                 out[{m.date, m.meal_type}] = m.items;
             });
    return out;
}

// ── monthly statement ────────────────────────────────────────────────────────
Value Statement::value() const {
    Value::List rs;
    for (auto& r : rows)
        rs.push_back(Dict::make({{"profile", app::obj::profile(r.profile)}, {"meals_on", r.meals_on},
                                 {"meals_off", r.meals_off}, {"taken", r.taken}, {"missed", r.missed},
                                 {"seen", r.seen}, {"no_meal", r.no_meal}}));
    return Dict::make({{"first", first}, {"last", last}, {"upto", upto}, {"days", days}, {"rows", Value(std::move(rs))}});
}

Statement monthly_statement(const std::string& hall, int year, int month) {
    Statement st;
    st.first = Date{year, month, 1};
    st.last = st.first.next_month().add_days(-1);
    Date today = now().date;
    st.upto = st.first <= today ? std::min(st.last, today) : st.last;
    st.days = st.upto >= st.first ? (st.upto.days() - st.first.days() + 1) : 0;
    auto students = hall_students(hall, false);
    std::map<int64_t, int64_t> off, taken, seen, no_meal;
    if (st.days) {
        db::each("SELECT p.user_id, SUM((p.breakfast = 0) + (p.lunch = 0) + (p.dinner = 0)) FROM meal_preferences p "
                 "JOIN student_profiles s ON s.user_id = p.user_id JOIN users u ON u.id = s.user_id "
                 "WHERE s.hall = ? AND u.role = 'student' AND p.date >= ? AND p.date <= ? GROUP BY p.user_id",
                 {hall, st.first, st.upto}, [&](const db::Row& r) { off[r.i(0)] = r.i(1); });
        db::each("SELECT user_id, COUNT(id) FROM meal_records WHERE hall = ? AND date >= ? AND date <= ? GROUP BY user_id",
                 {hall, st.first, st.upto}, [&](const db::Row& r) { taken[r.i(0)] = r.i(1); });
        db::each("SELECT user_id, COUNT(id) FROM dining_visits WHERE hall = ? AND date >= ? AND date <= ? GROUP BY user_id",
                 {hall, st.first, st.upto}, [&](const db::Row& r) { seen[r.i(0)] = r.i(1); });
        db::each("SELECT user_id, COUNT(id) FROM dining_visits WHERE hall = ? AND date >= ? AND date <= ? AND entitled = 0 GROUP BY user_id",
                 {hall, st.first, st.upto}, [&](const db::Row& r) { no_meal[r.i(0)] = r.i(1); });
    }
    for (auto& s : students) {
        StatementRow row;
        row.profile = s;
        int64_t total = s.meal_enabled ? st.days * 3 : 0;
        int64_t on = s.meal_enabled ? std::max<int64_t>(total - off[s.user_id], 0) : 0;
        row.meals_on = on;
        row.meals_off = total - on;
        row.taken = taken[s.user_id];
        row.missed = std::max<int64_t>(on - row.taken, 0);
        row.seen = seen[s.user_id];
        row.no_meal = no_meal[s.user_id];
        st.rows.push_back(row);
    }
    return st;
}

}  // namespace meals
