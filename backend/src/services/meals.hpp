// Meal domain logic: schedule, 2 AM cutoff, planned/served counts, serving, dining visits.
//
// Rules
// - No MealPreference row for a date → every meal is ON (default).
// - Meals for date D can be changed until D at the cutoff hour (default 02:00).
// - A student is counted only if the account is active and dining is enabled.
#pragma once
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "core/datetime.hpp"
#include "models/models.hpp"
#include "view/value.hpp"

namespace meals {

using core::Date;
using core::DateTime;
using core::Time;
using models::StudentProfile;

struct Window {
    std::string key;
    Time start, end;
};
std::vector<Window> get_schedule();                       // in meal order
int get_cutoff_hour();
int get_grace_minutes();
view::Value schedule_display();                           // [{'key','label','emoji','icon','start','end','range'}]

DateTime now();
std::optional<std::string> current_meal(std::optional<DateTime> at = std::nullopt);
std::optional<std::string> serviceable_meal(std::optional<DateTime> at = std::nullopt);
std::pair<std::optional<std::string>, std::optional<DateTime>> next_meal(std::optional<DateTime> at = std::nullopt);
DateTime cutoff_for(const Date& d);
bool is_locked(const Date& d, std::optional<DateTime> at = std::nullopt);
Date first_editable_date(std::optional<DateTime> at = std::nullopt);
std::vector<Date> planning_dates(std::optional<DateTime> at = std::nullopt);

// ── preferences ──
using PrefMap = std::map<Date, std::map<std::string, bool>>;
PrefMap get_pref_map(int64_t user_id, const std::vector<Date>& dates);
bool has_meal_on(int64_t user_id, const Date& d, const std::string& meal);
std::pair<bool, std::string> set_pref(int64_t user_id, const Date& d, const std::string& meal, bool value,
                                      std::optional<int64_t> actor_id, bool enforce_cutoff = true, int max_ahead = 0);
std::pair<int, int> set_range(int64_t user_id, const Date& start, const Date& end, const std::vector<std::string>& meals,
                              bool value, std::optional<int64_t> actor_id, bool enforce_cutoff = true, int max_ahead = 30);

// ── counts ──
std::map<std::string, int64_t> planned_counts(const std::string& hall, const Date& d);   // + "_total"
struct MealSummary {
    std::string key, label, emoji, icon, start, end, range;
    int64_t planned = 0, served = 0, extra = 0, seen = 0, no_meal = 0, remaining = 0, pct = 0;
};
struct DaySummary {
    std::string hall;
    Date date;
    bool locked = false;
    DateTime cutoff;
    int64_t students = 0;
    std::vector<MealSummary> meals;
    const MealSummary& meal(const std::string& key) const;
    view::Value value() const;
};
DaySummary day_summary(const std::string& hall, const Date& d);

// ── serving ──
std::vector<StudentProfile> find_students(const std::string& hall, const std::string& q, int limit = 8);
struct MealState {
    bool meal_on = false, dining_enabled = false;
    std::optional<models::MealRecord> record;
    std::optional<models::DiningVisit> visit;
};
MealState student_meal_state(const StudentProfile& p, const Date& d, const std::string& meal);
struct RecordResult {
    std::optional<models::MealRecord> record;
    bool created = false;
    std::string msg;
};
RecordResult record_meal(const StudentProfile& p, const Date& d, const std::string& meal, std::optional<int64_t> actor_id,
                         const std::string& method = "counter", bool allow_extra = false,
                         std::optional<double> confidence = std::nullopt, std::optional<std::string> camera = std::nullopt,
                         std::optional<std::string> notes = std::nullopt);
std::pair<models::DiningVisit, bool> record_visit(const StudentProfile& p, const Date& d, const std::string& meal,
                                                  std::optional<std::string> camera, std::optional<double> confidence,
                                                  std::optional<DateTime> at = std::nullopt);

struct AttendanceRow {
    StudentProfile p;
    bool on = false;
    std::optional<models::MealRecord> record;
    std::optional<models::DiningVisit> visit;
    std::string cat;   // served / extra / came / no_meal / absent / off
};
std::vector<AttendanceRow> attendance(const std::string& hall, const Date& d, const std::string& meal);
std::vector<AttendanceRow> pending_students(const std::string& hall, const Date& d, const std::string& meal);
view::Value attendance_row_value(const AttendanceRow& r);

std::optional<models::ServiceSession> open_session(const std::string& hall, const Date& d, const std::string& meal);
models::ServiceSession start_session(const std::string& hall, const std::string& meal, int64_t actor_id);

std::map<std::pair<Date, std::string>, std::string> menus_for(const std::string& hall, const std::vector<Date>& dates);

struct StatementRow {
    StudentProfile profile;
    int64_t meals_on = 0, meals_off = 0, taken = 0, missed = 0, seen = 0, no_meal = 0;
};
struct Statement {
    Date first, last, upto;
    int64_t days = 0;
    std::vector<StatementRow> rows;
    view::Value value() const;
};
Statement monthly_statement(const std::string& hall, int year, int month);

std::vector<StudentProfile> hall_students(const std::string& hall, bool active_only, const std::string& order = "student_profiles.meal_id");

}  // namespace meals
