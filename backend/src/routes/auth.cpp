// Sign in / out, change password, staff account page (old routes/auth.py).
#include "core/strings.hpp"
#include "routes/routes.hpp"
#include "services/students.hpp"

namespace routes {

using namespace app;

void register_auth(App& a) {
    a.route("auth.login", "/login", GET_POST, nullptr, [](Ctx& c) {
        if (c.authenticated()) return c.redirect(home_for(c, *c.user));
        if (c.req.method == "POST") {
            std::string ident = core::trim(c.req.form.get("username"));
            std::string pw = c.req.form.get("password");
            auto user = db::one<models::User>("SELECT * FROM users WHERE username = ? OR email = ? ORDER BY id LIMIT 1",
                                              {ident, ident}, models::User::from_row);
            if (!user && !ident.empty()) {   // students may also sign in with their meal ID
                auto sp = db::one<models::StudentProfile>("SELECT * FROM student_profiles WHERE meal_id = ?", {core::upper(ident)},
                                                          models::StudentProfile::from_row);
                if (sp) user = models::user_by_id(sp->user_id);
            }
            if (user && user->is_active && user->check_password(pw)) {
                user->last_login = core::now();
                models::update(*user);
                c.session.login(user->id, !c.req.form.get("remember").empty());
                c.user = user;
                std::string nxt = c.req.args.get("next");
                bool local = core::starts_with(nxt, "/") && !core::starts_with(nxt, "//") && nxt.find('\\') == std::string::npos;
                if (!nxt.empty() && local) return c.redirect(nxt);
                return c.redirect(home_for(c, *user));
            }
            c.flash("Invalid username or password.", "danger");
        }
        return c.render("auth/login.html");
    });

    a.route("auth.logout", "/logout", GET, nullptr, [](Ctx& c) {
        c.session.logout();
        c.user.reset();
        c.flash("You have been signed out.", "info");
        return c.redirect_to("auth.login");
    });

    a.route("auth.change_password", "/account/password", GET_POST, login_required(), [](Ctx& c) {
        if (c.req.method == "POST") {
            std::string cur = c.req.form.get("current_password");
            std::string nw = c.req.form.get("new_password");
            std::string conf = c.req.form.get("confirm_password");
            models::User u = c.me();
            if (!u.check_password(cur)) c.flash("Current password is incorrect.", "danger");
            else if (core::u8_len(nw) < 6) c.flash("New password must be at least 6 characters.", "warning");
            else if (nw != conf) c.flash("New passwords do not match.", "warning");
            else if (nw == cur) c.flash("Choose a password different from the current one.", "warning");
            else {
                u.set_password(nw);
                u.must_change_password = false;
                models::update(u);
                c.user = u;
                c.flash("Password updated successfully.", "success");
                return c.redirect(home_for(c, u));
            }
        }
        return c.render("auth/change_password.html");
    });

    a.route("auth.account", "/account", GET_POST, login_required(), [](Ctx& c) {
        if (c.me().role == "student") return c.redirect_to("student.profile");
        if (c.req.method == "POST") {
            models::User u = c.me();
            std::string action = c.req.form.get("action");
            if (action == "avatar") {
                if (students::save_avatar(u, c.req.file("avatar"))) c.flash("Profile picture updated.", "success");
                else c.flash("Please choose a valid image (JPG/PNG/WEBP).", "warning");
            } else if (action == "remove_avatar") {
                students::remove_avatar(u);
                c.flash("Profile picture removed.", "info");
            } else {
                std::string name = core::trim(c.req.form.get("full_name", u.full_name));
                if (!name.empty()) u.full_name = name;
                u.email = or_none(form_trim(c.req, "email"));
                u.phone = or_none(form_trim(c.req, "phone"));
                c.flash("Profile saved.", "success");
            }
            models::update(u);
            c.user = u;
            return c.redirect_to("auth.account");
        }
        return c.render("auth/account.html");
    });
}

}  // namespace routes
