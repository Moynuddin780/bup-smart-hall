// Home redirect, hall-office dashboard, protected photos (old routes/main.py).
#include <filesystem>

#include "core/config.hpp"
#include "routes/routes.hpp"
#include "services/billing.hpp"
#include "services/constants.hpp"
#include "services/meals.hpp"
#include "services/movement.hpp"
#include "services/students.hpp"

namespace routes {

using namespace app;
namespace fs = std::filesystem;

namespace {
const char* kDefaultAvatarSvg =
    "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 120 120\">\n"
    "<rect width=\"120\" height=\"120\" fill=\"#e8ecf6\"/><circle cx=\"60\" cy=\"46\" r=\"22\" fill=\"#b7c1da\"/>\n"
    "<path d=\"M18 112c4-24 22-36 42-36s38 12 42 36z\" fill=\"#b7c1da\"/></svg>";

bool can_view_student(const Ctx& c, const models::StudentProfile& p) {
    const auto& u = c.me();
    if (u.role == "student") return u.id == p.user_id;
    if (u.role == "cook" || u.role == "distributor") return u.hall == p.hall;
    return u.can_read_hall(p.hall);
}

db::Params hall_params(const std::vector<std::string>& halls) {
    db::Params p;
    for (auto& h : halls) p.emplace_back(h);
    return p;
}
}  // namespace

void register_main(App& a) {
    a.route("main.index", "/", GET, nullptr, [](Ctx& c) {
        if (c.authenticated()) return c.redirect(home_for(c, *c.user));
        return c.redirect_to("auth.login");
    });

    a.route("main.dashboard", "/dashboard", GET, roles_required(kReaders), [](Ctx& c) {
        core::Date today = core::now().date;
        auto halls = c.me().readable_halls();
        auto month = billing::this_month();
        Value::List cards;
        for (auto& h : halls) {
            auto bill = billing::compute(h, month).summary;
            auto complaints = std::make_shared<view::Dict>();
            db::each("SELECT status, COUNT(id) FROM complaints WHERE hall = ? AND status IN ('pending', 'in_progress') GROUP BY status",
                     {h}, [&](const db::Row& r) { complaints->set(Value(r.s(0)), Value(r.i(1))); });
            auto sessions = db::all<models::ServiceSession>("SELECT * FROM service_sessions WHERE hall = ? AND date = ?", {h, today},
                                                            models::ServiceSession::from_row);
            cards.push_back(view::Dict::make({
                {"complaints", Value(complaints)},
                {"bill", billing::summary_value(bill)},
                {"hall", Value(h)},
                {"info", consts::halls_value().dict()->get(Value(h))},
                {"gate", movement::hall_stats(h).value()},
                {"today", meals::day_summary(h, today).value()},
                {"tomorrow", meals::day_summary(h, today.add_days(1)).value()},
                {"series", movement::daily_series(h)},
                {"sessions", obj::list(sessions, obj::service_session)},
            }));
        }
        auto hp = hall_params(halls);
        std::string in = "(" + db::placeholders(halls.size()) + ")";
        auto alerts = db::all<models::Alert>("SELECT * FROM alerts WHERE hall IN " + in + " AND resolved = 0 ORDER BY created_at DESC LIMIT 5",
                                             hp, models::Alert::from_row);
        auto since = today.add_days(-6);
        auto p2 = hp;
        p2.emplace_back(since);
        auto no_meal = db::all<models::DiningVisit>("SELECT * FROM dining_visits WHERE hall IN " + in +
                                                        " AND entitled = 0 AND date >= ? ORDER BY seen_at DESC LIMIT 10",
                                                    p2, models::DiningVisit::from_row);
        auto extra = db::all<models::MealRecord>("SELECT * FROM meal_records WHERE hall IN " + in +
                                                     " AND entitled = 0 AND date >= ? ORDER BY served_at DESC LIMIT 10",
                                                 p2, models::MealRecord::from_row);
        return c.render("dashboard.html", ctx({{"cards", Value(std::move(cards))},
                                              {"recent", obj::list(movement::recent(halls, 12), obj::movement)},
                                              {"alerts", obj::list(alerts, obj::alert)},
                                              {"today", Value(today)},
                                              {"no_meal", obj::list(no_meal, obj::visit)},
                                              {"extra", obj::list(extra, obj::meal_record)}}));
    });

    a.route("main.user_photo", "/media/user/<int:user_id>/photo", GET, login_required(), [](Ctx& c) {
        auto u = models::user_by_id(std::stoll(c.req.view_args["user_id"]));
        if (!u) c.abort(404);
        auto prof = models::profile_by_user(u->id);
        if (prof && !can_view_student(c, *prof)) c.abort(403);
        auto [kind, name] = students::photo_source(*u);
        Response r;
        if (kind == "avatar") r = Response::file(core::config().avatars_dir + "/" + name, "", false, -1);
        else if (kind == "face") r = Response::file(students::face_dir(*prof) + "/" + name, "", false, -1);
        else r = Response::text(kDefaultAvatarSvg, "image/svg+xml; charset=utf-8");
        r.headers.emplace_back("Cache-Control", "private, max-age=300");
        return r;
    });

    a.route("main.face_photo", "/media/face/<int:profile_id>/<path:filename>", GET, login_required(), [](Ctx& c) {
        auto p = models::profile_by_id(std::stoll(c.req.view_args["profile_id"]));
        if (!p) c.abort(404);
        if (c.me().role == "student" || !c.me().can_read_hall(p->hall)) c.abort(403);
        std::string file = students::face_dir(*p) + "/" + fs::path(c.req.view_args["filename"]).filename().string();
        std::error_code ec;
        if (!fs::is_regular_file(file, ec)) c.abort(404);
        return Response::file(file, "", false, -1);
    });
}

}  // namespace routes
