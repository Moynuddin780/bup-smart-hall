#include "services/routine.hpp"

#include "core/strings.hpp"
#include "db/sqlite.hpp"
#include "services/constants.hpp"
#include "services/meals.hpp"

namespace routine {

using view::Dict;
using view::Value;

namespace {
// The Male Hall routine (BUP mess hall, Sep 2026). Female Hall starts with the same one.
struct DefaultDay {
    int weekday;
    const char *breakfast, *lunch, *dinner;
};
const DefaultDay kDefault[] = {
    {5, "সুজি, রুটি", "রুই মাছ/মৌসুমি সবজি দিয়ে, ডাল, ভাত", "ডিম ভুনা (আলু দিয়ে), ভাত"},              // Saturday
    {6, "বেগুন ভাজা, খিচুড়ি (ল্যাটকা)", "আলু ভর্তা, ডাল, ভাত", "গরু/মুরগি, ডাল, ভাত"},                // Sunday
    {0, "বুটের ডাল, রুটি", "ডিম ভুনা (আলু দিয়ে), ভাত", "তেহারি, লেবু"},                               // Monday
    {1, "ডিম ভুনা, খিচুড়ি (ভুনা)", "মুরগি, ডাল, ভাত", "মুড়িঘন্ট, ভাত"},                                // Tuesday
    {2, "আলু ভাজি, রুটি", "মিশ্র সবজি, ডাল, ভাত", "গরু/মুরগি, খিচুড়ি (ভুনা), লেবু"},                  // Wednesday
    {3, "পেঁয়াজ ভর্তা, সবজি খিচুড়ি", "ডিম ভুনা, ডাল, ভাত", "রুই মাছ, ডাল, ভাত"},                     // Thursday
    {4, "ডিম, কলা, ব্রেড", "রোস্ট, বুটের ডাল, পোলাও, লেবু", "মিশ্র সবজি, ডাল, ভাত"},                  // Friday
};

void upsert(const std::string& hall, int weekday, const std::string& meal, const std::string& items, const db::Param& by) {
    db::exec("INSERT INTO food_routines (hall, weekday, meal_type, items, updated_by, updated_at) VALUES (?,?,?,?,?,?) "
             "ON CONFLICT(hall, weekday, meal_type) DO UPDATE SET items = excluded.items, updated_by = excluded.updated_by, "
             "updated_at = excluded.updated_at",
             {hall, weekday, meal, items, by, core::now()});
}
}  // namespace

const std::vector<int>& week_order() {
    static const std::vector<int> order{5, 6, 0, 1, 2, 3, 4};
    return order;
}

std::string day_name(int weekday) {
    static const char* kNames[] = {"Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday", "Sunday"};
    return weekday >= 0 && weekday < 7 ? kNames[weekday] : "";
}

Table get(const std::string& hall) {
    Table t;
    db::each("SELECT weekday, meal_type, items FROM food_routines WHERE hall = ?", {hall},
             [&](const db::Row& r) { t[{static_cast<int>(r.i("weekday")), r.s("meal_type")}] = r.s("items"); });
    return t;
}

void save(const std::string& hall, const Table& t, int64_t by) {
    db::Transaction tx;
    for (auto& [k, items] : t) upsert(hall, k.first, k.second, core::u8_take(core::trim(items), 300), by);
    tx.commit();
}

void seed_defaults() {
    db::Transaction tx;
    for (auto& hall : consts::hall_keys()) {
        if (db::scalar_int("SELECT COUNT(*) FROM food_routines WHERE hall = ?", {hall}) > 0) continue;
        for (auto& d : kDefault) {
            upsert(hall, d.weekday, "breakfast", d.breakfast, nullptr);
            upsert(hall, d.weekday, "lunch", d.lunch, nullptr);
            upsert(hall, d.weekday, "dinner", d.dinner, nullptr);
        }
    }
    tx.commit();
}

std::map<std::pair<core::Date, std::string>, std::string> menus_for(const std::string& hall, const std::vector<core::Date>& dates) {
    auto posted = meals::menus_for(hall, dates);
    auto t = get(hall);
    std::map<std::pair<core::Date, std::string>, std::string> out;
    for (auto& d : dates)
        for (auto& m : consts::meal_keys()) {
            auto p = posted.find({d, m});
            auto r = t.find({d.weekday(), m});
            std::string items = p != posted.end() && !core::trim(p->second).empty() ? p->second : r != t.end() ? r->second : "";
            if (!core::trim(items).empty()) out[{d, m}] = items;
        }
    return out;
}

std::map<std::string, std::pair<std::string, bool>> menu_of_day(const std::string& hall, core::Date d) {
    auto posted = meals::menus_for(hall, {d});
    auto routine = get(hall);
    std::map<std::string, std::pair<std::string, bool>> out;
    for (auto& m : consts::meal_keys()) {
        auto p = posted.find({d, m});
        if (p != posted.end() && !core::trim(p->second).empty()) {
            out[m] = {p->second, true};
        } else {
            auto r = routine.find({d.weekday(), m});
            out[m] = {r == routine.end() ? "" : r->second, false};
        }
    }
    return out;
}

Value table_value(const std::string& hall) {
    auto t = get(hall);
    int today = core::now().date.weekday();
    Value::List rows;
    for (int wd : week_order()) {
        auto meals = std::make_shared<Dict>();
        for (auto& m : consts::meal_keys()) {
            auto it = t.find({wd, m});
            meals->set(m, Value(it == t.end() ? "" : it->second));
        }
        rows.push_back(Dict::make({{"weekday", Value(wd)}, {"name", Value(day_name(wd))}, {"today", Value(wd == today)},
                                   {"meals", Value(meals)}}));
    }
    return Dict::make({{"hall", Value(hall)}, {"meals", meals::schedule_display()}, {"rows", Value(std::move(rows))},
                       {"empty", Value(t.empty())}});
}

Value today_value(const std::string& hall) {
    auto d = core::now().date;
    auto menu = menu_of_day(hall, d);
    auto current = meals::current_meal();
    Value::List out;
    auto schedule = meals::schedule_display();   // keep it alive while iterating
    for (auto& row : schedule.items()) {
        const auto& rd = *row.dict();
        std::string key = rd.find("key")->str();
        auto& [items, posted] = menu[key];
        out.push_back(Dict::make({{"key", Value(key)}, {"label", *rd.find("label")}, {"emoji", *rd.find("emoji")},
                                  {"icon", *rd.find("icon")}, {"range", *rd.find("range")}, {"text", Value(items)},
                                  {"posted", Value(posted)}, {"now", Value(current && *current == key)}}));
    }
    auto by_key = std::make_shared<Dict>();
    for (auto& m : out) by_key->set(m.dict()->find("key")->str(), m);
    return Dict::make({{"date", Value(d)}, {"day", Value(day_name(d.weekday()))}, {"meals", Value(std::move(out))}, {"by_key", Value(by_key)}});
}

}  // namespace routine
