// Cook's kitchen board: how many meals to prepare, live served count, daily menu (old routes/kitchen.py).
// The menu follows the hall's weekly food routine unless the kitchen posts a different one for a date.
#include "core/strings.hpp"
#include "routes/routes.hpp"
#include "services/constants.hpp"
#include "services/meals.hpp"
#include "services/routine.hpp"

namespace routes {

using namespace app;

namespace {
const std::vector<std::string> kRoles{"cook", "admin", "superadmin"};

std::string kitchen_hall(Ctx& c) {
    if (c.me().role == "cook") return c.me().hall_or_empty();
    std::string h = c.req.args.get("hall");
    if (h.empty()) h = c.req.form.get("hall");
    if (h.empty()) {
        auto w = c.me().writable_halls();
        h = w.empty() ? "" : w[0];
    }
    return c.me().can_write_hall(h) ? h : "";
}
}  // namespace

void register_kitchen(App& a) {
    a.route("kitchen.dashboard", "/kitchen/", GET, roles_required(kRoles), [](Ctx& c) {
        std::string hall = kitchen_hall(c);
        if (!consts::is_hall(hall)) {
            c.flash("Select a hall.", "warning");
            return c.redirect_to("main.dashboard");
        }
        auto today = core::now().date, tomorrow = today.add_days(1);
        std::vector<meals::DaySummary> week;
        for (int i = 0; i < 7; ++i) week.push_back(meals::day_summary(hall, today.add_days(-(6 - i))));
        std::vector<core::Date> menu_dates{today, tomorrow, today.add_days(2)};
        auto menus = routine::menus_for(hall, menu_dates);
        json menus_json = json::object();
        for (auto& d : menu_dates) {
            json day = json::object();
            for (auto& m : consts::meal_keys()) {
                auto it = menus.find({d, m});
                day[m] = it == menus.end() ? "" : it->second;
            }
            menus_json[d.iso()] = day;
        }
        json labels = json::array(), planned = json::array(), served = json::array();
        for (auto& w : week) {
            labels.push_back(core::strftime(w.date, "%a %d"));
            int64_t p = 0, s = 0;
            for (auto& m : w.meals) {
                p += m.planned;
                s += m.served + m.extra;
            }
            planned.push_back(p);
            served.push_back(s);
        }
        json week_json = {{"labels", labels}, {"planned", planned}, {"served", served}};
        auto [nm, nat] = meals::next_meal();
        Value::List dates_v;
        for (auto& d : menu_dates) dates_v.emplace_back(d);
        return c.render("kitchen/dashboard.html",
                        ctx({{"hall", Value(hall)},
                             {"today", Value(today)},
                             {"tomorrow", Value(tomorrow)},
                             {"t", meals::day_summary(hall, today).value()},
                             {"tm", meals::day_summary(hall, tomorrow).value()},
                             {"menus_json", view::from_json_text(menus_json.dump())},
                             {"week_json", view::from_json_text(week_json.dump())},
                             {"menu_dates", Value(std::move(dates_v))},
                             {"next_meal", Value::tuple({Value(nm), Value(nat)})}}));
    });

    a.route("kitchen.post_menu", "/kitchen/menu", POST, roles_required(kRoles), [](Ctx& c) {
        std::string hall = kitchen_hall(c);
        if (!consts::is_hall(hall)) {
            c.flash("Not allowed.", "danger");
            return c.redirect_to("kitchen.dashboard");
        }
        auto d = core::Date::parse(c.req.form.get("date"));
        if (!d) {
            c.flash("Invalid date.", "danger");
            return c.redirect_to("kitchen.dashboard");
        }
        auto weekly = routine::get(hall);
        db::Transaction tx;
        for (auto& meal : consts::meal_keys()) {
            std::string items = core::trim(c.req.form.get(meal));
            auto r = weekly.find({d->weekday(), meal});
            if (r != weekly.end() && core::trim(r->second) == items) items.clear();   // same as the routine → follow it
            auto row = db::one<models::DailyMenu>("SELECT * FROM daily_menus WHERE hall = ? AND date = ? AND meal_type = ?",
                                                  {hall, *d, meal}, models::DailyMenu::from_row);
            if (!items.empty()) {
                std::string text = core::u8_take(items, 500);
                if (!row)
                    db::exec("INSERT INTO daily_menus (hall, date, meal_type, items, posted_by, updated_at) VALUES (?,?,?,?,?,?)",
                             {hall, *d, meal, text, c.me().id, core::now()});
                else
                    db::exec("UPDATE daily_menus SET items = ?, posted_by = ?, updated_at = ? WHERE id = ?", {text, c.me().id, core::now(), row->id});
            } else if (row) {
                db::exec("DELETE FROM daily_menus WHERE id = ?", {row->id});
            }
        }
        tx.commit();
        c.flash("Menu for " + core::strftime(*d, "%A, %d %b") + " saved — students can see it now.", "success");
        if (c.me().role != "cook") return c.redirect_to("kitchen.dashboard", {{"hall", hall}});
        return c.redirect_to("kitchen.dashboard");
    });
}

}  // namespace routes
