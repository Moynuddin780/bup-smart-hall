// System settings for the super admin: meal windows, meal-change deadline, curfew (old routes/settings.py).
#include "core/config.hpp"
#include "core/strings.hpp"
#include "routes/routes.hpp"
#include "services/camera.hpp"
#include "services/constants.hpp"
#include "services/face.hpp"
#include "services/meals.hpp"
#include "services/movement.hpp"
#include "services/settings.hpp"

namespace routes {

using namespace app;

namespace {
struct Invalid : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// Python int(): optional sign, surrounding whitespace
int py_int(const std::string& s_in) {
    std::string s = core::trim(s_in);
    size_t i = (!s.empty() && (s[0] == '-' || s[0] == '+')) ? 1 : 0;
    if (i >= s.size() || !core::is_digits(s.substr(i)) || s.size() > 9)
        throw Invalid("invalid literal for int() with base 10: '" + s_in + "'");
    return std::stoi(s);
}

core::Time hm(const std::string& s) {
    auto t = core::Time::parse_hm(s);
    if (!t) throw Invalid("invalid time '" + s + "'");
    return *t;
}
}  // namespace

void register_settings(App& a) {
    a.route("settings.index", "/settings/", GET_POST, roles_required({"superadmin"}), [](Ctx& c) {
        if (c.req.method == "POST") {
            if (c.req.form.get("action") == "reset") {
                for (const char* k : {"meal_schedule", "cutoff_hour", "service_grace_min", "late_hour"}) settings::remove(k);
                c.flash("Settings restored to defaults.", "info");
                return c.redirect_to("settings.index");
            }
            json sched = json::object();
            int cutoff = 0, grace = 0, late = 0;
            try {
                std::optional<core::Time> prev_end;
                for (auto& k : consts::meal_keys()) {
                    if (!c.req.form.has(k + "_start") || !c.req.form.has(k + "_end")) throw Invalid("'" + k + "_start'");
                    std::string s = c.req.form.get(k + "_start"), e = c.req.form.get(k + "_end");
                    std::string title = core::title(k);
                    if (hm(s) >= hm(e)) throw Invalid(title + " must end after it starts.");
                    if (prev_end && hm(s) < *prev_end) throw Invalid(title + " overlaps the previous meal.");
                    prev_end = hm(e);
                    sched[k] = {{"start", s}, {"end", e}};
                }
                cutoff = py_int(c.req.form.get("cutoff_hour", "2"));
                grace = py_int(c.req.form.get("service_grace_min", "30"));
                late = py_int(c.req.form.get("late_hour", "23"));
                if (cutoff < 0 || cutoff > 7) throw Invalid("Deadline hour must be between 00 and 07 (before breakfast).");
                if (cutoff >= hm(sched["breakfast"]["start"].get<std::string>()).hour)
                    throw Invalid("Deadline must be before breakfast starts.");
                if (grace < 0 || grace > 120 || late < 18 || late > 23) throw Invalid("Grace must be 0–120 min and curfew 18–23 h.");
            } catch (const Invalid& e) {
                c.flash(std::string("Not saved: ") + e.what(), "danger");
                return c.redirect_to("settings.index");
            }
            db::Transaction tx;
            settings::put("meal_schedule", sched);
            settings::put("cutoff_hour", cutoff);
            settings::put("service_grace_min", grace);
            settings::put("late_hour", late);
            tx.commit();
            c.flash("Settings saved. Students see the new times immediately.", "success");
            return c.redirect_to("settings.index");
        }
        return c.render("settings/index.html",
                        ctx({{"schedule", meals::schedule_display()},
                             {"cutoff", Value(meals::get_cutoff_hour())},
                             {"grace", Value(meals::get_grace_minutes())},
                             {"late", Value(movement::late_hour())},
                             {"engine", engine_value()},
                             {"ffmpeg", Value(true)},
                             {"running", obj::strings(camera::running_keys())},
                             {"threshold", Value(face::threshold())}}));
    });
}

}  // namespace routes
