// Student self-service: meal on/off planner, meal history, profile & picture, meal bill (old routes/student.py).
#include "core/config.hpp"
#include "core/strings.hpp"
#include "routes/board.hpp"
#include "routes/routes.hpp"
#include "services/billing.hpp"
#include "services/constants.hpp"
#include "services/meals.hpp"
#include "services/routine.hpp"
#include "services/students.hpp"

namespace routes {

using namespace app;

namespace {
models::StudentProfile me_profile(Ctx& c) {
    auto p = models::profile_by_user(c.me().id);
    if (!p) c.abort(404);
    return *p;
}

Vars planner_context(Ctx& c, const models::StudentProfile& p) {
    auto dates = meals::planning_dates();
    auto prefs = meals::get_pref_map(c.me().id, dates);
    auto menus = routine::menus_for(p.hall, dates);   // posted menu, else the weekly routine
    std::map<std::pair<core::Date, std::string>, models::MealRecord> records;
    std::map<std::pair<core::Date, std::string>, models::DiningVisit> visits;
    db::Params dp{c.me().id};
    for (auto& d : dates) dp.emplace_back(d);
    db::each("SELECT * FROM meal_records WHERE user_id = ? AND date IN " + in_list(dates.size()), dp, [&](const db::Row& r) {
        auto m = models::MealRecord::from_row(r);
        records[{m.date, m.meal_type}] = m;
    });
    db::each("SELECT * FROM dining_visits WHERE user_id = ? AND date IN " + in_list(dates.size()), dp, [&](const db::Row& r) {
        auto v = models::DiningVisit::from_row(r);
        visits[{v.date, v.meal_type}] = v;
    });
    Value::List days;
    for (auto& d : dates) {
        auto pr = std::make_shared<view::Dict>(), mn = std::make_shared<view::Dict>(), rc = std::make_shared<view::Dict>(),
             vs = std::make_shared<view::Dict>();
        for (auto& m : consts::meal_keys()) {
            pr->set(m, Value(prefs[d][m]));
            auto mi = menus.find({d, m});
            mn->set(m, mi == menus.end() ? Value::none() : Value(mi->second));
            auto ri = records.find({d, m});
            rc->set(m, ri == records.end() ? Value::none() : obj::meal_record(ri->second));
            auto vi = visits.find({d, m});
            vs->set(m, vi == visits.end() ? Value::none() : obj::visit(vi->second));
        }
        days.push_back(view::Dict::make({{"date", d}, {"locked", meals::is_locked(d)}, {"cutoff", meals::cutoff_for(d)}, {"prefs", Value(pr)},
                                         {"menus", Value(mn)}, {"records", Value(rc)}, {"visits", Value(vs)}}));
    }
    auto first_open = meals::first_editable_date();
    return ctx({{"p", obj::profile(p)},
                {"days", Value(std::move(days))},
                {"next_cutoff", Value(meals::cutoff_for(first_open))},
                {"next_cutoff_date", Value(first_open)},
                {"schedule", meals::schedule_display()},
                {"cutoff_hour", Value(meals::get_cutoff_hour())}});
}

bool json_truthy(const json& v) {
    if (v.is_boolean()) return v.get<bool>();
    if (v.is_number()) return v.get<double>() != 0;
    if (v.is_string()) return !v.get<std::string>().empty();
    if (v.is_array() || v.is_object()) return !v.empty();
    return false;
}

}  // namespace

void register_student(App& a) {
    a.route("student.dashboard", "/me/", GET, roles_required({"student"}), [](Ctx& c) {
        auto p = me_profile(c);
        auto v = planner_context(c, p);
        auto month_start = core::now().date.first_of_month();
        v->set("month_taken", Value(db::scalar_int("SELECT COUNT(*) FROM meal_records WHERE user_id = ? AND date >= ?", {c.me().id, month_start})));
        auto st = meals::monthly_statement(c.me().hall_or_empty(), month_start.year, month_start.month);
        int64_t month_on = 0;
        for (auto& r : st.rows)
            if (r.profile.user_id == c.me().id) month_on = r.meals_on;
        v->set("month_on", Value(month_on));
        v->set("bill", billing::row_value(billing::student_bill(p, billing::this_month()).row));
        v->set("notices", obj::list(board::latest(c.me(), 3), obj::announcement));
        v->set("events", obj::list(board::upcoming_events(c.me(), 3), obj::announcement));
        return c.render("student/dashboard.html", v);
    });

    a.route("student.toggle_meal", "/me/meals", POST, roles_required({"student"}), [](Ctx& c) {
        json data = c.req.get_json().value_or(json::object());
        if (!data.is_object()) data = json::object();
        auto d = data.contains("date") && data["date"].is_string() ? core::Date::parse(data["date"].get<std::string>()) : std::nullopt;
        if (!d) return Response::json({{"ok", false}, {"msg", "Invalid date."}}, 400);
        auto p = me_profile(c);
        if (!p.meal_enabled)
            return Response::json({{"ok", false}, {"msg", "Dining is suspended for your account. Contact the hall office."}}, 403);
        std::string meal = data.contains("meal") && data["meal"].is_string() ? data["meal"].get<std::string>() : "";
        auto [ok, msg] = meals::set_pref(c.me().id, *d, meal, data.contains("value") && json_truthy(data["value"]), c.me().id);
        auto pm = meals::get_pref_map(c.me().id, {*d});
        auto it = pm[*d].find(meal);
        return Response::json({{"ok", ok}, {"msg", msg}, {"value", it == pm[*d].end() ? json(nullptr) : json(it->second)}}, ok ? 200 : 409);
    });

    a.route("student.meal_range", "/me/meals/range", POST, roles_required({"student"}), [](Ctx& c) {
        auto start = core::Date::parse(c.req.form.get("start")), end = core::Date::parse(c.req.form.get("end"));
        if (!start || !end) {
            c.flash("Choose a valid date range.", "warning");
            return c.redirect_to("student.dashboard");
        }
        std::vector<std::string> ms;
        for (auto& m : consts::meal_keys())
            if (!c.req.form.get(m).empty()) ms.push_back(m);
        bool value = c.req.form.get("value") == "on";
        if (*end < *start || ms.empty()) {
            c.flash("Choose at least one meal and a valid range.", "warning");
            return c.redirect_to("student.dashboard");
        }
        auto stop = std::min(*end, core::now().date.add_days(30));
        auto [changed, skipped] = meals::set_range(c.me().id, *start, stop, ms, value, c.me().id);
        // range beyond the weekly planner is allowed for leave (up to 30 days)
        if (skipped && !changed) {
            c.flash("Nothing changed — the selected dates are locked.", "warning");
        } else {
            c.flash(std::string("Meals turned ") + (value ? "ON" : "OFF") + " from " + core::strftime(*start, "%d %b") + " to " +
                        core::strftime(stop, "%d %b") +
                        (skipped ? " (" + std::to_string(skipped) + " locked slot(s) skipped)." : std::string(".")),
                    "success");
        }
        return c.redirect_to("student.dashboard");
    });

    a.route("student.history", "/me/history", GET, roles_required({"student"}), [](Ctx& c) {
        int64_t page = std::max<int64_t>(1, page_arg(c));
        int64_t total = db::scalar_int("SELECT COUNT(*) FROM meal_records WHERE user_id = ?", {c.me().id});
        auto rows = db::all<models::MealRecord>("SELECT * FROM meal_records WHERE user_id = ? ORDER BY date DESC, served_at DESC LIMIT 30 OFFSET ?",
                                                {c.me().id, (page - 1) * 30}, models::MealRecord::from_row);
        Value::List items;
        for (auto& r : rows) items.push_back(obj::meal_record(r));
        return c.render("student/history.html", ctx({{"pg", obj::pagination(std::move(items), total, page, 30)}}));
    });

    a.route("student.profile", "/me/profile", GET_POST, roles_required({"student"}), [](Ctx& c) {
        auto p = me_profile(c);
        if (c.req.method == "POST") {
            models::User u = c.me();
            std::string action = c.req.form.get("action");
            if (action == "avatar") {
                if (students::save_avatar(u, c.req.file("avatar")))
                    c.flash("Profile picture updated — distributors will see this photo at the counter.", "success");
                else
                    c.flash("Please choose a valid image (JPG/PNG/WEBP).", "warning");
            } else if (action == "remove_avatar") {
                students::remove_avatar(u);
                c.flash("Profile picture removed.", "info");
            } else {
                u.email = or_none(form_trim(c.req, "email"));
                u.phone = or_none(form_trim(c.req, "phone"));
                p.guardian_name = or_none(form_trim(c.req, "guardian_name"));
                p.guardian_phone = or_none(form_trim(c.req, "guardian_phone"));
                p.home_address = or_none(form_trim(c.req, "home_address"));
                p.blood_group = or_none(form_trim(c.req, "blood_group"));
                if (p.blood_group && !contains(consts::kBloodGroups, *p.blood_group)) p.blood_group.reset();
                c.flash("Profile details saved.", "success");
            }
            db::Transaction tx;
            models::update(u);
            models::update(p);
            tx.commit();
            c.user = u;
            return c.redirect_to("student.profile");
        }
        auto bill = billing::student_bill(p, billing::parse_month(c.req.args.get("month")));
        return c.render("student/profile.html", ctx({{"p", obj::profile(p)}, {"blood_groups", consts::string_list(consts::kBloodGroups)},
                                                    {"bill", bill.value()}}));
    });
}

}  // namespace routes
