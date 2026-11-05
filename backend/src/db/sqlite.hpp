// Thin, thread-safe SQLite access: one connection per thread (WAL), typed rows, transactions.
#pragma once
#include <cstdint>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "core/datetime.hpp"

struct sqlite3;
struct sqlite3_stmt;

namespace db {

struct Error : std::runtime_error {
    using std::runtime_error::runtime_error;
};
struct ConstraintError : Error {   // UNIQUE / NOT NULL violation (IntegrityError in SQLAlchemy)
    using Error::Error;
};

struct Param {
    std::variant<std::nullptr_t, int64_t, double, std::string> v;
    Param() : v(nullptr) {}
    Param(std::nullptr_t) : v(nullptr) {}
    Param(int x) : v(static_cast<int64_t>(x)) {}
    Param(long x) : v(static_cast<int64_t>(x)) {}
    Param(long long x) : v(static_cast<int64_t>(x)) {}
    Param(unsigned x) : v(static_cast<int64_t>(x)) {}
    Param(bool x) : v(static_cast<int64_t>(x ? 1 : 0)) {}
    Param(double x) : v(x) {}
    Param(const char* s) : v(std::string(s)) {}
    Param(std::string s) : v(std::move(s)) {}
    Param(std::string_view s) : v(std::string(s)) {}
    Param(const core::Date& d) : v(d.iso()) {}
    Param(const core::DateTime& t) : v(t.db()) {}
    template <typename T>
    Param(const std::optional<T>& o) : Param() {
        if (o) *this = Param(*o);
    }
};
using Params = std::vector<Param>;

class Row {
public:
    explicit Row(sqlite3_stmt* st);
    int index(std::string_view name) const;
    bool null(std::string_view name) const;
    int64_t i(std::string_view name) const;
    double f(std::string_view name) const;
    bool b(std::string_view name) const;
    std::string s(std::string_view name) const;
    std::optional<int64_t> oi(std::string_view name) const;
    std::optional<double> of(std::string_view name) const;
    std::optional<bool> ob(std::string_view name) const;
    std::optional<std::string> os(std::string_view name) const;
    std::optional<core::Date> od(std::string_view name) const;
    std::optional<core::DateTime> odt(std::string_view name) const;
    core::Date d(std::string_view name) const;
    core::DateTime dt(std::string_view name) const;
    // positional
    int64_t i(int col) const;
    double f(int col) const;
    std::string s(int col) const;
    bool null(int col) const;
    int columns() const;

private:
    sqlite3_stmt* st_;
};

void configure(const std::string& path);   // call once before use
const std::string& path();
sqlite3* connection();                    // this thread's connection

int64_t exec(std::string_view sql, const Params& params = {});               // → rows changed
int64_t last_insert_id();
void each(std::string_view sql, const Params& params, const std::function<void(const Row&)>& fn);
void exec_script(std::string_view sql);

template <typename T>
std::vector<T> all(std::string_view sql, const Params& params, const std::function<T(const Row&)>& map) {
    std::vector<T> out;
    each(sql, params, [&](const Row& r) { out.push_back(map(r)); });
    return out;
}
template <typename T>
std::optional<T> one(std::string_view sql, const Params& params, const std::function<T(const Row&)>& map) {
    std::optional<T> out;
    each(sql, params, [&](const Row& r) {
        if (!out) out = map(r);
    });
    return out;
}
int64_t scalar_int(std::string_view sql, const Params& params = {}, int64_t fallback = 0);
std::optional<double> scalar_double(std::string_view sql, const Params& params = {});
std::optional<std::string> scalar_text(std::string_view sql, const Params& params = {});

std::string placeholders(size_t n);           // "?,?,?"  (n ≥ 1; n == 0 gives "NULL")

// BEGIN IMMEDIATE … COMMIT; nested scopes become savepoints. Rolls back unless commit() is called.
class Transaction {
public:
    Transaction();
    ~Transaction();
    void commit();
    Transaction(const Transaction&) = delete;
    Transaction& operator=(const Transaction&) = delete;

private:
    bool done_ = false;
    std::string savepoint_;
};

}  // namespace db
