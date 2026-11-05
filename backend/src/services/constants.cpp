#include "services/constants.hpp"

#include <algorithm>

namespace consts {

using view::Dict;
using view::Value;

namespace {
struct Labeled {
    std::string key, label, icon, badge, hint;
};

const std::vector<Labeled> kComplaintCategories = {
    {"room", "Room & furniture", "fa-bed", "", ""},
    {"electricity", "Electricity, fan, light", "fa-bolt", "", ""},
    {"water", "Water & washroom", "fa-faucet-drip", "", ""},
    {"internet", "Wi-Fi / internet", "fa-wifi", "", ""},
    {"cleanliness", "Cleanliness", "fa-broom", "", ""},
    {"food", "Dining & food", "fa-utensils", "", ""},
    {"security", "Security & gate", "fa-shield-halved", "", ""},
    {"health", "Health & medical", "fa-kit-medical", "", ""},
    {"conduct", "Ragging / misconduct", "fa-user-slash", "", ""},
    {"other", "Other", "fa-circle-question", "", ""},
};
const std::vector<Labeled> kComplaintStatus = {
    {"pending", "Pending", "fa-hourglass-half", "b-warn", ""},
    {"in_progress", "In process", "fa-screwdriver-wrench", "b-navy", ""},
    {"resolved", "Solved", "fa-circle-check", "b-ok", ""},
    {"rejected", "Closed", "fa-circle-xmark", "b-mute", ""},
};
const std::vector<Labeled> kComplaintPriority = {
    {"normal", "Normal", "", "b-mute", ""},
    {"high", "High", "", "b-warn", ""},
    {"urgent", "Urgent", "", "b-bad", ""},
};
const std::vector<Labeled> kNoticeCategories = {
    {"general", "General", "fa-bullhorn", "b-navy", ""},
    {"event", "Program / event", "fa-calendar-day", "b-gold", ""},
    {"meal", "Dining", "fa-utensils", "b-lunch", ""},
    {"academic", "Academic", "fa-book-open", "b-dinner", ""},
    {"urgent", "Urgent", "fa-triangle-exclamation", "b-bad", ""},
};
const std::vector<Labeled> kExpenseScopes = {
    {"breakfast", "Breakfast", "", "", "only that day's breakfast"},
    {"lunch", "Lunch", "", "", "only that day's lunch"},
    {"dinner", "Dinner", "", "", "only that day's dinner"},
    {"day", "Whole day", "", "", "shared by all meals of that day"},
    {"month", "Whole month", "", "", "bulk stock, gas, staff — shared by every meal of the month"},
};
const std::vector<std::pair<std::string, std::string>> kPaymentMethods = {
    {"cash", "Cash"}, {"bkash", "bKash"}, {"nagad", "Nagad"}, {"rocket", "Rocket"}, {"bank", "Bank"}};
const std::vector<std::pair<std::string, std::pair<std::string, std::string>>> kMealStatus = {
    {"ate_in_dining", {"Served", "success"}},
    {"took_away", {"Served (late)", "warning"}},
    {"unauthorized", {"Extra (meal off)", "danger"}},
};

const Labeled* find(const std::vector<Labeled>& v, const std::string& k) {
    for (auto& x : v)
        if (x.key == k) return &x;
    return nullptr;
}
}  // namespace

const std::vector<Hall>& halls() {
    static const std::vector<Hall> v = {
        {"male", "Male Hall", "Male Hall", "M", "fa-mars", "#1565C0"},
        {"female", "Female Hall", "Female Hall", "F", "fa-venus", "#AD1457"},
    };
    return v;
}

const std::vector<Role>& roles() {
    static const std::vector<Role> v = {
        {"superadmin", "Super Admin", "fa-crown", false},
        {"admin", "Hall Admin", "fa-user-shield", true},
        {"provost", "Provost", "fa-graduation-cap", true},
        {"registrar", "Registrar", "fa-building-columns", false},
        {"cook", "Cook", "fa-kitchen-set", true},
        {"distributor", "Meal Distributor", "fa-bowl-food", true},
        {"student", "Student", "fa-user-graduate", true},
    };
    return v;
}

const std::vector<Meal>& meals() {
    static const std::vector<Meal> v = {
        {"breakfast", "Breakfast", "☀️", "fa-mug-hot"},
        {"lunch", "Lunch", "🍛", "fa-bowl-rice"},
        {"dinner", "Dinner", "🌙", "fa-moon"},
    };
    return v;
}

const std::vector<std::string>& hall_keys() {
    static const std::vector<std::string> v = {"male", "female"};
    return v;
}
const std::vector<std::string>& meal_keys() {
    static const std::vector<std::string> v = {"breakfast", "lunch", "dinner"};
    return v;
}

const Hall* hall(const std::string& key) {
    for (auto& h : halls())
        if (h.key == key) return &h;
    return nullptr;
}
const Role* role(const std::string& key) {
    for (auto& r : roles())
        if (r.key == key) return &r;
    return nullptr;
}
const Meal* meal(const std::string& key) {
    for (auto& m : meals())
        if (m.key == key) return &m;
    return nullptr;
}
bool is_hall(const std::string& key) { return hall(key) != nullptr; }
bool is_meal(const std::string& key) { return meal(key) != nullptr; }

const std::vector<std::string> kStaffRoles = {"admin", "provost", "registrar", "cook", "distributor"};
const std::vector<std::string> kMonitorRoles = {"superadmin", "admin", "provost", "registrar"};
const std::vector<std::string> kFaculties = {
    "Faculty of Science & Technology (FST)",       "Faculty of Business Studies (FBS)",
    "Faculty of Security & Strategic Studies (FSSS)", "Faculty of Arts & Social Sciences (FASS)",
    "Faculty of Medical Studies (FMS)",
};
const std::vector<std::string> kBloodGroups = {"A+", "A-", "B+", "B-", "AB+", "AB-", "O+", "O-"};
const std::vector<std::string> kAllowedImg = {"jpg", "jpeg", "png", "bmp", "webp"};
const std::vector<std::string> kCameraSlots = {"gate_in", "gate_out", "dining_1", "dining_2", "dining_3", "dining_4"};
const std::vector<std::pair<std::string, std::string>> kCameraSlotLabels = {
    {"gate_in", "Gate – Entry"},   {"gate_out", "Gate – Exit"},   {"dining_1", "Dining Cam 1"},
    {"dining_2", "Dining Cam 2"}, {"dining_3", "Dining Cam 3"}, {"dining_4", "Dining Cam 4"}};

bool is_complaint_category(const std::string& k) { return find(kComplaintCategories, k); }
bool is_complaint_status(const std::string& k) { return find(kComplaintStatus, k); }
bool is_complaint_priority(const std::string& k) { return find(kComplaintPriority, k); }
bool is_notice_category(const std::string& k) { return find(kNoticeCategories, k); }
bool is_expense_scope(const std::string& k) { return find(kExpenseScopes, k); }
bool is_payment_method(const std::string& k) {
    return std::any_of(kPaymentMethods.begin(), kPaymentMethods.end(), [&](auto& p) { return p.first == k; });
}
std::string complaint_category_label(const std::string& k) {
    auto p = find(kComplaintCategories, k);
    return p ? p->label : k;
}
std::string complaint_status_label(const std::string& k) {
    auto p = find(kComplaintStatus, k);
    return p ? p->label : k;
}
std::string complaint_priority_label(const std::string& k) {
    auto p = find(kComplaintPriority, k);
    return p ? p->label : k;
}
std::string expense_scope_label(const std::string& k) {
    auto p = find(kExpenseScopes, k);
    return p ? p->label : k;
}
std::string payment_method_label(const std::string& k) {
    for (auto& [key, label] : kPaymentMethods)
        if (key == k) return label;
    return k;
}
std::string meal_status_label(const std::string& k) {
    for (auto& [key, lb] : kMealStatus)
        if (key == k) return lb.first;
    return k;
}

// ── template values ──────────────────────────────────────────────────────────
Value halls_value() {
    static const Value v = [] {
        auto d = std::make_shared<Dict>();
        for (auto& h : halls())
            d->set(Value(h.key), Dict::make({{"name", h.name}, {"short", h.short_name}, {"prefix", h.prefix},
                                             {"icon", h.icon}, {"color", h.color}}));
        return Value(d);
    }();
    return v;
}

Value roles_value() {
    static const Value v = [] {
        auto d = std::make_shared<Dict>();
        for (auto& r : roles())
            d->set(Value(r.key), Dict::make({{"label", r.label}, {"icon", r.icon}, {"hall_bound", r.hall_bound}}));
        return Value(d);
    }();
    return v;
}

Value meals_value() {
    static const Value v = [] {
        auto d = std::make_shared<Dict>();
        for (auto& m : meals())
            d->set(Value(m.key), Dict::make({{"label", m.label}, {"emoji", m.emoji}, {"icon", m.icon}}));
        return Value(d);
    }();
    return v;
}

Value meal_status_value() {
    static const Value v = [] {
        auto d = std::make_shared<Dict>();
        for (auto& [k, lb] : kMealStatus) d->set(Value(k), Dict::make({{"label", lb.first}, {"badge", lb.second}}));
        return Value(d);
    }();
    return v;
}

namespace {
Value labeled_value(const std::vector<Labeled>& src, bool icon, bool badge, bool hint) {
    auto d = std::make_shared<Dict>();
    for (auto& x : src) {
        auto e = std::make_shared<Dict>();
        e->set("label", Value(x.label));
        if (icon) e->set("icon", Value(x.icon));
        if (badge) e->set("badge", Value(x.badge));
        if (hint) e->set("hint", Value(x.hint));
        d->set(Value(x.key), Value(e));
    }
    return Value(d);
}
}  // namespace

Value complaint_categories_value() {
    static const Value v = labeled_value(kComplaintCategories, true, false, false);
    return v;
}
Value complaint_status_value() {
    static const Value v = [] {
        auto d = std::make_shared<Dict>();
        for (auto& x : kComplaintStatus)
            d->set(Value(x.key), Dict::make({{"label", x.label}, {"badge", x.badge}, {"icon", x.icon}}));
        return Value(d);
    }();
    return v;
}
Value complaint_priority_value() {
    static const Value v = labeled_value(kComplaintPriority, false, true, false);
    return v;
}
Value notice_categories_value() {
    static const Value v = [] {
        auto d = std::make_shared<Dict>();
        for (auto& x : kNoticeCategories)
            d->set(Value(x.key), Dict::make({{"label", x.label}, {"icon", x.icon}, {"badge", x.badge}}));
        return Value(d);
    }();
    return v;
}
Value expense_scopes_value() {
    static const Value v = labeled_value(kExpenseScopes, false, false, true);
    return v;
}
Value payment_methods_value() {
    static const Value v = [] {
        auto d = std::make_shared<Dict>();
        for (auto& [k, label] : kPaymentMethods) d->set(Value(k), Value(label));
        return Value(d);
    }();
    return v;
}

Value string_list(const std::vector<std::string>& v) {
    Value::List out;
    for (auto& s : v) out.emplace_back(s);
    return Value(std::move(out));
}

}  // namespace consts
