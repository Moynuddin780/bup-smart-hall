// Notices: hall admins send messages; everyone has an inbox (old routes/notices.py).
#include "core/strings.hpp"
#include "routes/routes.hpp"
#include "services/constants.hpp"

namespace routes {

using namespace app;

void register_notices(App& a) {
    a.route("notices.inbox", "/notices/inbox", GET, login_required(), [](Ctx& c) {
        auto rows = db::all<models::Notification>("SELECT * FROM notifications WHERE user_id = ? ORDER BY created_at DESC LIMIT 100",
                                                  {c.me().id}, models::Notification::from_row);
        std::vector<int64_t> unread;
        for (auto& n : rows)
            if (!n.is_read) unread.push_back(n.id);
        if (!unread.empty()) {
            db::Params p;
            for (auto id : unread) p.emplace_back(id);
            db::exec("UPDATE notifications SET is_read = 1 WHERE id IN " + in_list(unread.size()), p);
        }
        return c.render("notices/inbox.html", ctx({{"rows", obj::list(rows, obj::notification)}, {"unread_ids", int_list(unread)}}));
    });

    a.route("notices.compose", "/notices/", GET_POST, roles_required(kWriters), [](Ctx& c) {
        static const std::vector<std::pair<std::string, std::string>> kTargets = {
            {"all", "Everyone in the hall"}, {"student", "Students only"}, {"cook", "Cooks only"},
            {"distributor", "Meal distributors only"}};
        if (c.req.method == "POST") {
            std::string title = core::trim(c.req.form.get("title"));
            std::string message = core::trim(c.req.form.get("message"));
            std::string target = c.req.form.get("target", "all");
            std::vector<std::string> requested =
                c.me().role == "superadmin" ? c.req.form.getlist("halls") : std::vector<std::string>{c.me().hall_or_empty()};
            std::vector<std::string> halls;
            for (auto& h : requested)
                if (c.me().can_write_hall(h)) halls.push_back(h);
            if (title.empty() || message.empty() || halls.empty()) {
                c.flash("Title, message and at least one hall are required.", "warning");
                return c.redirect_to("notices.compose");
            }
            std::string sql = "SELECT id FROM users WHERE hall IN " + in_list(halls.size()) + " AND is_active = 1 AND id != ?";
            auto p = str_params(halls);
            p.emplace_back(c.me().id);
            if (target == "student" || target == "cook" || target == "distributor") {
                sql += " AND role = ?";
                p.emplace_back(target);
            }
            sql += " ORDER BY id";
            std::string type = c.req.form.get("type", "info");
            int n = 0;
            auto now = core::now();
            db::Transaction tx;
            db::each(sql, p, [&](const db::Row& r) {
                db::exec("INSERT INTO notifications (user_id, sender_id, title, message, type, is_read, created_at) VALUES (?,?,?,?,?,0,?)",
                         {r.i(0), c.me().id, title, message, type, now});
                ++n;
            });
            tx.commit();
            c.flash("Notice sent to " + std::to_string(n) + " user(s).", "success");
            return c.redirect_to("notices.compose");
        }
        Value::List sent;
        db::each("SELECT title, message, type, MAX(created_at), COUNT(id) FROM notifications WHERE sender_id = ? "
                 "GROUP BY title, message, type ORDER BY MAX(created_at) DESC LIMIT 30",
                 {c.me().id}, [&](const db::Row& r) {
                     sent.push_back(Value::tuple({r.null(0) ? Value::none() : Value(r.s(0)), r.null(1) ? Value::none() : Value(r.s(1)),
                                                  r.null(2) ? Value::none() : Value(r.s(2)),
                                                  Value(core::DateTime::parse(r.s(3))), Value(r.i(4))}));
                 });
        auto targets = std::make_shared<view::Dict>();
        for (auto& [k, v] : kTargets) targets->set(k, Value(v));
        return c.render("notices/compose.html", ctx({{"targets", Value(targets)}, {"sent", Value(std::move(sent))}}));
    });
}

}  // namespace routes
