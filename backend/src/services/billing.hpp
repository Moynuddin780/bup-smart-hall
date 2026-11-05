// Meal rate and monthly meal bill, worked out from the bazar/expense entries.
//
// Rate of one meal (hall, date, meal):
//     cost charged to that meal            / meals billed for it
//   + that day's "whole day" cost          / all meals billed that day
//   + the month's "whole month" cost       / all meals of the month
//
// A student is billed for a meal when it was ON for them (the kitchen cooked it) or when they
// were actually served it (including an Extra while it was OFF). Days before the student was
// added are never billed. Only dates up to today are billed; later days are the current plan.
#pragma once
#include <map>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <vector>

#include "core/datetime.hpp"
#include "http/http.hpp"
#include "models/models.hpp"
#include "view/value.hpp"

namespace billing {

using core::Date;

Date this_month();
Date parse_month(const std::string& s);
std::string month_key(const Date& first);
std::vector<Date> month_dates(const Date& first);
std::optional<models::BillingMonth> billing_month(const std::string& hall, const Date& first, bool create = false);
bool is_closed(const std::string& hall, const Date& d);

struct Cell {
    int64_t count = 0;
    double cost = 0;
    std::optional<double> rate;
};
struct Day {
    Date date;
    bool billed = false, no_cost = false;
    std::map<std::string, Cell> meals;
    double day_cost = 0, cost = 0;
    int64_t count = 0;
};
struct Row {
    models::StudentProfile profile;
    int64_t meals = 0;
    std::map<std::string, int64_t> by_meal;
    double meal_amount = 0, fixed = 0, total = 0, paid = 0, due = 0;
};
struct Summary {
    double cost_total = 0, cost_meals = 0, cost_day = 0, cost_month = 0, shared_per_meal = 0;
    int64_t meals_billed = 0, meals_month = 0;
    std::optional<double> avg_rate;
    std::map<std::string, std::optional<double>> avg_by_meal;
    double billed_total = 0, paid_total = 0, due_total = 0, unallocated = 0;
    int64_t missing_cost_days = 0;
};
struct MonthData {
    std::string hall;
    Date first, last, billed_upto;
    std::string key;
    std::vector<Day> days;
    std::vector<Row> rows;
    Summary summary;
    std::optional<models::BillingMonth> bm;
    double fixed_charge = 0;
    bool closed = false;
    std::map<int64_t, std::set<std::pair<Date, std::string>>> billed;
    std::set<std::tuple<int64_t, Date, std::string>> served;
    view::Value value() const;   // dict for templates
};

MonthData compute(const std::string& hall, const Date& first);
view::Value row_value(const Row& r);
view::Value summary_value(const Summary& s);

struct StudentBill {
    MonthData data;
    Row row;
    view::Value value() const;
};
StudentBill student_bill(const models::StudentProfile& p, const Date& first);

std::pair<int, std::string> add_expenses(const std::string& hall, const Date& d, const std::string& scope,
                                         const std::vector<std::map<std::string, std::string>>& lines, int64_t actor_id);
std::string bill_link(const Date& first);
void record_payment(const models::StudentProfile& p, const Date& first, double amount, const std::string& method,
                    const std::string& reference, int64_t actor_id);
int close_month(const std::string& hall, const Date& first, int64_t actor_id);
view::Value item_suggestions(const std::string& hall, size_t limit = 200);

}  // namespace billing
