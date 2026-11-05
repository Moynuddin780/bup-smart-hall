// Meal distribution counter (old routes/service.py).
//
// The distributor opens the meal when its time comes → types a student's meal ID → sees the photo
// and today's entitlement → marks served. Counters (expected / served / remaining / extra) update live.
#include "core/strings.hpp"
#include "routes/routes.hpp"
#include "services/constants.hpp"
#include "services/meals.hpp"

namespace routes {

using namespace app;

namespace {
const std::vector<std::string> kRoles{"distributor", "admin", "superadmin"};
const auto kUndoWindow = core::TimeDelta::minutes(15);

std::string hall_of(Ctx& c) {
    if (c.me().role == "distributor") return c.me().hall_or_empty();
    std::string h = c.req.args.get("hall");
    if (h.empty()) {
        auto j = c.req.get_json();
        if (j && j->is_object() && j->contains("hall") && (*j)["hall"].is_string()) h = (*j)["hall"].get<std::string>();
    }
    if (h.empty()) {
        auto w = c.me().writable_halls();
        h = w.empty() ? "" : w[0];
    }
    if (!consts::is_hall(h) || !c.me().can_write_hall(h)) c.abort(403);
    return h;
}

void check_meal(Ctx& c, const std::string& meal) {
    if (!consts::is_meal(meal)) c.abort(404);
}

json stats(const std::string& hall, const std::string& meal) {
    auto s = meals::day_summary(hall, core::now().date);
    const auto& m = s.meal(meal);
    return {{"planned", m.planned}, {"served", m.served}, {"extra", m.extra}, {"remaining", m.remaining}, {"pct", m.pct}};
}

json student_payload(Ctx& c, const models::StudentProfile& p, const std::string& meal) {
    auto st = meals::student_meal_state(p, core::now().date, meal);
    auto u = models::user_by_id(p.user_id);
    const auto& r = st.record;
    json served_by = nullptr;
    if (r) {
        if (r->served_by) {
            if (auto su = models::user_by_id(*r->served_by)) served_by = su->full_name;
        } else if (r->method && *r->method == "camera") {
            served_by = "Camera";
        }
    }
    auto opt_or = [](const models::OptStr& s, const char* d) { return s && !s->empty() ? *s : std::string(d); };
    return {{"id", p.id},
            {"user_id", p.user_id},
            {"name", u ? u->full_name : ""},
            {"meal_id", p.meal_id},
            {"student_id", p.student_id},
            {"room", opt_or(p.room_no, "—")},
            {"department", opt_or(p.department, "")},
            {"batch", opt_or(p.batch, "")},
            {"photo", c.url_for("main.user_photo", {{"user_id", std::to_string(p.user_id)}})},
            {"meal_on", st.meal_on},
            {"dining_enabled", st.dining_enabled},
            {"served", r.has_value()},
            {"served_at", r && r->served_at ? json(core::strftime(*r->served_at, "%I:%M %p")) : json(nullptr)},
            {"served_by", served_by},
            {"served_extra", r && !r->entitled},
            {"seen_at", st.visit && st.visit->seen_at ? json(core::strftime(*st.visit->seen_at, "%I:%M %p")) : json(nullptr)}};
}

http::UrlValues hq(Ctx& c, const std::string& hall) {
    if (c.me().role != "distributor") return {{"hall", hall}};
    return {};
}
}  // namespace

void register_service(App& a) {
    a.route("service.home", "/serve/", GET, roles_required(kRoles), [](Ctx& c) {
        std::string hall = hall_of(c);
        auto today = core::now().date;
        auto sessions = std::make_shared<view::Dict>();
        for (auto& s : db::all<models::ServiceSession>("SELECT * FROM service_sessions WHERE hall = ? AND date = ? ORDER BY id", {hall, today},
                                                       models::ServiceSession::from_row))
            sessions->set(s.meal_type, obj::service_session(s));
        return c.render("service/home.html", ctx({{"hall", Value(hall)}, {"summary", meals::day_summary(hall, today).value()},
                                                 {"sessions", Value(sessions)}, {"serviceable", Value(meals::serviceable_meal())},
                                                 {"grace", Value(meals::get_grace_minutes())}}));
    });

    a.route("service.start", "/serve/<meal>/start", POST, roles_required(kRoles), [](Ctx& c) {
        std::string meal = c.req.view_args["meal"];
        check_meal(c, meal);
        std::string hall = hall_of(c);
        auto allowed = meals::serviceable_meal();
        if (allowed != meal && c.me().role == "distributor") {
            for (auto& w : meals::get_schedule())
                if (w.key == meal)
                    c.flash(consts::meal(meal)->label + " can be started only during its time (" + core::strftime(w.start, "%I:%M %p") +
                                " – " + core::strftime(w.end, "%I:%M %p") + ", ±" + std::to_string(meals::get_grace_minutes()) + " min).",
                            "warning");
            return c.redirect_to("service.home");
        }
        meals::start_session(hall, meal, c.me().id);
        auto v = hq(c, hall);
        v.insert(v.begin(), {"meal", meal});
        return c.redirect_to("service.console", v);
    });

    a.route("service.console", "/serve/<meal>", GET, roles_required(kRoles), [](Ctx& c) {
        std::string meal = c.req.view_args["meal"];
        check_meal(c, meal);
        std::string hall = hall_of(c);
        auto s = meals::open_session(hall, core::now().date, meal);
        if (!s) {
            c.flash("Start " + consts::meal(meal)->label + " service first.", "warning");
            return c.redirect_to("service.home", hq(c, hall));
        }
        return c.render("service/console.html", ctx({{"hall", Value(hall)}, {"meal", Value(meal)}, {"sess", obj::service_session(*s)},
                                                    {"stats", view::from_json_text(stats(hall, meal).dump())}}));
    });

    a.route("service.lookup", "/serve/<meal>/lookup", GET, roles_required(kRoles), [](Ctx& c) {
        std::string hall = hall_of(c);
        std::string meal = c.req.view_args["meal"];
        check_meal(c, meal);
        json results = json::array();
        for (auto& p : meals::find_students(hall, c.req.args.get("q"))) results.push_back(student_payload(c, p, meal));
        return Response::json({{"ok", true}, {"results", results}});
    });

    a.route("service.mark", "/serve/<meal>/mark", POST, roles_required(kRoles), [](Ctx& c) {
        std::string hall = hall_of(c);
        std::string meal = c.req.view_args["meal"];
        check_meal(c, meal);
        auto s = meals::open_session(hall, core::now().date, meal);
        if (!s || !s->is_open())
            return Response::json({{"ok", false}, {"msg", consts::meal(meal)->label + " service is not running. Start it first."}}, 409);
        json data = c.req.get_json().value_or(json::object());
        if (!data.is_object()) data = json::object();
        int64_t pid = 0;
        if (data.contains("profile_id")) {
            const json& v = data["profile_id"];
            if (v.is_number()) pid = v.get<int64_t>();
            else if (v.is_string() && core::is_digits(core::trim(v.get<std::string>()))) pid = std::stoll(core::trim(v.get<std::string>()));
        }
        auto p = models::profile_by_id(pid);
        auto u = p ? models::user_by_id(p->user_id) : std::nullopt;
        if (!p || p->hall != hall || !u || !u->is_active) return Response::json({{"ok", false}, {"msg", "Student not found in this hall."}}, 404);
        bool extra = data.contains("extra") && (data["extra"].is_boolean() ? data["extra"].get<bool>()
                                                 : data["extra"].is_number() ? data["extra"].get<double>() != 0 : false);
        auto res = meals::record_meal(*p, core::now().date, meal, c.me().id, "counter", extra);
        if (!res.created)
            return Response::json({{"ok", false}, {"msg", res.msg}, {"student", student_payload(c, *p, meal)}, {"stats", stats(hall, meal)}}, 409);
        return Response::json({{"ok", true}, {"msg", u->full_name + " — served."}, {"student", student_payload(c, *p, meal)},
                               {"record_id", res.record->id}, {"stats", stats(hall, meal)}});
    });

    a.route("service.undo", "/serve/<meal>/undo/<int:rid>", POST, roles_required(kRoles), [](Ctx& c) {
        std::string hall = hall_of(c);
        std::string meal = c.req.view_args["meal"];
        auto r = db::one<models::MealRecord>("SELECT * FROM meal_records WHERE id = ?", {view_int(c, "rid")}, models::MealRecord::from_row);
        if (!r || r->hall != hall || r->date != core::now().date || r->meal_type != meal)
            return Response::json({{"ok", false}, {"msg", "Record not found."}}, 404);
        if (c.me().role == "distributor" &&
            (r->served_by != c.me().id || core::real_now() - r->served_at.value_or(core::DateTime{}) > kUndoWindow))
            return Response::json({{"ok", false}, {"msg", "You can undo only your own marks within 15 minutes."}}, 403);
        db::exec("DELETE FROM meal_records WHERE id = ?", {r->id});
        return Response::json({{"ok", true}, {"stats", stats(hall, meal)}});
    });

    a.route("service.feed", "/serve/<meal>/feed", GET, roles_required(kRoles), [](Ctx& c) {
        std::string hall = hall_of(c);
        std::string meal = c.req.view_args["meal"];
        check_meal(c, meal);
        auto today = core::now().date;
        auto recs = db::all<models::MealRecord>(
            "SELECT * FROM meal_records WHERE hall = ? AND date = ? AND meal_type = ? ORDER BY served_at DESC LIMIT 25", {hall, today, meal},
            models::MealRecord::from_row);
        auto s = meals::open_session(hall, today, meal);
        json recent = json::array();
        for (auto& r : recs) {
            auto u = obj::cached_user(r.user_id);
            auto prof = obj::cached_profile_of(r.user_id);
            std::string by;
            if (r.served_by) {
                if (auto su = obj::cached_user(*r.served_by)) by = su->full_name;
            } else if (r.method && *r.method == "camera") {
                by = "Camera";
            }
            bool mine = r.served_by && *r.served_by == c.me().id;
            bool can_undo = c.me().role != "distributor" ||
                            (mine && core::real_now() - r.served_at.value_or(core::DateTime{}) <= kUndoWindow);
            recent.push_back({{"id", r.id},
                              {"name", u ? u->full_name : ""},
                              {"meal_id", prof ? prof->meal_id : ""},
                              {"time", r.served_at ? core::strftime(*r.served_at, "%I:%M:%S %p") : ""},
                              {"extra", !r.entitled},
                              {"method", r.method ? json(*r.method) : json(nullptr)},
                              {"by", by},
                              {"mine", mine},
                              {"can_undo", can_undo},
                              {"photo", c.url_for("main.user_photo", {{"user_id", std::to_string(r.user_id)}})}});
        }
        return Response::json({{"ok", true}, {"open", s && s->is_open()}, {"stats", stats(hall, meal)}, {"recent", recent}});
    });

    a.route("service.pending", "/serve/<meal>/pending", GET, roles_required(kRoles), [](Ctx& c) {
        std::string hall = hall_of(c);
        std::string meal = c.req.view_args["meal"];
        check_meal(c, meal);
        json results = json::array();
        for (auto& row : meals::pending_students(hall, core::now().date, meal)) {
            auto u = obj::cached_user(row.p.user_id);
            results.push_back({{"id", row.p.id},
                               {"name", u ? u->full_name : ""},
                               {"meal_id", row.p.meal_id},
                               {"room", row.p.room_no && !row.p.room_no->empty() ? *row.p.room_no : "—"},
                               {"photo", c.url_for("main.user_photo", {{"user_id", std::to_string(row.p.user_id)}})},
                               {"seen", row.visit && row.visit->seen_at ? json(core::strftime(*row.visit->seen_at, "%I:%M %p")) : json(nullptr)}});
        }
        return Response::json({{"ok", true}, {"results", results}});
    });

    a.route("service.end", "/serve/<meal>/end", POST, roles_required(kRoles), [](Ctx& c) {
        std::string hall = hall_of(c);
        std::string meal = c.req.view_args["meal"];
        auto s = consts::is_meal(meal) ? meals::open_session(hall, core::now().date, meal) : std::nullopt;
        if (s && s->is_open()) {
            db::exec("UPDATE service_sessions SET ended_at = ?, ended_by = ? WHERE id = ?", {core::now(), c.me().id, s->id});
            auto st = stats(hall, meal);
            c.flash(consts::meal(meal)->label + " service closed — " + std::to_string(st["served"].get<int64_t>()) + " served, " +
                        std::to_string(st["remaining"].get<int64_t>()) + " did not come, " + std::to_string(st["extra"].get<int64_t>()) +
                        " extra.",
                    "success");
        }
        return c.redirect_to("service.home", hq(c, hall));
    });
}

}  // namespace routes
