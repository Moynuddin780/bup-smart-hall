// Server-side sessions (SQLite table web_sessions) with the Flask-Login / Flask-WTF behaviour the
// app relies on: logged-in user id, "remember me", CSRF token and one-shot flash messages.
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace http {

struct Session {
    std::string id;                      // cookie value (random, 256 bit)
    std::optional<int64_t> user_id;
    bool remember = false;
    std::string csrf;
    std::vector<std::pair<std::string, std::string>> flashes;   // (category, message)
    bool is_new = true;
    bool modified = false;
    bool rotate = false;                 // issue a new id (login / logout)
    bool destroyed = false;

    void flash(std::string message, std::string category = "message");
    std::vector<std::pair<std::string, std::string>> pop_flashes();
    const std::string& csrf_token();     // creates on first use
    void login(int64_t uid, bool remember_me);
    void logout();
};

class SessionStore {
public:
    static void ensure_table();
    static Session load(const std::string& cookie_value);
    static void save(Session& s);        // no-op unless modified; assigns an id to new sessions
    static void cleanup();               // delete expired rows
    static constexpr const char* kCookie = "session";
};

}  // namespace http
