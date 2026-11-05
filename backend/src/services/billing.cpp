#include "services/billing.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>

#include "app/app.hpp"
#include "app/objects.hpp"
#include "core/strings.hpp"
#include "services/constants.hpp"
#include "services/meals.hpp"
#include "services/notify.hpp"

namespace billing {

using models::BillingMonth;
using models::StudentProfile;
using view::Dict;
using view::Value;

namespace {
std::optional<int> py_int(std::string s) {
    s = core::trim(s);
    if (s.empty()) return std::nullopt;
    size_t i = (s[0] == '-' || s[0] == '+') ? 1 : 0;
    if (i >= s.size() || !core::is_digits(s.substr(i)) || s.size() > 9) return std::nullopt;
    return std::stoi(s);
}

std::optional<double> num(const std::string& v_in) {
    std::string v = core::trim(core::replace_all(v_in, ",", ""));
    if (v.empty()) return std::nullopt;
    char* end = nullptr;
    double d = std::strtod(v.c_str(), &end);
    if (!end || *end != '\0') return std::nullopt;
    return d;
}

Value opt_double(const std::optional<double>& d) { return d ? Value(*d) : Value::none(); }
}  // namespace

// ── months ───────────────────────────────────────────────────────────────────
Date this_month() { return meals::now().date.first_of_month(); }

Date parse_month(const std::string& s) {
    auto parts = core::split(s, "-");
    if (parts.size() == 2) {
        auto y = py_int(parts[0]), m = py_int(parts[1]);
        if (y && m && Date::valid(*y, *m, 1)) return Date{*y, *m, 1};
    }
    return this_month();
}

std::string month_key(const Date& first) { return core::strftime(first, "%Y-%m"); }

std::vector<Date> month_dates(const Date& first) {
    std::vector<Date> out;
    for (Date d = first; d < first.next_month(); d = d.add_days(1)) out.push_back(d);
    return out;
}

std::optional<BillingMonth> billing_month(const std::string& hall, const Date& first, bool create) {
    auto bm = db::one<BillingMonth>("SELECT * FROM billing_months WHERE hall = ? AND month = ?", {hall, month_key(first)},
                                    BillingMonth::from_row);
    if (!bm && create) {
        BillingMonth b;
        b.hall = hall;
        b.month = month_key(first);
        try {
            models::insert(b);
        } catch (const db::ConstraintError&) {
            return billing_month(hall, first, false);
        }
        return b;
    }
    return bm;
}

bool is_closed(const std::string& hall, const Date& d) {
    auto bm = billing_month(hall, d.first_of_month());
    return bm && bm->closed;
}

// ── calculation ──────────────────────────────────────────────────────────────
MonthData compute(const std::string& hall, const Date& first) {
    MonthData out;
    out.hall = hall;
    out.first = first;
    auto dates = month_dates(first);
    out.last = dates.back();
    out.key = month_key(first);
    out.billed_upto = std::min(out.last, meals::now().date);   // < first for a future month
    const auto& keys = consts::meal_keys();

    auto students = meals::hall_students(hall, false);
    std::map<std::pair<int64_t, Date>, models::MealPreference> prefs;
    if (!students.empty()) {
        db::each("SELECT p.* FROM meal_preferences p JOIN student_profiles s ON s.user_id = p.user_id JOIN users u ON u.id = s.user_id "
                 "WHERE s.hall = ? AND u.role = 'student' AND p.date >= ? AND p.date <= ?",
                 {hall, first, out.last}, [&](const db::Row& r) {
                     auto m = models::MealPreference::from_row(r);
                     prefs[{m.user_id, m.date}] = m;
                 });
        db::each("SELECT r.user_id, r.date, r.meal_type FROM meal_records r JOIN student_profiles s ON s.user_id = r.user_id "
                 "JOIN users u ON u.id = s.user_id WHERE s.hall = ? AND u.role = 'student' AND r.date >= ? AND r.date <= ?",
                 {hall, first, out.last}, [&](const db::Row& r) {
                     out.served.insert({r.i(0), Date::parse(r.s(1).substr(0, 10)).value_or(Date{}), r.s(2)});
                 });
    }

    // who is billed for which meal
    std::map<std::pair<Date, std::string>, int64_t> counts;
    for (auto& s : students) {
        Date joined = s.created_at ? s.created_at->date : first;
        auto u = app::obj::cached_user(s.user_id);
        bool eligible = u && u->is_active && s.meal_enabled;
        auto& mine = out.billed[s.user_id];
        for (auto& d : dates) {
            auto pit = prefs.find({s.user_id, d});
            for (auto& m : keys) {
                bool on = eligible && d >= joined && (pit == prefs.end() || pit->second.get(m));
                if (out.served.count({s.user_id, d, m}) || on) {
                    mine.insert({d, m});
                    counts[{d, m}] += 1;
                }
            }
        }
    }

    // costs
    std::map<std::pair<Date, std::string>, double> direct;
    std::map<Date, double> day_cost;
    double month_cost = 0;
    db::each("SELECT scope, date, SUM(amount) FROM expenses WHERE hall = ? AND date >= ? AND date <= ? GROUP BY scope, date",
             {hall, first, out.last}, [&](const db::Row& r) {
                 std::string scope = r.s(0);
                 Date d = Date::parse(r.s(1).substr(0, 10)).value_or(first);
                 double amt = r.null(2) ? 0 : r.f(2);
                 if (consts::is_meal(scope)) direct[{d, scope}] += amt;
                 else if (scope == "day") day_cost[d] += amt;
                 else month_cost += amt;
             });

    std::map<Date, int64_t> day_meals;
    int64_t month_meals = 0;
    for (auto& d : dates) {
        int64_t n = 0;
        for (auto& m : keys) n += counts[{d, m}];
        day_meals[d] = n;
        month_meals += n;
    }
    double shared = month_meals ? month_cost / static_cast<double>(month_meals) : 0.0;

    std::map<std::pair<Date, std::string>, std::optional<double>> rates;
    double unallocated = 0;
    for (auto& d : dates) {
        double per_day = day_meals[d] ? day_cost[d] / static_cast<double>(day_meals[d]) : 0.0;
        if (!day_meals[d]) unallocated += day_cost[d];
        Day day;
        day.date = d;
        day.billed = d <= out.billed_upto;
        double cost = 0;
        for (auto& m : keys) {
            int64_t n = counts[{d, m}];
            Cell cell;
            cell.count = n;
            cell.cost = direct[{d, m}];
            if (n) cell.rate = direct[{d, m}] / static_cast<double>(n) + per_day + shared;
            else unallocated += direct[{d, m}];
            rates[{d, m}] = cell.rate;
            day.meals[m] = cell;
            cost += direct[{d, m}];
        }
        day.day_cost = day_cost[d];
        day.cost = cost + day_cost[d];
        day.count = day_meals[d];
        day.no_cost = day.billed && !day.cost;
        out.days.push_back(day);
    }
    if (!month_meals) unallocated += month_cost;

    // per student
    out.bm = billing_month(hall, first);
    out.fixed_charge = out.bm ? out.bm->fixed_charge : 0.0;
    out.closed = out.bm && out.bm->closed;
    std::map<int64_t, double> paid;
    db::each("SELECT p.user_id, SUM(p.amount) FROM payments p JOIN student_profiles s ON s.user_id = p.user_id "
             "JOIN users u ON u.id = s.user_id WHERE s.hall = ? AND u.role = 'student' AND p.month = ? GROUP BY p.user_id",
             {hall, out.key}, [&](const db::Row& r) { paid[r.i(0)] = r.null(1) ? 0 : r.f(1); });
    for (auto& s : students) {
        Row row;
        row.profile = s;
        for (auto& m : keys) row.by_meal[m] = 0;
        double amount = 0;
        for (auto& [d, m] : out.billed[s.user_id]) {
            if (d <= out.billed_upto) {
                row.meals += 1;
                row.by_meal[m] += 1;
                amount += rates[{d, m}].value_or(0);
            }
        }
        row.fixed = row.meals ? out.fixed_charge : 0.0;
        row.meal_amount = core::py_round(amount, 2);
        row.total = core::py_round(amount + row.fixed, 2);
        row.paid = core::py_round(paid[s.user_id], 2);
        row.due = core::py_round(row.total - row.paid, 2);
        out.rows.push_back(row);
    }

    auto& sm = out.summary;
    double meal_amount = 0;
    for (auto& r : out.rows) meal_amount += r.meal_amount;
    for (auto& [_, v] : direct) sm.cost_meals += v;
    for (auto& [_, v] : day_cost) sm.cost_day += v;
    sm.cost_month = month_cost;
    sm.cost_total = sm.cost_meals + sm.cost_day + month_cost;
    sm.shared_per_meal = shared;
    sm.meals_month = month_meals;
    for (auto& day : out.days) {
        if (!day.billed) continue;
        sm.meals_billed += day.count;
        sm.missing_cost_days += day.no_cost;
    }
    for (auto& m : keys) {
        int64_t n = 0;
        double amt = 0;
        for (auto& day : out.days) {
            if (!day.billed) continue;
            const Cell& c = day.meals.at(m);
            n += c.count;
            if (c.count) amt += c.rate.value_or(0) * static_cast<double>(c.count);
        }
        sm.avg_by_meal[m] = n ? std::optional<double>(amt / static_cast<double>(n)) : std::nullopt;
    }
    if (sm.meals_billed) sm.avg_rate = meal_amount / static_cast<double>(sm.meals_billed);
    double bt = 0, pt = 0, dt = 0;
    for (auto& r : out.rows) {
        bt += r.total;
        pt += r.paid;
        dt += std::max(r.due, 0.0);
    }
    sm.billed_total = core::py_round(bt, 2);
    sm.paid_total = core::py_round(pt, 2);
    sm.due_total = core::py_round(dt, 2);
    sm.unallocated = unallocated;
    return out;
}

Value row_value(const Row& r) {
    auto by = std::make_shared<Dict>();
    for (auto& m : consts::meal_keys()) by->set(Value(m), Value(r.by_meal.count(m) ? r.by_meal.at(m) : 0));
    return Dict::make({{"profile", app::obj::profile(r.profile)}, {"meals", r.meals}, {"by_meal", Value(by)},
                       {"meal_amount", r.meal_amount}, {"fixed", r.fixed}, {"total", r.total}, {"paid", r.paid},
                       {"due", r.due}});
}

Value summary_value(const Summary& s) {
    auto avg = std::make_shared<Dict>();
    for (auto& m : consts::meal_keys()) avg->set(Value(m), opt_double(s.avg_by_meal.count(m) ? s.avg_by_meal.at(m) : std::nullopt));
    return Dict::make({{"cost_total", s.cost_total}, {"cost_meals", s.cost_meals}, {"cost_day", s.cost_day},
                       {"cost_month", s.cost_month}, {"shared_per_meal", s.shared_per_meal},
                       {"meals_billed", s.meals_billed}, {"meals_month", s.meals_month}, {"avg_rate", opt_double(s.avg_rate)},
                       {"avg_by_meal", Value(avg)}, {"billed_total", s.billed_total}, {"paid_total", s.paid_total},
                       {"due_total", s.due_total}, {"unallocated", s.unallocated}, {"missing_cost_days", s.missing_cost_days}});
}

Value MonthData::value() const {
    Value::List ds;
    for (auto& d : days) {
        auto ms = std::make_shared<Dict>();
        for (auto& [m, c] : d.meals) (void)c;
        for (auto& m : consts::meal_keys()) {
            const Cell& c = d.meals.at(m);
            ms->set(Value(m), Dict::make({{"count", c.count}, {"cost", c.cost}, {"rate", opt_double(c.rate)}}));
        }
        ds.push_back(Dict::make({{"date", d.date}, {"billed", d.billed}, {"meals", Value(ms)}, {"day_cost", d.day_cost},
                                 {"cost", d.cost}, {"count", d.count}, {"no_cost", d.no_cost}}));
    }
    Value::List rs;
    for (auto& r : rows) rs.push_back(row_value(r));
    return Dict::make({{"hall", hall}, {"first", first}, {"last", last}, {"key", key}, {"billed_upto", billed_upto},
                       {"days", Value(std::move(ds))}, {"rows", Value(std::move(rs))}, {"summary", summary_value(summary)},
                       {"bm", bm ? app::obj::billing_month(*bm) : Value::none()}, {"fixed_charge", fixed_charge},
                       {"closed", closed}});
}

StudentBill student_bill(const StudentProfile& p, const Date& first) {
    StudentBill b{compute(p.hall, first), {}};
    for (auto& r : b.data.rows)
        if (r.profile.id == p.id) b.row = r;
    return b;
}

Value StudentBill::value() const {
    const auto& mine = data.billed.count(row.profile.user_id) ? data.billed.at(row.profile.user_id) : std::set<std::pair<Date, std::string>>{};
    Value::List ds;
    double running = 0;
    for (auto& day : data.days) {
        auto cells = std::make_shared<Dict>();
        double total = 0;
        for (auto& m : consts::meal_keys()) {
            bool on = mine.count({day.date, m}) > 0;
            const Cell& c = day.meals.at(m);
            double amount = on && day.billed ? c.rate.value_or(0) : 0.0;
            cells->set(Value(m), Dict::make({{"on", on}, {"served", data.served.count({row.profile.user_id, day.date, m}) > 0},
                                             {"rate", opt_double(c.rate)}, {"amount", amount}}));
            total += amount;
        }
        running += total;
        ds.push_back(Dict::make({{"date", day.date}, {"billed", day.billed}, {"no_cost", day.no_cost}, {"cells", Value(cells)},
                                 {"total", total}, {"running", running}}));
    }
    auto payments = db::all<models::Payment>("SELECT * FROM payments WHERE user_id = ? AND month = ? ORDER BY created_at",
                                             {row.profile.user_id, data.key}, models::Payment::from_row);
    return Dict::make({{"first", data.first}, {"key", data.key}, {"closed", data.closed}, {"row", row_value(row)},
                       {"days", Value(std::move(ds))}, {"payments", app::obj::list(payments, app::obj::payment)},
                       {"summary", summary_value(data.summary)}, {"fixed_charge", data.fixed_charge}});
}

// ── changes ──────────────────────────────────────────────────────────────────
std::pair<int, std::string> add_expenses(const std::string& hall, const Date& d, const std::string& scope,
                                         const std::vector<std::map<std::string, std::string>>& lines, int64_t actor_id) {
    if (is_closed(hall, d)) return {0, core::strftime(d, "%B %Y") + " is closed — reopen it to change costs."};
    auto get = [](const std::map<std::string, std::string>& m, const char* k) {
        auto it = m.find(k);
        return it == m.end() ? std::string() : it->second;
    };
    std::vector<models::Expense> rows;
    for (auto& ln : lines) {
        std::string item = core::u8_take(core::trim(get(ln, "item")), 120);
        auto qty = num(get(ln, "quantity")), price = num(get(ln, "unit_price")), amount = num(get(ln, "amount"));
        if (!amount && qty && price) amount = *qty * *price;
        if (item.empty() && !amount) continue;   // blank row
        if (item.empty() || !amount || *amount < 0)
            return {0, "Row \"" + (item.empty() ? std::string("?") : item) + "\": enter the item and its amount (or quantity × unit price)."};
        models::Expense e;
        e.hall = hall;
        e.date = d;
        e.scope = scope;
        e.item = item;
        e.quantity = qty;
        std::string unit = core::u8_take(core::trim(get(ln, "unit")), 20);
        if (!unit.empty()) e.unit = unit;
        e.unit_price = price;
        e.amount = core::py_round(*amount, 2);
        std::string note = core::u8_take(core::trim(get(ln, "note")), 255);
        if (!note.empty()) e.note = note;
        e.created_by = actor_id;
        rows.push_back(e);
    }
    if (rows.empty()) return {0, "Add at least one item."};
    db::Transaction tx;
    for (auto& e : rows) models::insert(e);
    tx.commit();
    return {static_cast<int>(rows.size()), ""};
}

std::string bill_link(const Date& first) {
    return app::App::instance().router().build("student.profile", {{"month", month_key(first)}}, "bill");
}

void record_payment(const StudentProfile& p, const Date& first, double amount, const std::string& method,
                    const std::string& reference, int64_t actor_id) {
    db::Transaction tx;
    models::Payment pay;
    pay.user_id = p.user_id;
    pay.hall = p.hall;
    pay.month = month_key(first);
    pay.amount = core::py_round(amount, 2);
    pay.method = method;
    if (!reference.empty()) pay.reference = reference;
    pay.received_by = actor_id;
    models::insert(pay);
    std::string amt = "৳" + core::thousands(amount, 2);
    notify::send({p.user_id}, "Payment received: " + amt,
                 "Your payment of " + amt + " for the " + core::strftime(first, "%B %Y") + " meal bill was recorded" +
                     (reference.empty() ? "" : " (ref " + reference + ")") + ". Thank you.",
                 "success", bill_link(first), actor_id);
    tx.commit();
}

int close_month(const std::string& hall, const Date& first, int64_t actor_id) {
    auto data = compute(hall, first);
    db::Transaction tx;
    auto bm = billing_month(hall, first, true);
    bm->closed = true;
    bm->closed_at = core::now();
    bm->closed_by = actor_id;
    models::update(*bm);
    int n = 0;
    for (auto& r : data.rows) {
        if (r.total <= 0) continue;
        notify::send({r.profile.user_id}, "Meal bill for " + core::strftime(first, "%B %Y") + ": ৳" + core::thousands(r.total, 2),
                     std::to_string(r.meals) + " meal(s) this month. Bill ৳" + core::thousands(r.total, 2) + ", paid ৳" +
                         core::thousands(r.paid, 2) + ", due ৳" + core::thousands(std::max(r.due, 0.0), 2) +
                         ". Open your profile to see the day-by-day bill.",
                     r.due > 0 ? "warning" : "success", bill_link(first), actor_id);
        ++n;
    }
    tx.commit();
    return n;
}

Value item_suggestions(const std::string& hall, size_t limit) {
    std::map<std::string, Value> seen;
    db::each("SELECT * FROM expenses WHERE hall = ? ORDER BY date DESC, id DESC LIMIT 1000", {hall}, [&](const db::Row& r) {
        if (seen.size() >= limit) return;
        auto e = models::Expense::from_row(r);
        std::string k = core::lower(core::trim(e.item));
        if (!seen.count(k))
            seen[k] = Dict::make({{"item", e.item}, {"unit", e.unit.value_or("")}, {"unit_price", opt_double(e.unit_price)}});
    });
    std::vector<Value> out;
    for (auto& [_, v] : seen) out.push_back(v);
    std::stable_sort(out.begin(), out.end(), [](const Value& a, const Value& b) {
        return core::lower(a.dict()->find("item")->str()) < core::lower(b.dict()->find("item")->str());
    });
    return Value(std::move(out));
}

}  // namespace billing
