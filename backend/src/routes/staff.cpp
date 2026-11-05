// Staff accounts: super admin manages every staff role, a hall admin manages cooks and
// meal distributors of their own hall (old routes/staff.py).
#include "core/strings.hpp"
#include "routes/routes.hpp"
#include "services/constants.hpp"

namespace routes {

using namespace app;
using models::User;

namespace {
std::vector<std::string> manageable_roles(const Ctx& c) {
    if (c.me().role == "superadmin") return consts::kStaffRoles;
    return {"cook", "distributor"};
}

bool can_manage(const Ctx& c, const User& u) {
    if (!contains(manageable_roles(c), u.role) || u.id == c.me().id) return false;
    return c.me().role == "superadmin" || u.hall == c.me().hall;
}

// returns an error message, or "" when the account fields were applied
std::string apply(const Ctx& c, User& u, const http::MultiDict& f, bool creating) {
    std::string name = core::trim(f.get("full_name"));
    if (!name.empty()) u.full_name = name;
    else if (u.full_name.empty()) u.full_name = u.username;
    u.email = or_none(core::trim(f.get("email")));
    u.phone = or_none(core::trim(f.get("phone")));
    std::string role = f.has("role") ? f.get("role") : u.role;
    if (!contains(manageable_roles(c), role)) return "Invalid role.";
    u.role = role;
    if (consts::role(role)->hall_bound) {
        std::string hall = c.me().role == "superadmin" ? f.get("hall") : c.me().hall_or_empty();
        if (!consts::is_hall(hall)) return "Select a hall for this role.";
        u.hall = hall;
    } else {
        u.hall.reset();
    }
    std::string pw = f.get("password");
    if (creating && core::u8_len(pw) < 6) return "Password must be at least 6 characters.";
    if (!pw.empty()) {
        if (core::u8_len(pw) < 6) return "Password must be at least 6 characters.";
        u.set_password(pw);
    }
    return "";
}

Vars form_vars(const Ctx& c, const Value& u, const Value& form) {
    return ctx({{"u", u}, {"roles", consts::string_list(manageable_roles(c))}, {"form", form}});
}
}  // namespace

void register_staff(App& a) {
    a.route("staff.index", "/staff/", GET, roles_required(kWriters), [](Ctx& c) {
        auto roles = manageable_roles(c);
        std::string sql = "SELECT * FROM users WHERE role IN " + in_list(roles.size());
        auto p = str_params(roles);
        if (c.me().role == "admin") {
            sql += " AND hall = ?";
            p.emplace_back(c.me().hall_or_empty());
        }
        sql += " ORDER BY role, hall, full_name";
        auto users = db::all<User>(sql, p, User::from_row);
        Value::List groups;
        for (auto& r : roles) {
            std::vector<User> of_role;
            for (auto& u : users)
                if (u.role == r) of_role.push_back(u);
            groups.push_back(Value::tuple({Value(r), consts::roles_value().dict()->get(Value(r)), obj::list(of_role, obj::user)}));
        }
        return c.render("staff/index.html", ctx({{"groups", Value(std::move(groups))}}));
    });

    a.route("staff.add", "/staff/add", GET_POST, roles_required(kWriters), [](Ctx& c) {
        if (c.req.method == "POST") {
            std::string uname = core::trim(c.req.form.get("username"));
            if (uname.empty() || models::user_by_username(uname)) {
                c.flash("Username is empty or already taken.", "danger");
                return c.render("staff/form.html", form_vars(c, Value::none(), form_dict(c.req)));
            }
            User u;
            u.username = uname;
            u.role = c.req.form.get("role");
            std::string err = apply(c, u, c.req.form, true);
            if (!err.empty()) {
                c.flash(err, "danger");
                return c.render("staff/form.html", form_vars(c, Value::none(), form_dict(c.req)));
            }
            models::insert(u);
            c.flash(u.role_label() + " account “" + uname + "” created.", "success");
            return c.redirect_to("staff.index");
        }
        return c.render("staff/form.html", form_vars(c, Value::none(), view::Dict::make({{"role", c.req.args.get("role")}})));
    });

    a.route("staff.edit", "/staff/<int:uid>/edit", GET_POST, roles_required(kWriters), [](Ctx& c) {
        auto u = models::user_by_id(view_int(c, "uid"));
        if (!u) c.abort(404);
        if (!can_manage(c, *u)) c.abort(403);
        if (c.req.method == "POST") {
            User changed = *u;
            std::string err = apply(c, changed, c.req.form, false);
            changed.is_active = c.req.form.get("active") == "on";
            if (!err.empty()) {
                c.flash(err, "danger");
            } else {
                models::update(changed);
                c.flash("Account updated.", "success");
                return c.redirect_to("staff.index");
            }
        }
        return c.render("staff/form.html", form_vars(c, obj::user(*u), view::Dict::make()));
    });

    a.route("staff.delete", "/staff/<int:uid>/delete", POST, roles_required(kWriters), [](Ctx& c) {
        auto u = models::user_by_id(view_int(c, "uid"));
        if (!u) c.abort(404);
        if (!can_manage(c, *u)) c.abort(403);
        db::exec("DELETE FROM users WHERE id = ?", {u->id});
        c.flash("Account deleted.", "success");
        return c.redirect_to("staff.index");
    });
}

}  // namespace routes
