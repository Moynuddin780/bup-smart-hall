// Weekly food routine: hall admins edit it here; everyone sees it on their dashboard.
#include "routes/routes.hpp"
#include "services/constants.hpp"
#include "services/routine.hpp"

namespace routes {

using namespace app;

void register_routine(App& a) {
    a.route("routine.edit", "/routine/<hall>", GET_POST, roles_required(kWriters), [](Ctx& c) {
        std::string hall = c.req.view_args["hall"];
        if (!consts::is_hall(hall)) c.abort(404);
        require_hall_write(c, hall);
        if (c.req.method == "POST") {
            routine::Table t;
            for (int wd : routine::week_order())
                for (auto& m : consts::meal_keys()) t[{wd, m}] = c.req.form.get(m + "_" + std::to_string(wd));
            routine::save(hall, t, c.me().id);
            c.flash(consts::hall(hall)->name + " food routine saved — everyone sees it on their dashboard.", "success");
            return c.redirect_to("routine.edit", {{"hall", hall}});
        }
        return c.render("routine/edit.html", ctx({{"hall", Value(hall)}, {"rt", routine::table_value(hall)}}));
    });
}

}  // namespace routes
