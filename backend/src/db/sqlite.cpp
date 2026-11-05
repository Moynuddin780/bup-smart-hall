#include "db/sqlite.hpp"

#include <sqlite3.h>

#include <atomic>
#include <cstring>
#include <memory>
#include <mutex>

namespace db {

namespace {
std::string g_path;
std::once_flag g_wal_once;
std::atomic<int> g_savepoint_seq{0};

struct ConnHolder {
    sqlite3* c = nullptr;
    std::string for_path;
    ~ConnHolder() {
        if (c) sqlite3_close_v2(c);
    }
};
thread_local ConnHolder t_conn;

[[noreturn]] void fail(sqlite3* c, int rc, std::string_view what) {
    std::string msg = std::string(what) + ": " + (c ? sqlite3_errmsg(c) : sqlite3_errstr(rc));
    int primary = rc & 0xff;
    if (primary == SQLITE_CONSTRAINT) throw ConstraintError(msg);
    throw Error(msg);
}

struct Stmt {
    sqlite3_stmt* st = nullptr;
    Stmt(sqlite3* c, std::string_view sql) {
        int rc = sqlite3_prepare_v2(c, sql.data(), static_cast<int>(sql.size()), &st, nullptr);
        if (rc != SQLITE_OK) fail(c, rc, std::string("prepare [") + std::string(sql.substr(0, 160)) + "]");
    }
    ~Stmt() { sqlite3_finalize(st); }
    void bind(const Params& params) {
        for (size_t i = 0; i < params.size(); ++i) {
            int idx = static_cast<int>(i) + 1;
            const auto& v = params[i].v;
            if (std::holds_alternative<std::nullptr_t>(v)) sqlite3_bind_null(st, idx);
            else if (auto p = std::get_if<int64_t>(&v)) sqlite3_bind_int64(st, idx, *p);
            else if (auto d = std::get_if<double>(&v)) sqlite3_bind_double(st, idx, *d);
            else {
                const auto& s = std::get<std::string>(v);
                sqlite3_bind_text(st, idx, s.data(), static_cast<int>(s.size()), SQLITE_TRANSIENT);
            }
        }
    }
};

int busy_step(sqlite3*, sqlite3_stmt* st) { return sqlite3_step(st); }   // busy_timeout handles waiting
}  // namespace

void configure(const std::string& p) { g_path = p; }
const std::string& path() { return g_path; }

sqlite3* connection() {
    if (t_conn.c && t_conn.for_path == g_path) return t_conn.c;
    if (t_conn.c) {
        sqlite3_close_v2(t_conn.c);
        t_conn.c = nullptr;
    }
    sqlite3* c = nullptr;
    int rc = sqlite3_open_v2(g_path.c_str(), &c, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_NOMUTEX, nullptr);
    if (rc != SQLITE_OK) {
        std::string msg = "cannot open database " + g_path + ": " + (c ? sqlite3_errmsg(c) : sqlite3_errstr(rc));
        if (c) sqlite3_close_v2(c);
        throw Error(msg);
    }
    sqlite3_busy_timeout(c, 30000);
    std::call_once(g_wal_once, [c] { sqlite3_exec(c, "PRAGMA journal_mode=WAL;", nullptr, nullptr, nullptr); });
    sqlite3_exec(c, "PRAGMA synchronous=NORMAL; PRAGMA foreign_keys=OFF;", nullptr, nullptr, nullptr);
    t_conn.c = c;
    t_conn.for_path = g_path;
    return c;
}

int64_t exec(std::string_view sql, const Params& params) {
    sqlite3* c = connection();
    Stmt s(c, sql);
    s.bind(params);
    int rc = busy_step(c, s.st);
    if (rc != SQLITE_DONE && rc != SQLITE_ROW) fail(c, rc, std::string("exec [") + std::string(sql.substr(0, 160)) + "]");
    return sqlite3_changes64(c);
}

int64_t last_insert_id() { return sqlite3_last_insert_rowid(connection()); }

void each(std::string_view sql, const Params& params, const std::function<void(const Row&)>& fn) {
    sqlite3* c = connection();
    Stmt s(c, sql);
    s.bind(params);
    while (true) {
        int rc = busy_step(c, s.st);
        if (rc == SQLITE_DONE) break;
        if (rc != SQLITE_ROW) fail(c, rc, std::string("query [") + std::string(sql.substr(0, 160)) + "]");
        Row row(s.st);
        fn(row);
    }
}

void exec_script(std::string_view sql) {
    sqlite3* c = connection();
    char* err = nullptr;
    std::string q(sql);
    int rc = sqlite3_exec(c, q.c_str(), nullptr, nullptr, &err);
    if (rc != SQLITE_OK) {
        std::string msg = err ? err : "script failed";
        sqlite3_free(err);
        throw Error(msg);
    }
}

int64_t scalar_int(std::string_view sql, const Params& params, int64_t fallback) {
    int64_t out = fallback;
    bool got = false;
    each(sql, params, [&](const Row& r) {
        if (!got) {
            got = true;
            if (!r.null(0)) out = r.i(0);
        }
    });
    return out;
}

std::optional<double> scalar_double(std::string_view sql, const Params& params) {
    std::optional<double> out;
    bool got = false;
    each(sql, params, [&](const Row& r) {
        if (!got) {
            got = true;
            if (!r.null(0)) out = r.f(0);
        }
    });
    return out;
}

std::optional<std::string> scalar_text(std::string_view sql, const Params& params) {
    std::optional<std::string> out;
    bool got = false;
    each(sql, params, [&](const Row& r) {
        if (!got) {
            got = true;
            if (!r.null(0)) out = r.s(0);
        }
    });
    return out;
}

std::string placeholders(size_t n) {
    if (n == 0) return "NULL";
    std::string s;
    for (size_t i = 0; i < n; ++i) s += i ? ",?" : "?";
    return s;
}

// ── Row ──────────────────────────────────────────────────────────────────────
Row::Row(sqlite3_stmt* st) : st_(st) {}

int Row::columns() const { return sqlite3_column_count(st_); }

int Row::index(std::string_view name) const {
    int n = sqlite3_column_count(st_);
    for (int i = 0; i < n; ++i) {
        const char* cn = sqlite3_column_name(st_, i);
        if (cn && name == cn) return i;
    }
    throw Error("no column '" + std::string(name) + "' in result");
}

bool Row::null(int col) const { return sqlite3_column_type(st_, col) == SQLITE_NULL; }
int64_t Row::i(int col) const { return sqlite3_column_int64(st_, col); }
double Row::f(int col) const { return sqlite3_column_double(st_, col); }
std::string Row::s(int col) const {
    const unsigned char* t = sqlite3_column_text(st_, col);
    int n = sqlite3_column_bytes(st_, col);
    return t ? std::string(reinterpret_cast<const char*>(t), static_cast<size_t>(n)) : std::string();
}

bool Row::null(std::string_view name) const { return null(index(name)); }
int64_t Row::i(std::string_view name) const { return i(index(name)); }
double Row::f(std::string_view name) const { return f(index(name)); }
bool Row::b(std::string_view name) const { return i(index(name)) != 0; }
std::string Row::s(std::string_view name) const { return s(index(name)); }

std::optional<int64_t> Row::oi(std::string_view name) const {
    int c = index(name);
    return null(c) ? std::nullopt : std::optional<int64_t>(i(c));
}
std::optional<double> Row::of(std::string_view name) const {
    int c = index(name);
    return null(c) ? std::nullopt : std::optional<double>(f(c));
}
std::optional<bool> Row::ob(std::string_view name) const {
    int c = index(name);
    return null(c) ? std::nullopt : std::optional<bool>(i(c) != 0);
}
std::optional<std::string> Row::os(std::string_view name) const {
    int c = index(name);
    return null(c) ? std::nullopt : std::optional<std::string>(s(c));
}
std::optional<core::Date> Row::od(std::string_view name) const {
    int c = index(name);
    if (null(c)) return std::nullopt;
    return core::Date::parse(s(c).substr(0, 10));
}
std::optional<core::DateTime> Row::odt(std::string_view name) const {
    int c = index(name);
    if (null(c)) return std::nullopt;
    return core::DateTime::parse(s(c));
}
core::Date Row::d(std::string_view name) const { return od(name).value_or(core::Date{}); }
core::DateTime Row::dt(std::string_view name) const { return odt(name).value_or(core::DateTime{}); }

// ── Transaction ──────────────────────────────────────────────────────────────
Transaction::Transaction() {
    sqlite3* c = connection();
    if (sqlite3_get_autocommit(c)) {
        exec("BEGIN IMMEDIATE");
    } else {
        savepoint_ = "sp" + std::to_string(++g_savepoint_seq);
        exec("SAVEPOINT " + savepoint_);
    }
}

void Transaction::commit() {
    if (done_) return;
    if (savepoint_.empty()) exec("COMMIT");
    else exec("RELEASE " + savepoint_);
    done_ = true;
}

Transaction::~Transaction() {
    if (done_) return;
    try {
        if (savepoint_.empty()) exec("ROLLBACK");
        else {
            exec("ROLLBACK TO " + savepoint_);
            exec("RELEASE " + savepoint_);
        }
    } catch (...) {
    }
}

}  // namespace db
