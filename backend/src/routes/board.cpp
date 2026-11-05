// Notice board: programs and announcements posted by the hall office; everyone else reads (old routes/board.py).
#include "routes/board.hpp"

#include <filesystem>

#include "core/strings.hpp"
#include "routes/routes.hpp"
#include "services/attachments.hpp"
#include "services/constants.hpp"
#include "services/notify.hpp"

namespace routes {

using namespace app;
using models::Announcement;

namespace {
std::vector<std::string> viewer_halls(const models::User& u) {
    if (u.is_monitor()) return u.readable_halls();
    if (u.hall && consts::is_hall(*u.hall)) return {*u.hall};
    return {};
}

// "FROM announcements WHERE <visible>" + params
std::pair<std::string, db::Params> visible(const models::User& u) {
    auto halls = viewer_halls(u);
    std::string sql = " FROM announcements WHERE (hall IS NULL OR hall IN " + in_list(halls.size()) + ")";
    auto p = str_params(halls);
    if (!u.is_monitor()) {
        sql += " AND (expires_on IS NULL OR expires_on >= ?)";
        p.emplace_back(core::now().date);
    }
    return {sql, p};
}

bool can_manage(const models::User& u, const Value& a_hall, const Value& a_created_by) {
    if (u.role == "superadmin") return true;
    if (a_created_by.is_int() && a_created_by.as_int() == u.id) return true;
    return contains(consts::kMonitorRoles, u.role) && a_hall.is_str() && u.can_write_hall(a_hall.str());
}

bool can_manage(const models::User& u, const Announcement& a) {
    return can_manage(u, a.hall ? Value(*a.hall) : Value::none(), a.created_by ? Value(*a.created_by) : Value::none());
}

Announcement get_notice(Ctx& c, int64_t nid) {
    auto a = db::one<Announcement>("SELECT * FROM announcements WHERE id = ?", {nid}, Announcement::from_row);
    if (!a) c.abort(404);
    if (a->hall && !contains(viewer_halls(c.me()), *a->hall)) c.abort(403);
    return *a;
}

// validates the form and applies it to `a`; returns an error message or ""
std::string save_form(Ctx& c, Announcement& a) {
    const auto& f = c.req.form;
    std::string title = core::u8_take(core::trim(f.get("title")), 200), body = core::trim(f.get("body"));
    std::string target = f.get("hall");
    auto halls = c.me().readable_halls();
    std::optional<std::string> hall;
    bool bad_hall = false;
    if (target == "all" && halls.size() == consts::hall_keys().size()) hall.reset();
    else if (contains(halls, target)) hall = target;
    else if (halls.size() == 1) hall = halls[0];
    else bad_hall = true;
    if (title.empty() || body.empty() || bad_hall) return "Title, details and the hall are required.";
    std::optional<core::DateTime> event_at;
    if (!f.get("event_date").empty()) {
        std::string t = f.get("event_time").empty() ? "00:00" : f.get("event_time");
        event_at = core::DateTime::parse(f.get("event_date") + "T" + t);
        if (!event_at) return "Invalid program date or time.";
    }
    std::optional<core::Date> expires_on;
    if (!f.get("expires_on").empty()) {
        expires_on = core::Date::parse(f.get("expires_on"));
        if (!expires_on) return "Invalid \"show until\" date.";
    }
    a.title = title;
    a.body = core::u8_take(body, 10000);
    a.hall = hall;
    a.category = consts::is_notice_category(f.get("category")) ? f.get("category") : "general";
    a.event_at = event_at;
    a.venue = or_none(core::u8_take(core::trim(f.get("venue")), 120));
    a.pinned = !f.get("pinned").empty();
    a.expires_on = expires_on;
    a.updated_at = core::now();
    const auto* up = c.req.file("attachment");
    if (up && !up->filename.empty()) {
        auto name = attachments::save(up, "notice", true);
        if (!name) return "The attachment must be a PDF or an image (JPG/PNG/WEBP).";
        attachments::remove(a.attachment);
        a.attachment = name;
        a.attachment_name = core::u8_last(up->filename, 255);
    } else if (!f.get("remove_attachment").empty() && a.attachment) {
        attachments::remove(a.attachment);
        a.attachment.reset();
        a.attachment_name.reset();
    }
    return "";
}

Vars form_vars(const Value& a, const Value& form) {
    return ctx({{"a", a}, {"form", form}, {"categories", consts::notice_categories_value()}});
}
}  // namespace

namespace board {
std::vector<Announcement> upcoming_events(const models::User& user, int limit) {
    auto [sql, p] = visible(user);
    p.emplace_back(core::now());
    p.emplace_back(limit);
    return db::all<Announcement>("SELECT *" + sql + " AND event_at >= ? ORDER BY event_at LIMIT ?", p, Announcement::from_row);
}

std::vector<Announcement> latest(const models::User& user, int limit) {
    auto [sql, p] = visible(user);
    p.emplace_back(limit);
    return db::all<Announcement>("SELECT *" + sql + " ORDER BY pinned DESC, created_at DESC LIMIT ?", p, Announcement::from_row);
}
}  // namespace board

void register_board(App& a) {
    a.route("board.index", "/board/", GET, login_required(), [](Ctx& c) {
        std::string cat = c.req.args.get("category");
        auto [sql, p] = visible(c.me());
        if (consts::is_notice_category(cat)) {
            sql += " AND category = ?";
            p.emplace_back(cat);
        }
        int64_t page = std::max<int64_t>(1, page_arg(c));
        int64_t total = db::scalar_int("SELECT COUNT(*)" + sql, p);
        auto pp = p;
        pp.emplace_back(int64_t{20});
        pp.emplace_back((page - 1) * 20);
        Value::List items;
        for (auto& x : db::all<Announcement>("SELECT *" + sql + " ORDER BY pinned DESC, created_at DESC LIMIT ? OFFSET ?", pp, Announcement::from_row))
            items.push_back(obj::announcement(x));
        models::User me = c.me();
        Value manage = Value::function("can_manage", [me](const view::CallArgs& args) {
            Value an = args.get(0, "a");
            return Value(can_manage(me, view::get_attr(an, "hall"), view::get_attr(an, "created_by")));
        });
        return c.render("board/index.html", ctx({{"pg", obj::pagination(std::move(items), total, page, 20)},
                                                {"cat", Value(cat)},
                                                {"categories", consts::notice_categories_value()},
                                                {"events", obj::list(board::upcoming_events(c.me(), 6), obj::announcement)},
                                                {"can_post", Value(c.me().is_monitor())},
                                                {"can_manage", manage}}));
    });

    a.route("board.new", "/board/new", GET_POST, roles_required(consts::kMonitorRoles), [](Ctx& c) {
        Announcement a;
        a.created_by = c.me().id;
        if (c.req.method == "POST") {
            std::string err = save_form(c, a);
            if (!err.empty()) {
                c.flash(err, "warning");
                return c.render("board/form.html", form_vars(obj::announcement(a), form_dict(c.req)));
            }
            db::Transaction tx;
            models::insert(a);
            int n = 0;
            if (!c.req.form.get("notify").empty()) {
                std::vector<std::string> halls = a.hall ? std::vector<std::string>{*a.hall} : consts::hall_keys();
                std::vector<int64_t> ids;
                db::each("SELECT id FROM users WHERE is_active = 1 AND hall IN " + in_list(halls.size()), str_params(halls),
                         [&](const db::Row& r) { ids.push_back(r.i(0)); });
                std::string body = core::u8_take(a.body, 500) + (core::u8_len(a.body) > 500 ? "…" : "");
                n = notify::send(ids, "📢 " + a.title, body, a.category == "urgent" ? "alert" : "info",
                                 c.url_for("board.index", {}, "n" + std::to_string(a.id)), c.me().id);
            }
            tx.commit();
            c.flash("Notice published" + (n ? " and " + std::to_string(n) + " people notified." : std::string(".")), "success");
            return c.redirect_to("board.index", {}, "n" + std::to_string(a.id));
        }
        return c.render("board/form.html", form_vars(Value::none(), view::Dict::make()));
    });

    a.route("board.edit", "/board/<int:nid>/edit", GET_POST, roles_required(consts::kMonitorRoles), [](Ctx& c) {
        auto a = get_notice(c, view_int(c, "nid"));
        if (!can_manage(c.me(), a)) c.abort(403);
        if (c.req.method == "POST") {
            auto edited = a;
            std::string err = save_form(c, edited);
            if (!err.empty()) {
                c.flash(err, "warning");
                return c.render("board/form.html", form_vars(obj::announcement(a), form_dict(c.req)));
            }
            models::update(edited);
            c.flash("Notice updated.", "success");
            return c.redirect_to("board.index", {}, "n" + std::to_string(a.id));
        }
        return c.render("board/form.html", form_vars(obj::announcement(a), view::Dict::make()));
    });

    a.route("board.delete", "/board/<int:nid>/delete", POST, roles_required(consts::kMonitorRoles), [](Ctx& c) {
        auto a = get_notice(c, view_int(c, "nid"));
        if (!can_manage(c.me(), a)) c.abort(403);
        attachments::remove(a.attachment);
        db::exec("DELETE FROM announcements WHERE id = ?", {a.id});
        c.flash("Notice deleted.", "info");
        return c.redirect_to("board.index");
    });

    a.route("board.file", "/board/<int:nid>/file", GET, login_required(), [](Ctx& c) {
        auto a = get_notice(c, view_int(c, "nid"));
        if (!a.attachment || (a.expired() && !c.me().is_monitor())) c.abort(404);
        std::string path = attachments::path_of(*a.attachment);
        std::error_code ec;
        if (!std::filesystem::is_regular_file(path, ec)) c.abort(404);
        return Response::file(path, a.attachment_name.value_or(*a.attachment), c.req.args.get("download") == "1", 300);
    });
}

}  // namespace routes
