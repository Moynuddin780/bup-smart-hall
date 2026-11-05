// Weekly food routine of each hall: what is cooked for breakfast, lunch and dinner on each day of the
// week (Saturday … Friday). Everyone sees it on their dashboard; hall admins edit it.
//
// The daily menu follows the routine automatically. When the kitchen posts a different menu for a
// date (Kitchen board → "Post the menu"), that posted menu wins for that date only.
#pragma once
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "core/datetime.hpp"
#include "view/value.hpp"

namespace routine {

const std::vector<int>& week_order();   // Saturday … Friday, as core::Date::weekday() numbers (Monday = 0)
std::string day_name(int weekday);      // "Saturday"

using Table = std::map<std::pair<int, std::string>, std::string>;   // (weekday, meal) → items
Table get(const std::string& hall);
void save(const std::string& hall, const Table& t, int64_t by);
void seed_defaults();                   // halls without a routine get the default one

// Menus of the dates: the kitchen's posted menu, else the routine. (date, meal) → items (empty ones left out)
std::map<std::pair<core::Date, std::string>, std::string> menus_for(const std::string& hall, const std::vector<core::Date>& dates);
// The day's menu: the kitchen's posted menu, else the routine. meal → (items, posted by the kitchen)
std::map<std::string, std::pair<std::string, bool>> menu_of_day(const std::string& hall, core::Date d);

// template data
view::Value table_value(const std::string& hall);   // {hall, meals: schedule, rows: [{weekday, name, today, meals}]}
view::Value today_value(const std::string& hall);   // {date, day, meals: [{key, label, emoji, range, text, posted, now}], by_key}

}  // namespace routine
