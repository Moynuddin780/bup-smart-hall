// Meal rate & bills: hall admins enter bazar costs; rates and every student's bill follow (old routes/billing.py).
#include <cmath>
#include <cstdlib>

#include "core/strings.hpp"
#include "routes/routes.hpp"
#include "services/billing.hpp"
#include "services/constants.hpp"

namespace routes {

using namespace app;

namespace {
std::pair<std::string, core::Date> month_args(Ctx& c) {
    auto [halls, hall_filter] = hall_arg(c);
    std::string v = c.req.values("hall");
    std::string hall = contains(halls, v) ? v : (!hall_filter.empty() ? hall_filter : (halls.empty() ? "" : halls[0]));
    return {hall, billing::parse_month(c.req.values("month"))};
}

Response back(Ctx& c, const std::string& hall, const core::Date& first, const std::string& endpoint = "billing.index",
              http::UrlValues extra = {}) {
    http::UrlValues v{{"hall", hall}, {"month", billing::month_key(first)}};
    for (auto& kv : extra) v.push_back(kv);
    return c.redirect_to(endpoint, v);
}

std::optional<double> py_float(const std::string& s_in) {
    std::string s = core::trim(s_in);
    if (s.empty()) return std::nullopt;
    char* end = nullptr;
    double d = std::strtod(s.c_str(), &end);
    if (!end || *end != '\0' || !std::isfinite(d)) return std::nullopt;
    return d;
}

std::string money(double v) { return "৳" + core::thousands(v, 2); }
}  // namespace

void register_billing(App& a) {
    a.route("billing.index", "/billing/", GET, roles_required(kReaders), [](Ctx& c) {
        auto [hall, first] = month_args(c);
        auto data = billing::compute(hall, first);
        std::string day = c.req.args.get("day");
        std::string sql = "SELECT * FROM expenses WHERE hall = ? AND date >= ? AND date <= ?";
        db::Params p{hall, data.first, data.last};
        if (auto d = core::Date::parse(day)) {
            sql += " AND date = ?";
            p.emplace_back(*d);
        } else {
            day.clear();
        }
        sql += " ORDER BY date DESC, id DESC";
        auto expenses = db::all<models::Expense>(sql, p, models::Expense::from_row);
        auto default_day = std::min(std::max(core::now().date, data.first), data.last);
        return c.render("billing/index.html", ctx({{"hall", Value(hall)},
                                                  {"data", data.value()},
                                                  {"s", billing::summary_value(data.summary)},
                                                  {"expenses", obj::list(expenses, obj::expense)},
                                                  {"day", Value(day)},
                                                  {"default_day", Value(default_day)},
                                                  {"scopes", consts::expense_scopes_value()},
                                                  {"suggestions", billing::item_suggestions(hall)},
                                                  {"can_write", Value(c.me().can_write_hall(hall))}}));
    });

    a.route("billing.add_expenses", "/billing/expenses", POST, roles_required(kWriters), [](Ctx& c) {
        auto [hall, first] = month_args(c);
        require_hall_write(c, hall);
        auto d = core::Date::parse(c.req.form.get("date"));
        if (!d) {
            c.flash("Choose a valid date.", "warning");
            return back(c, hall, first);
        }
        std::string scope = c.req.form.get("scope", "day");
        if (!consts::is_expense_scope(scope)) c.abort(400);
        const auto& f = c.req.form;
        auto items = f.getlist("item"), qty = f.getlist("quantity"), unit = f.getlist("unit"), price = f.getlist("unit_price"),
             amount = f.getlist("amount");
        size_t n = std::min({items.size(), qty.size(), unit.size(), price.size(), amount.size()});   // Python zip()
        std::vector<std::map<std::string, std::string>> lines;
        for (size_t i = 0; i < n; ++i)
            lines.push_back({{"item", items[i]}, {"quantity", qty[i]}, {"unit", unit[i]}, {"unit_price", price[i]}, {"amount", amount[i]}});
        auto [added, err] = billing::add_expenses(hall, *d, scope, lines, c.me().id);
        if (!err.empty()) c.flash(err, "warning");
        else
            c.flash(std::to_string(added) + " item(s) added to " + core::lower(consts::expense_scope_label(scope)) + " of " +
                        core::strftime(*d, "%d %b") + ". Rates updated.",
                    "success");
        return back(c, hall, d->first_of_month());
    });

    a.route("billing.delete_expense", "/billing/expenses/<int:eid>/delete", POST, roles_required(kWriters), [](Ctx& c) {
        auto e = db::one<models::Expense>("SELECT * FROM expenses WHERE id = ?", {view_int(c, "eid")}, models::Expense::from_row);
        if (!e) c.abort(404);
        require_hall_write(c, e->hall);
        if (billing::is_closed(e->hall, e->date)) {
            c.flash(core::strftime(e->date, "%B %Y") + " is closed — reopen it to change costs.", "warning");
        } else {
            db::exec("DELETE FROM expenses WHERE id = ?", {e->id});
            c.flash("Removed \"" + e->item + "\" (" + money(e->amount) + ").", "info");
        }
        http::UrlValues extra;
        if (!c.req.form.get("day").empty()) extra.emplace_back("day", c.req.form.get("day"));
        return back(c, e->hall, e->date.first_of_month(), "billing.index", extra);
    });

    a.route("billing.month_settings", "/billing/month", POST, roles_required(kWriters), [](Ctx& c) {
        auto [hall, first] = month_args(c);
        require_hall_write(c, hall);
        std::string action = c.req.form.get("action");
        auto bm = *billing::billing_month(hall, first, true);
        std::string label = core::strftime(first, "%B %Y");
        if (action == "fixed") {
            if (bm.closed) {
                c.flash("This month is closed.", "warning");
            } else {
                std::string raw = c.req.form.get("fixed_charge");
                auto v = raw.empty() ? std::optional<double>(0.0) : py_float(raw);
                if (!v) {
                    c.flash("Enter a number for the fixed charge.", "warning");
                } else {
                    bm.fixed_charge = std::max(*v, 0.0);
                    models::update(bm);
                    c.flash("Fixed charge set to " + money(bm.fixed_charge) + " per student for " + label + ".", "success");
                }
            }
        } else if (action == "close") {
            int n = billing::close_month(hall, first, c.me().id);
            c.flash(label + " closed. Bills sent to " + std::to_string(n) + " student(s).", "success");
        } else if (action == "reopen") {
            bm.closed = false;
            bm.closed_at.reset();
            bm.closed_by.reset();
            models::update(bm);
            c.flash(label + " reopened — costs can be changed again.", "info");
        }
        return back(c, hall, first, c.req.form.get("next") == "bills" ? "billing.bills" : "billing.index");
    });

    a.route("billing.bills", "/billing/bills", GET, roles_required(kReaders), [](Ctx& c) {
        auto [hall, first] = month_args(c);
        auto data = billing::compute(hall, first);
        std::string q = core::lower(core::trim(c.req.args.get("q")));
        std::string show = c.req.args.get("show");
        std::vector<billing::Row> rows;
        for (auto& r : data.rows) {
            const auto& p = r.profile;
            auto u = obj::cached_user(p.user_id);
            std::string name = core::lower(u ? u->full_name : "");
            if (!q.empty() && name.find(q) == std::string::npos && core::lower(p.student_id).find(q) == std::string::npos &&
                core::lower(p.meal_id).find(q) == std::string::npos && q != core::lower(p.room_no.value_or("")))
                continue;
            if (show == "due" && !(r.due > 0)) continue;
            if (show == "paid" && !(r.total > 0 && r.due <= 0)) continue;
            rows.push_back(r);
        }
        if (!c.req.args.get("export").empty()) {
            std::string out = "\xEF\xBB\xBF";   // Excel opens UTF-8 (৳, Bangla names) correctly
            out += csv_row({"Meal ID", "Student ID", "Name", "Room", "Breakfast", "Lunch", "Dinner", "Total meals", "Meal cost (Tk)",
                            "Fixed charge (Tk)", "Bill (Tk)", "Paid (Tk)", "Due (Tk)"});
            for (auto& r : rows) {
                const auto& p = r.profile;
                auto u = obj::cached_user(p.user_id);
                out += csv_row({p.meal_id, p.student_id, u ? u->full_name : "", p.room_no.value_or(""), std::to_string(r.by_meal["breakfast"]),
                                std::to_string(r.by_meal["lunch"]), std::to_string(r.by_meal["dinner"]), std::to_string(r.meals),
                                core::fixed(r.meal_amount, 2), core::fixed(r.fixed, 2), core::fixed(r.total, 2), core::fixed(r.paid, 2),
                                core::fixed(r.due, 2)});
            }
            return csv_response(out, "meal_bills_" + hall + "_" + data.key + ".csv");
        }
        auto payments = db::all<models::Payment>(
            "SELECT p.* FROM payments p JOIN student_profiles s ON s.user_id = p.user_id WHERE s.hall = ? AND p.month = ? "
            "ORDER BY p.created_at DESC LIMIT 50",
            {hall, data.key}, models::Payment::from_row);
        Value::List rows_v;
        for (auto& r : rows) rows_v.push_back(billing::row_value(r));
        return c.render("billing/bills.html", ctx({{"hall", Value(hall)},
                                                  {"data", data.value()},
                                                  {"s", billing::summary_value(data.summary)},
                                                  {"rows", Value(std::move(rows_v))},
                                                  {"q", Value(q)},
                                                  {"show", Value(show)},
                                                  {"payments", obj::list(payments, obj::payment)},
                                                  {"methods", consts::payment_methods_value()},
                                                  {"can_write", Value(c.me().can_write_hall(hall))}}));
    });

    a.route("billing.add_payment", "/billing/payments", POST, roles_required(kWriters), [](Ctx& c) {
        auto [hall, first] = month_args(c);
        (void)hall;
        auto p = models::profile_by_id(c.req.form.get_int("profile_id").value_or(0));
        if (!p) c.abort(404);
        require_hall_write(c, p->hall);
        double amount = py_float(c.req.form.get("amount")).value_or(0.0);
        std::string method = c.req.form.get("method", "cash");
        auto u = models::user_by_id(p->user_id);
        if (amount <= 0 || !consts::is_payment_method(method)) {
            c.flash("Enter a payment amount above zero.", "warning");
        } else {
            billing::record_payment(*p, first, amount, method, core::u8_take(core::trim(c.req.form.get("reference")), 60), c.me().id);
            c.flash(money(amount) + " received from " + (u ? u->full_name : "") + " for " + core::strftime(first, "%B %Y") + ".", "success");
        }
        if (c.req.form.get("next") == "student")
            return c.redirect_to("students.detail", {{"pid", std::to_string(p->id)}, {"month", billing::month_key(first)}}, "bill");
        return back(c, p->hall, first, "billing.bills");
    });

    a.route("billing.delete_payment", "/billing/payments/<int:pay_id>/delete", POST, roles_required(kWriters), [](Ctx& c) {
        auto pay = db::one<models::Payment>("SELECT * FROM payments WHERE id = ?", {view_int(c, "pay_id")}, models::Payment::from_row);
        if (!pay) c.abort(404);
        require_hall_write(c, pay->hall);
        db::exec("DELETE FROM payments WHERE id = ?", {pay->id});
        c.flash("Payment of " + money(pay->amount) + " removed.", "info");
        return back(c, pay->hall, billing::parse_month(pay->month), "billing.bills");
    });
}

}  // namespace routes
