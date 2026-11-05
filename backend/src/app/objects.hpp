// Database rows as template objects (attributes + lazy relationships, like SQLAlchemy models in Jinja).
#pragma once
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "models/models.hpp"
#include "view/value.hpp"

namespace app::obj {

using view::Value;

Value user(const models::User& u);
Value anonymous_user();
Value profile(const models::StudentProfile& p);
Value meal_record(const models::MealRecord& r);
Value visit(const models::DiningVisit& v);
Value service_session(const models::ServiceSession& s);
Value movement(const models::MovementLog& l);
Value alert(const models::Alert& a);
Value camera(const models::CameraConfig& c);
Value notification(const models::Notification& n);
Value complaint(const models::Complaint& c);
Value complaint_update(const models::ComplaintUpdate& u);
Value announcement(const models::Announcement& a);
Value expense(const models::Expense& e);
Value payment(const models::Payment& p);
Value billing_month(const models::BillingMonth& b);

template <typename T>
Value list(const std::vector<T>& rows, Value (*fn)(const T&)) {
    Value::List out;
    out.reserve(rows.size());
    for (auto& r : rows) out.push_back(fn(r));
    return Value(std::move(out));
}
Value strings(const std::vector<std::string>& v);

// Flask-SQLAlchemy Pagination
Value pagination(Value::List items, int64_t total, int64_t page, int64_t per_page);

// Generic host object built from a getter (for request, view helpers …)
Value object(std::string type_name, std::string identity, std::function<Value(std::string_view)> getter,
             bool truthy = true);

// Relationship cache: valid while a template renders (avoids N+1 lookups of the same user)
std::optional<models::User> cached_user(int64_t id);
std::optional<models::StudentProfile> cached_profile_of(int64_t user_id);
void clear_cache();

}  // namespace app::obj
