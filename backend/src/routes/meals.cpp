// Meal overview, attendance report and monthly statement for hall management (old routes/meals.py).
#include "core/strings.hpp"
#include "routes/routes.hpp"
#include "services/constants.hpp"
#include "services/meals.hpp"

namespace routes {

using namespace app;

namespace {

struct Category {
    const char *key, *title, *icon, *color;
};
const Category kCategories[] = {
    {"served", "Served at counter", "fa-circle-check", "#15803d"},
    {"came", "Came to eat (dining camera) — not marked at counter", "fa-video", "#1d4ed8"},
    {"no_meal", "Came WITHOUT meal (dining camera)", "fa-user-xmark", "#b91c1c"},
    {"extra", "Extra — served while meal was OFF", "fa-triangle-exclamation", "#b45309"},
    {"absent", "Did not come — meal was ON", "fa-user-clock", "#92400e"},
    {"off", "Meal OFF", "fa-power-off", "#4a5572"},
};

core::Date date_or(const std::string& s, core::Date fallback) { return core::Date::parse(s).value_or(fallback); }

struct ReportArgs {
    std::string hall;
    core::Date d;
    std::string meal;
};

ReportArgs report_args(Ctx& c) {
    auto [halls, hall_filter] = hall_arg(c);
    ReportArgs r;
    r.hall = !hall_filter.empty() ? hall_filter : (halls.empty() ? "" : halls[0]);
    std::string ds = c.req.args.get("date");
    if (ds.empty()) ds = c.req.form.get("date");
    r.d = date_or(ds, core::now().date);
    std::string meal = c.req.args.get("meal");
    if (meal.empty()) meal = c.req.form.get("meal");
    if (meal.empty()) meal = meals::serviceable_meal().value_or("lunch");
    r.meal = consts::is_meal(meal) ? meal : "lunch";
    return r;
}
}  // namespace

void register_meals(App& a) {
    a.route("meals.overview", "/meals/", GET, roles_required(kReaders), [](Ctx& c) {
        auto [halls, hall_filter] = hall_arg(c);
        auto today = core::now().date;
        auto d = date_or(c.req.args.get("date"), today);
        Value::List data;
        for (auto& h : halls) {
            Value::List week;
            for (int i = 0; i < 7; ++i) week.push_back(meals::day_summary(h, today.add_days(i)).value());
            data.push_back(view::Dict::make({{"hall", h}, {"day", meals::day_summary(h, d).value()}, {"week", Value(std::move(week))}}));
        }
        return c.render("meals/overview.html", ctx({{"data", Value(std::move(data))}, {"d", Value(d)}, {"today", Value(today)},
                                                   {"hall_filter", Value(hall_filter)}}));
    });

    a.route("meals.report", "/meals/report", GET, roles_required(kReaders), [](Ctx& c) {
        auto r = report_args(c);
        auto rows = meals::attendance(r.hall, r.d, r.meal);
        auto groups = std::make_shared<view::Dict>();
        std::map<std::string, int64_t> count;
        for (auto& cat : kCategories) {
            Value::List items;
            for (auto& row : rows)
                if (row.cat == cat.key) items.push_back(meals::attendance_row_value(row));
            count[cat.key] = static_cast<int64_t>(items.size());
            groups->set(cat.key, Value(std::move(items)));
        }
        int64_t planned = 0, came = 0, seen = 0, no_meal = 0;
        for (auto& row : rows) {
            planned += row.on;
            came += row.on && (row.record || row.visit);
            seen += row.visit.has_value();
            no_meal += row.visit && !row.visit->entitled;
        }
        Value::List cats;
        for (auto& cat : kCategories) cats.push_back(Value::tuple({Value(cat.key), Value(cat.title), Value(cat.icon), Value(cat.color)}));
        auto stats = view::Dict::make({{"planned", planned}, {"came", came}, {"served", count["served"]}, {"seen", seen},
                                       {"no_meal", no_meal}, {"extra", count["extra"]}, {"absent", count["absent"]}});
        return c.render("meals/report.html", ctx({{"hall", Value(r.hall)}, {"d", Value(r.d)}, {"meal", Value(r.meal)},
                                                 {"groups", Value(groups)}, {"categories", Value(std::move(cats))}, {"stats", stats},
                                                 {"can_write", Value(c.me().can_write_hall(r.hall))}}));
    });

    a.route("meals.manual_mark", "/meals/report/mark", POST, roles_required(kWriters), [](Ctx& c) {
        // Hall office records a meal by hand (e.g. the counter was offline) — SmartDine's manual record
        auto r = report_args(c);
        auto pid = c.req.form.get_int("profile_id").value_or(0);
        auto p = models::profile_by_id(pid);
        if (!p || p->hall != r.hall || !c.me().can_write_hall(r.hall)) c.abort(403);
        auto res = meals::record_meal(*p, r.d, r.meal, c.me().id, "manual", c.req.form.get("extra") == "1", std::nullopt, std::nullopt,
                                      std::string("recorded from meal report"));
        std::string name = models::user_by_id(p->user_id)->full_name;
        if (res.created)
            c.flash(name + ": " + consts::meal(r.meal)->label + " recorded (" + consts::meal_status_label(res.record->status) + ").", "success");
        else
            c.flash(name + ": " + res.msg, "warning");
        http::UrlValues v;
        if (c.me().role == "superadmin") v.emplace_back("hall", r.hall);
        v.emplace_back("date", r.d.iso());
        v.emplace_back("meal", r.meal);
        return c.redirect_to("meals.report", v);
    });

    a.route("meals.report_export", "/meals/report/export", GET, roles_required(kReaders), [](Ctx& c) {
        auto r = report_args(c);
        std::map<std::string, std::string> labels;
        for (auto& cat : kCategories) labels[cat.key] = cat.title;
        std::string out = csv_row({"Meal ID", "Student ID", "Name", "Room", "Meal", "Result", "Seen by camera at", "Camera", "Served at",
                                   "Method", "Served by"});
        for (auto& row : meals::attendance(r.hall, r.d, r.meal)) {
            const auto& p = row.p;
            auto u = obj::cached_user(p.user_id);
            const auto& rec = row.record;
            const auto& v = row.visit;
            std::string by;
            if (rec && rec->served_by)
                if (auto su = obj::cached_user(*rec->served_by)) by = su->full_name;
            out += csv_row({p.meal_id, p.student_id, u ? u->full_name : "", p.room_no.value_or(""), row.on ? "ON" : "OFF", labels[row.cat],
                            v && v->seen_at ? core::strftime(*v->seen_at, "%H:%M:%S") : "", v ? v->camera.value_or("") : "",
                            rec && rec->served_at ? core::strftime(*rec->served_at, "%H:%M:%S") : "", rec ? rec->method.value_or("") : "", by});
        }
        return csv_response(out, "meal_report_" + r.hall + "_" + r.meal + "_" + r.d.iso() + ".csv");
    });

    a.route("meals.monthly", "/meals/monthly", GET, roles_required(kReaders), [](Ctx& c) {
        auto [halls, hall_filter] = hall_arg(c);
        std::string hall = !hall_filter.empty() ? hall_filter : (halls.empty() ? "" : halls[0]);
        std::string m = c.req.args.get("month");
        auto today = core::now().date;
        int y = today.year, mo = today.month;
        if (!m.empty()) {
            auto parts = core::split(m, "-");
            bool ok = parts.size() == 2;
            int py = 0, pm = 0;
            if (ok) {
                try {
                    py = std::stoi(core::trim(parts[0]));
                    pm = std::stoi(core::trim(parts[1]));
                    ok = core::is_digits(core::trim(parts[0])) && core::is_digits(core::trim(parts[1])) && core::Date::valid(py, pm, 1);
                } catch (...) {
                    ok = false;
                }
            }
            if (ok) {
                y = py;
                mo = pm;
            }
        }
        auto st = meals::monthly_statement(hall, y, mo);
        char key[16];
        std::snprintf(key, sizeof key, "%04d-%02d", y, mo);
        if (!c.req.args.get("export").empty()) {
            std::string out = csv_row({"Meal ID", "Student ID", "Name", "Room", "Meals ON (billable)", "Meals OFF", "Taken", "Missed",
                                       "Seen by dining camera", "Came without meal"});
            for (auto& r : st.rows) {
                auto u = obj::cached_user(r.profile.user_id);
                out += csv_row({r.profile.meal_id, r.profile.student_id, u ? u->full_name : "", r.profile.room_no.value_or(""),
                                std::to_string(r.meals_on), std::to_string(r.meals_off), std::to_string(r.taken), std::to_string(r.missed),
                                std::to_string(r.seen), std::to_string(r.no_meal)});
            }
            return csv_response(out, "meal_statement_" + hall + "_" + key + ".csv");
        }
        return c.render("meals/monthly.html", ctx({{"hall", Value(hall)}, {"st", st.value()}, {"month", Value(std::string(key))}}));
    });

    a.route("meals.api_summary", "/meals/api/summary", GET, roles_required({"superadmin", "admin", "provost", "registrar", "cook", "distributor"}),
            [](Ctx& c) {
                std::string hall = c.req.args.get("hall");
                if (hall.empty()) hall = c.me().hall_or_empty();
                if (c.me().role == "cook" || c.me().role == "distributor") hall = c.me().hall_or_empty();
                else if (!contains(c.me().readable_halls(), hall)) return Response::json({{"ok", false}}, 403);
                auto s = meals::day_summary(hall, date_or(c.req.args.get("date"), core::now().date));
                json ms = json::object();
                for (auto& m : s.meals)
                    ms[m.key] = {{"planned", m.planned}, {"served", m.served}, {"extra", m.extra}, {"remaining", m.remaining}, {"pct", m.pct}};
                return Response::json({{"ok", true}, {"locked", s.locked}, {"students", s.students}, {"meals", ms}});
            });
}

}  // namespace routes
