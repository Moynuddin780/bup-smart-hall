// Shared, rarely-changing constants (halls, roles, meals, complaint / notice / billing vocab).
// Order matters: templates iterate them like the Python dicts did.
#pragma once
#include <string>
#include <utility>
#include <vector>

#include "view/value.hpp"

namespace consts {

struct Hall {
    std::string key, name, short_name, prefix, icon, color;
};
struct Role {
    std::string key, label, icon;
    bool hall_bound;
};
struct Meal {
    std::string key, label, emoji, icon;
};

const std::vector<Hall>& halls();
const std::vector<Role>& roles();
const std::vector<Meal>& meals();
const std::vector<std::string>& hall_keys();     // ["male", "female"]
const std::vector<std::string>& meal_keys();     // ["breakfast", "lunch", "dinner"]
const Hall* hall(const std::string& key);
const Role* role(const std::string& key);
const Meal* meal(const std::string& key);
bool is_hall(const std::string& key);
bool is_meal(const std::string& key);

extern const std::vector<std::string> kStaffRoles;     // admin, provost, registrar, cook, distributor
extern const std::vector<std::string> kMonitorRoles;   // superadmin, admin, provost, registrar
extern const std::vector<std::string> kFaculties;
extern const std::vector<std::string> kBloodGroups;
extern const std::vector<std::string> kAllowedImg;     // jpg jpeg png bmp webp
extern const std::vector<std::string> kCameraSlots;    // gate_in … dining_4
extern const std::vector<std::pair<std::string, std::string>> kCameraSlotLabels;

constexpr int kComplaintOverdueDays = 3;
constexpr int kComplaintReopenDays = 7;
bool is_complaint_category(const std::string&);
bool is_complaint_status(const std::string&);
bool is_complaint_priority(const std::string&);
bool is_notice_category(const std::string&);
bool is_expense_scope(const std::string&);
bool is_payment_method(const std::string&);
std::string complaint_category_label(const std::string&);
std::string complaint_status_label(const std::string&);
std::string complaint_priority_label(const std::string&);
std::string expense_scope_label(const std::string&);
std::string payment_method_label(const std::string&);
std::string meal_status_label(const std::string&);

// The same structures as template values (HALLS, ROLES, MEALS, MEAL_STATUS, COMPLAINT_STATUS …)
view::Value halls_value();
view::Value roles_value();
view::Value meals_value();
view::Value meal_status_value();
view::Value complaint_categories_value();
view::Value complaint_status_value();
view::Value complaint_priority_value();
view::Value notice_categories_value();
view::Value expense_scopes_value();
view::Value payment_methods_value();
view::Value string_list(const std::vector<std::string>& v);

}  // namespace consts
