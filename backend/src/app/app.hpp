// Application core: routing table, request pipeline, rendering and access guards
// (the C++ counterpart of Flask + Flask-Login + Flask-WTF as the old app used them).
#pragma once
#include <functional>
#include <initializer_list>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "http/http.hpp"
#include "http/router.hpp"
#include "http/session.hpp"
#include "models/models.hpp"
#include "view/template.hpp"

namespace app {

struct Ctx;
using Handler = std::function<http::Response(Ctx&)>;
using Guard = std::function<std::optional<http::Response>(Ctx&)>;
using view::Value;
using Vars = Value::DictP;

class App {
public:
    static App& instance();
    void init();                                   // config, database, templates, routes
    void route(const std::string& endpoint, const std::string& pattern, std::vector<std::string> methods,
               Guard guard, Handler handler, bool csrf_exempt = false);
    http::Response dispatch(http::Request& req);   // full pipeline for one request
    int serve();                                   // blocking HTTP server

    http::Router& router() { return router_; }
    view::Environment& env() { return *env_; }

private:
    struct Entry {
        Guard guard;
        Handler handler;
        bool csrf_exempt;
    };
    http::Response handle(Ctx& c);
    http::Response error_page(Ctx& c, int code);
    http::Router router_;
    std::vector<Entry> entries_;
    std::unique_ptr<view::Environment> env_;
};

struct Ctx {
    http::Request& req;
    http::Session& session;
    std::optional<models::User> user;

    bool authenticated() const { return user.has_value(); }
    const models::User& me() const;
    std::string url_for(const std::string& endpoint, const http::UrlValues& values = {}, const std::string& anchor = "") const;
    void flash(std::string message, std::string category = "message") { session.flash(std::move(message), std::move(category)); }
    http::Response render(const std::string& tpl, const Vars& vars = nullptr);
    http::Response redirect(const std::string& url, int code = 302) const { return http::Response::redirect(url, code); }
    http::Response redirect_to(const std::string& endpoint, const http::UrlValues& values = {}, const std::string& anchor = "") const {
        return http::Response::redirect(url_for(endpoint, values, anchor));
    }
    [[noreturn]] void abort(int code) const { throw http::Abort(code); }
    bool wants_json() const;                         // request.is_json or /api/ path
};

// Template context shared by every page (Flask context processor + Flask globals).
Vars base_context(Ctx& c);
inline Vars vars() { return std::make_shared<view::Dict>(); }

// ── guards (security.py) ─────────────────────────────────────────────────────
Guard login_required();
Guard roles_required(std::vector<std::string> roles);
void require_hall_read(const Ctx& c, const std::string& hall);
void require_hall_write(const Ctx& c, const std::string& hall);
std::string home_for(const Ctx& c, const models::User& u);
struct HallArg {
    std::vector<std::string> halls;
    std::string filter;
};
HallArg hall_arg(const Ctx& c, bool default_all = true);
std::string safe_next(const Ctx& c, const std::string& fallback);

// ── small conversions used by routes ─────────────────────────────────────────
std::optional<core::Date> parse_date(const std::string& s);
std::string form_trim(const http::Request& r, const char* key);   // request.form.get(key, '').strip()
models::OptStr or_none(const std::string& s);                        // value or None when empty

}  // namespace app
