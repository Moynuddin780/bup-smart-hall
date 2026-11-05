#include "http/session.hpp"

#include <json.hpp>

#include "core/datetime.hpp"
#include "core/strings.hpp"
#include "db/sqlite.hpp"

namespace http {

namespace {
constexpr int kRememberDays = 365;   // Flask-Login REMEMBER_COOKIE_DURATION
constexpr int kIdleDays = 31;        // plain (browser-session) cookies: forget server-side after a month idle
}  // namespace

void Session::flash(std::string message, std::string category) {
    flashes.emplace_back(std::move(category), std::move(message));
    modified = true;
}

std::vector<std::pair<std::string, std::string>> Session::pop_flashes() {
    auto out = std::move(flashes);
    flashes.clear();
    if (!out.empty()) modified = true;
    return out;
}

const std::string& Session::csrf_token() {
    if (csrf.empty()) {
        csrf = core::random_hex(20);
        modified = true;
    }
    return csrf;
}

void Session::login(int64_t uid, bool remember_me) {
    user_id = uid;
    remember = remember_me;
    rotate = true;
    modified = true;
}

void Session::logout() {
    user_id.reset();
    remember = false;
    rotate = true;
    modified = true;
}

void SessionStore::ensure_table() {
    db::exec_script(
        "CREATE TABLE IF NOT EXISTS web_sessions ("
        " id VARCHAR(64) NOT NULL PRIMARY KEY, user_id INTEGER, remember BOOLEAN NOT NULL DEFAULT 0,"
        " data TEXT, updated_at DATETIME, expires_at DATETIME);"
        "CREATE INDEX IF NOT EXISTS ix_web_sessions_expires ON web_sessions (expires_at);");
}

Session SessionStore::load(const std::string& cookie_value) {
    Session s;
    if (cookie_value.size() != 64) return s;
    auto now = core::real_now().db();
    db::each("SELECT * FROM web_sessions WHERE id = ? AND expires_at > ?", {cookie_value, now}, [&](const db::Row& r) {
        s.id = cookie_value;
        s.is_new = false;
        s.user_id = r.oi("user_id");
        s.remember = r.b("remember");
        auto data = nlohmann::json::parse(r.os("data").value_or("{}"), nullptr, false);
        if (data.is_object()) {
            s.csrf = data.value("csrf", "");
            if (data.contains("flashes") && data["flashes"].is_array())
                for (auto& f : data["flashes"])
                    if (f.is_array() && f.size() == 2) s.flashes.emplace_back(f[0].get<std::string>(), f[1].get<std::string>());
        }
    });
    return s;
}

void SessionStore::save(Session& s) {
    if (s.destroyed) {
        if (!s.id.empty()) db::exec("DELETE FROM web_sessions WHERE id = ?", {s.id});
        return;
    }
    auto now = core::real_now();
    bool touch = !s.is_new && !s.modified;      // refresh expiry at most occasionally
    if (!s.modified && !touch) return;
    if (s.rotate && !s.id.empty()) {
        db::exec("DELETE FROM web_sessions WHERE id = ?", {s.id});
        s.id.clear();
    }
    if (s.id.empty()) s.id = core::random_hex(32);
    nlohmann::json data = {{"csrf", s.csrf}, {"flashes", nlohmann::json::array()}};
    for (auto& [c, m] : s.flashes) data["flashes"].push_back({c, m});
    auto expires = now + core::TimeDelta::days(s.remember ? kRememberDays : kIdleDays);
    if (touch) {
        db::exec("UPDATE web_sessions SET expires_at = ?, updated_at = ? WHERE id = ? AND updated_at < ?",
                 {expires.db(), now.db(), s.id, (now - core::TimeDelta::hours(1)).db()});
        return;
    }
    db::exec("INSERT INTO web_sessions (id, user_id, remember, data, updated_at, expires_at) VALUES (?,?,?,?,?,?) "
             "ON CONFLICT(id) DO UPDATE SET user_id=excluded.user_id, remember=excluded.remember, data=excluded.data, "
             "updated_at=excluded.updated_at, expires_at=excluded.expires_at",
             {s.id, s.user_id, s.remember, data.dump(), now.db(), expires.db()});
    s.is_new = false;
}

void SessionStore::cleanup() { db::exec("DELETE FROM web_sessions WHERE expires_at < ?", {core::real_now().db()}); }

}  // namespace http
