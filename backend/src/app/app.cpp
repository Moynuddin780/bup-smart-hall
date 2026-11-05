#include "app/app.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <iostream>

#include "app/objects.hpp"
#include "core/config.hpp"
#include "core/strings.hpp"
#include "db/sqlite.hpp"
#include "routes/routes.hpp"
#include "services/constants.hpp"
#include "services/meals.hpp"
#include "services/routine.hpp"

namespace app {

using view::CallArgs;
using view::Dict;

App& App::instance() {
    static App a;
    return a;
}

// ── template filters that belong to this app (app/__init__.py) ───────────────
namespace {
void register_app_filters(view::Environment& env) {
    env.add_filter("dt", [](view::Environment&, const Value& v, const CallArgs& a) -> Value {
        std::string fmt = a.get(0, "fmt", Value("%d %b %Y, %I:%M %p")).to_string();
        if (!v.truthy()) return Value("—");
        if (v.type() == Value::Type::DateTime) return Value(core::strftime(v.datetime(), fmt));
        if (v.type() == Value::Type::Date) return Value(core::strftime(v.date(), fmt));
        return Value(v.to_string());
    });
    env.add_filter("tk", [](view::Environment&, const Value& v, const CallArgs& a) -> Value {
        if (v.is_null()) return Value("—");
        int places = static_cast<int>(a.get(0, "places", Value(2)).as_int());
        return Value("৳" + core::thousands(v.as_double(), places));
    });
    env.add_filter("ago", [](view::Environment&, const Value& v, const CallArgs&) -> Value {
        if (!v.truthy() || v.type() != Value::Type::DateTime) return Value("—");
        int64_t s = static_cast<int64_t>(std::floor((core::now() - v.datetime()).total_seconds()));
        struct U {
            int64_t size;
            const char* name;
        };
        for (U u : {U{86400, "day"}, U{3600, "hour"}, U{60, "minute"}}) {
            if (s >= u.size) {
                int64_t n = s / u.size;
                return Value(std::to_string(n) + " " + u.name + (n > 1 ? "s" : "") + " ago");
            }
        }
        return Value("just now");
    });
    env.add_filter("hall_name", [](view::Environment&, const Value& v, const CallArgs&) -> Value {
        if (v.is_str())
            if (auto h = consts::hall(v.str())) return Value(h->name);
        if (v.truthy()) return Value(v.to_string());
        return Value("—");
    });
    env.add_global("range", Value::function("range", [](const CallArgs& a) {
        int64_t s = 0, e = 0, st = 1;
        if (a.pos.size() == 1) e = a.pos[0].as_int();
        else if (a.pos.size() >= 2) {
            s = a.pos[0].as_int();
            e = a.pos[1].as_int();
            if (a.pos.size() > 2) st = a.pos[2].as_int();
        }
        Value::List out;
        for (int64_t i = s; st > 0 ? i < e : i > e; i += st) out.push_back(Value(i));
        return Value(std::move(out));
    }));
    env.add_global("dict", Value::function("dict", [](const CallArgs& a) {
        auto d = std::make_shared<Dict>();
        if (!a.pos.empty() && a.pos[0].is_dict()) *d = *a.pos[0].dict();
        for (auto& [k, v] : a.kw) d->set(Value(k), v);
        return Value(d);
    }));
}
}  // namespace

void App::init() {
    const auto& cfg = core::config();
    namespace fs = std::filesystem;
    for (auto& d : {cfg.instance_dir, cfg.faces_dir, cfg.avatars_dir, cfg.exports_dir, cfg.attach_dir}) fs::create_directories(d);
    db::configure(cfg.database_path);
    models::create_schema();
    http::SessionStore::ensure_table();
    models::seed_defaults();
    routine::seed_defaults();
    env_ = std::make_unique<view::Environment>(cfg.templates_dir, cfg.debug);
    register_app_filters(*env_);
    route("static", "/static/<path:filename>", {"GET"}, nullptr, [](Ctx& c) {
        namespace fs = std::filesystem;
        const auto& root = core::config().static_dir;
        std::error_code ec;
        fs::path p = fs::weakly_canonical(fs::path(root) / c.req.view_args["filename"], ec);
        fs::path base = fs::weakly_canonical(root, ec);
        if (ec || p.string().rfind(base.string() + "/", 0) != 0 || !fs::is_regular_file(p)) c.abort(404);
        auto r = http::Response::file(p.string(), "", false, -1);
        r.headers.emplace_back("Cache-Control", "no-cache");
        return r;
    });
    routes::register_all(*this);
}

void App::route(const std::string& endpoint, const std::string& pattern, std::vector<std::string> methods, Guard guard,
                Handler handler, bool csrf_exempt) {
    const auto& rule = router_.add(endpoint, pattern, std::move(methods));
    if (static_cast<size_t>(rule.index) >= entries_.size()) entries_.resize(static_cast<size_t>(rule.index) + 1);
    entries_[static_cast<size_t>(rule.index)] = Entry{std::move(guard), std::move(handler), csrf_exempt};
}

// ── Ctx ──────────────────────────────────────────────────────────────────────
const models::User& Ctx::me() const {
    if (!user) throw http::Abort(401);
    return *user;
}

std::string Ctx::url_for(const std::string& endpoint, const http::UrlValues& values, const std::string& anchor) const {
    return App::instance().router().build(endpoint, values, anchor);
}

bool Ctx::wants_json() const { return req.is_json() || core::starts_with(req.path, "/api/"); }

http::Response Ctx::render(const std::string& tpl, const Vars& vars) {
    Vars ctx = base_context(*this);
    if (vars)
        for (auto& [k, v] : vars->entries) ctx->set(k, v);
    obj::clear_cache();
    std::string html;
    try {
        html = App::instance().env().render(tpl, ctx);
    } catch (...) {
        obj::clear_cache();
        throw;
    }
    obj::clear_cache();
    return http::Response::html(std::move(html));
}

namespace {
Value request_object(Ctx& c) {
    auto args = std::make_shared<Dict>();
    for (auto& [k, v] : c.req.args.items)
        if (!args->find(Value(k))) args->set(Value(k), Value(v));
    Value view_args = Value::none();
    if (!c.req.endpoint.empty()) {
        auto va = std::make_shared<Dict>();
        for (auto& [k, v] : c.req.view_args) va->set(Value(k), Value(v));
        view_args = Value(va);
    }
    Value endpoint = c.req.endpoint.empty() ? Value::none() : Value(c.req.endpoint);
    http::Request* req = &c.req;
    return obj::object("Request", "request", [req, args, view_args, endpoint](std::string_view n) -> Value {
        if (n == "endpoint") return endpoint;
        if (n == "view_args") return view_args;
        if (n == "args") return Value(args);
        if (n == "full_path") return Value(req->full_path());
        if (n == "path") return Value(req->path);
        if (n == "method") return Value(req->method);
        if (n == "url") return Value(req->url());
        if (n == "referrer") return req->referrer().empty() ? Value::none() : Value(req->referrer());
        if (n == "is_json") return Value(req->is_json());
        return Value();
    });
}
}  // namespace

Vars base_context(Ctx& c) {
    auto d = std::make_shared<Dict>();
    Ctx* cp = &c;
    d->set("HALLS", consts::halls_value());
    d->set("ROLES", consts::roles_value());
    d->set("MEALS", consts::meals_value());
    d->set("MEAL_STATUS", consts::meal_status_value());
    d->set("COMPLAINT_STATUS", consts::complaint_status_value());
    d->set("COMPLAINT_PRIORITY", consts::complaint_priority_value());
    d->set("PAYMENT_METHODS", consts::payment_methods_value());
    d->set("now", Value(core::now()));
    d->set("APP_NAME", Value("BUP Smart Hall"));
    d->set("request", request_object(c));
    d->set("current_user", c.user ? obj::user(*c.user) : obj::anonymous_user());
    d->set("url_for", Value::function("url_for", [cp](const CallArgs& a) {
        std::string endpoint = a.get(0, "endpoint").to_string();
        http::UrlValues values;
        std::string anchor;
        for (auto& [k, v] : a.kw) {
            if (k == "_anchor") {
                anchor = v.to_string();
                continue;
            }
            if (k == "_external" || k == "_scheme" || k == "_method") continue;
            if (v.is_null()) continue;
            if (v.is_sequence()) {
                for (auto& x : v.items()) values.emplace_back(k, x.to_string());
                continue;
            }
            values.emplace_back(k, v.to_string());
        }
        return Value(cp->url_for(endpoint, values, anchor));
    }));
    d->set("csrf_token", Value::function("csrf_token", [cp](const CallArgs&) { return Value(cp->session.csrf_token()); }));
    auto flashes = std::make_shared<std::optional<std::vector<std::pair<std::string, std::string>>>>();
    d->set("get_flashed_messages", Value::function("get_flashed_messages", [cp, flashes](const CallArgs& a) {
        if (!*flashes) *flashes = cp->session.pop_flashes();
        bool with_cat = a.get(0, "with_categories", Value(false)).truthy();
        Value::List out;
        for (auto& [cat, msg] : **flashes) out.push_back(with_cat ? Value::tuple({Value(cat), Value(msg)}) : Value(msg));
        return Value(std::move(out));
    }));
    if (c.user) {
        // weekly food routine of a hall (every dashboard) and today's menu (students' and cooks' dashboards)
        d->set("food_routine", Value::function("food_routine", [](const CallArgs& a) {
            std::string h = a.get(0, "hall").to_string();
            return consts::is_hall(h) ? routine::table_value(h) : Value::none();
        }));
        d->set("todays_menu", Value::function("todays_menu", [](const CallArgs& a) {
            std::string h = a.get(0, "hall").to_string();
            return consts::is_hall(h) ? routine::today_value(h) : Value::none();
        }));
        auto cm = meals::current_meal();
        d->set("current_meal", cm ? Value(*cm) : Value::none());
        d->set("unread_count",
               Value(db::scalar_int("SELECT COUNT(id) FROM notifications WHERE user_id = ? AND is_read = 0", {c.user->id})));
        if (c.user->is_monitor()) {
            auto halls = c.user->readable_halls();
            db::Params p;
            for (auto& h : halls) p.emplace_back(h);
            d->set("open_complaints",
                   Value(halls.empty() ? 0 : db::scalar_int("SELECT COUNT(id) FROM complaints WHERE hall IN (" +
                                                                db::placeholders(halls.size()) + ") AND status = 'pending'", p)));
        }
    }
    return d;
}

// ── guards ───────────────────────────────────────────────────────────────────
std::string home_for(const Ctx& c, const models::User& u) {
    if (u.role == "student") return c.url_for("student.dashboard");
    if (u.role == "cook") return c.url_for("kitchen.dashboard");
    if (u.role == "distributor") return c.url_for("service.home");
    return c.url_for("main.dashboard");
}

Guard login_required() {
    return [](Ctx& c) -> std::optional<http::Response> {
        if (c.authenticated()) return std::nullopt;
        c.flash("Please sign in to continue.", "warning");
        // Flask-Login builds ?next= with urllib's urlencode (everything quoted, "/" → %2F)
        return c.redirect(c.url_for("auth.login") + "?next=" + core::url_quote_plus(c.req.url(), ""));
    };
}

Guard roles_required(std::vector<std::string> roles) {
    return [roles](Ctx& c) -> std::optional<http::Response> {
        if (!c.authenticated()) return c.redirect_to("auth.login", {{"next", c.req.full_path()}});
        if (std::find(roles.begin(), roles.end(), c.user->role) == roles.end()) {
            if (c.wants_json()) return http::Response::json({{"ok", false}, {"msg", "Access denied."}}, 403);
            c.flash("You do not have access to that page.", "danger");
            return c.redirect(home_for(c, *c.user));
        }
        return std::nullopt;
    };
}

void require_hall_read(const Ctx& c, const std::string& hall) {
    if (!c.user || !c.user->can_read_hall(hall)) throw http::Abort(403);
}

void require_hall_write(const Ctx& c, const std::string& hall) {
    if (!c.user || !c.user->can_write_hall(hall)) throw http::Abort(403);
}

HallArg hall_arg(const Ctx& c, bool default_all) {
    auto halls = c.user ? c.user->readable_halls() : std::vector<std::string>{};
    std::string h = c.req.args.get("hall");
    if (std::find(halls.begin(), halls.end(), h) != halls.end()) return {{h}, h};
    if (!default_all && !halls.empty()) halls.resize(1);
    return {halls, ""};
}

std::string safe_next(const Ctx& c, const std::string& fallback) {
    std::string nxt = c.req.values("next");
    if (core::starts_with(nxt, "/") && !core::starts_with(nxt, "//") && nxt.find('\\') == std::string::npos) return nxt;
    return fallback;
}

std::optional<core::Date> parse_date(const std::string& s) { return core::Date::parse(s); }

std::string form_trim(const http::Request& r, const char* key) { return core::trim(r.form.get(key)); }

models::OptStr or_none(const std::string& s) {
    if (s.empty()) return std::nullopt;
    return s;
}

// ── pipeline ─────────────────────────────────────────────────────────────────
http::Response App::error_page(Ctx& c, int code) {
    struct E {
        int code;
        const char *title, *msg;
    };
    static const E kErrors[] = {
        {400, "Session expired", "Your form expired. Please go back, refresh and try again."},
        {403, "Access denied", "You do not have permission for this page."},
        {404, "Not found", "The page you are looking for does not exist."},
        {405, "Method not allowed", "The method is not allowed for the requested URL."},
        {413, "Upload too large", "Files must be under 32 MB in total."},
        {500, "Server error", "Something went wrong on our side. Please try again."},
    };
    const E* e = &kErrors[5];
    for (auto& x : kErrors)
        if (x.code == code) e = &x;
    if (c.wants_json()) return http::Response::json({{"ok", false}, {"msg", e->msg}}, code);
    try {
        auto v = vars();
        v->set("code", Value(code));
        v->set("title", Value(e->title));
        v->set("msg", Value(e->msg));
        auto r = c.render("errors/error.html", v);
        r.status = code;
        return r;
    } catch (const std::exception& ex) {
        std::cerr << "[error page] " << ex.what() << std::endl;
        return http::Response::text(std::string(e->title) + "\n", "text/plain; charset=utf-8", code);
    }
}

http::Response App::handle(Ctx& c) {
    auto m = router_.match(c.req.method, c.req.path);
    if (!m.redirect_to.empty())
        return http::Response::redirect(m.redirect_to + (c.req.query_string.empty() ? "" : "?" + c.req.query_string), 308);
    if (m.method_not_allowed) return error_page(c, 405);
    if (!m.rule) return error_page(c, 404);
    c.req.endpoint = m.rule->endpoint;
    c.req.view_args = m.args;
    const Entry& entry = entries_[static_cast<size_t>(m.rule->index)];

    // Flask-WTF CSRFProtect
    if (c.req.method == "POST" && core::config().csrf_enabled && !entry.csrf_exempt) {
        std::string token = c.req.form.get("csrf_token");
        if (token.empty()) token = c.req.header("x-csrftoken");
        if (token.empty()) token = c.req.header("x-csrf-token");
        if (token.empty() || c.session.csrf.empty() || token != c.session.csrf) return error_page(c, 400);
    }
    // app.before_request: force_password_change
    if (c.user && c.user->must_change_password) {
        const auto& ep = c.req.endpoint;
        if (ep != "auth.change_password" && ep != "auth.logout" && ep != "static" && ep != "main.user_photo")
            return c.redirect_to("auth.change_password");
    }
    if (entry.guard)
        if (auto r = entry.guard(c)) return std::move(*r);
    return entry.handler(c);
}

http::Response App::dispatch(http::Request& req) {
    http::Session session;
    // static files and the health probe never touch the session store
    bool is_static = core::starts_with(req.path, "/static/") || req.path == "/healthz";
    if (!is_static) session = http::SessionStore::load(req.cookies.count(http::SessionStore::kCookie) ? req.cookies[http::SessionStore::kCookie] : "");
    Ctx c{req, session, std::nullopt};
    if (session.user_id) {
        auto u = models::user_by_id(*session.user_id);
        if (u && u->is_active) c.user = std::move(u);
    }
    http::Response res;
    try {
        res = handle(c);
    } catch (const http::Abort& a) {
        res = error_page(c, a.code == 401 ? 403 : a.code);
    } catch (const std::exception& ex) {
        std::cerr << "[" << core::strftime(core::real_now(), "%Y-%m-%d %H:%M:%S") << "] ERROR " << req.method << " "
                  << req.path << ": " << ex.what() << std::endl;
        res = error_page(c, 500);
    }
    obj::clear_cache();
    if (!is_static) {
        std::string old_id = session.id;
        try {
            http::SessionStore::save(session);
        } catch (const std::exception& ex) {
            std::cerr << "[session] " << ex.what() << std::endl;
        }
        if (!session.id.empty() && session.id != old_id) {
            std::string cookie = std::string(http::SessionStore::kCookie) + "=" + session.id + "; HttpOnly; Path=/; SameSite=Lax";
            if (session.remember) cookie += "; Max-Age=" + std::to_string(365 * 86400);
            if (core::config().secure_cookies || req.secure) cookie += "; Secure";
            res.headers.emplace_back("Set-Cookie", cookie);
        }
        res.headers.emplace_back("Vary", "Cookie");
    }
    return res;
}

}  // namespace app
