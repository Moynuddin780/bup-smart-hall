#include "app/objects.hpp"

#include <unordered_map>

#include "core/strings.hpp"

namespace app::obj {

using models::User;

namespace {
class RowObject : public view::Object {
public:
    RowObject(std::string type, std::string id, std::function<Value(std::string_view)> getter, bool truthy)
        : type_(std::move(type)), id_(std::move(id)), get_(std::move(getter)), truthy_(truthy) {}
    Value attr(std::string_view name) const override { return get_(name); }
    std::string type_name() const override { return type_; }
    std::string identity() const override { return id_; }
    std::string str() const override { return "<" + type_ + " " + id_ + ">"; }
    bool truthy() const override { return truthy_; }

private:
    std::string type_, id_;
    std::function<Value(std::string_view)> get_;
    bool truthy_;
};

thread_local std::unordered_map<int64_t, std::optional<User>> t_users;
thread_local std::unordered_map<int64_t, std::optional<models::StudentProfile>> t_profiles;

Value user_ref(const std::optional<int64_t>& id) {
    if (!id) return Value::none();
    auto u = cached_user(*id);
    return u ? user(*u) : Value::none();
}

std::string idstr(const char* type, int64_t id) { return std::string(type) + ":" + std::to_string(id); }
}  // namespace

Value object(std::string type_name, std::string identity, std::function<Value(std::string_view)> getter, bool truthy) {
    return Value(std::make_shared<RowObject>(std::move(type_name), std::move(identity), std::move(getter), truthy));
}

std::optional<User> cached_user(int64_t id) {
    auto it = t_users.find(id);
    if (it != t_users.end()) return it->second;
    auto u = models::user_by_id(id);
    t_users.emplace(id, u);
    return u;
}

std::optional<models::StudentProfile> cached_profile_of(int64_t user_id) {
    auto it = t_profiles.find(user_id);
    if (it != t_profiles.end()) return it->second;
    auto p = models::profile_by_user(user_id);
    t_profiles.emplace(user_id, p);
    return p;
}

void clear_cache() {
    t_users.clear();
    t_profiles.clear();
}

Value strings(const std::vector<std::string>& v) {
    Value::List out;
    for (auto& s : v) out.emplace_back(s);
    return Value(std::move(out));
}

Value user(const User& u) {
    return object("User", idstr("User", u.id), [u](std::string_view n) -> Value {
        if (n == "id") return Value(u.id);
        if (n == "username") return Value(u.username);
        if (n == "role") return Value(u.role);
        if (n == "hall") return Value(u.hall);
        if (n == "full_name") return Value(u.full_name);
        if (n == "email") return Value(u.email);
        if (n == "phone") return Value(u.phone);
        if (n == "avatar") return Value(u.avatar);
        if (n == "is_active") return Value(u.is_active);
        if (n == "must_change_password") return Value(u.must_change_password);
        if (n == "created_at") return Value(u.created_at);
        if (n == "last_login") return Value(u.last_login);
        if (n == "role_label") return Value(u.role_label());
        if (n == "is_student") return Value(u.is_student());
        if (n == "is_monitor") return Value(u.is_monitor());
        if (n == "readable_halls") return strings(u.readable_halls());
        if (n == "writable_halls") return strings(u.writable_halls());
        if (n == "initials") return Value(u.initials());
        if (n == "is_authenticated") return Value(true);
        if (n == "is_anonymous") return Value(false);
        if (n == "can_write_hall")
            return Value::function("can_write_hall", [u](const view::CallArgs& a) { return Value(u.can_write_hall(a.get(0, "hall").to_string())); });
        if (n == "can_read_hall")
            return Value::function("can_read_hall", [u](const view::CallArgs& a) { return Value(u.can_read_hall(a.get(0, "hall").to_string())); });
        if (n == "student") {
            auto p = cached_profile_of(u.id);
            return p ? profile(*p) : Value::none();
        }
        return Value();
    });
}

Value anonymous_user() {
    return object("AnonymousUser", "anon", [](std::string_view n) -> Value {
        if (n == "is_authenticated" || n == "is_active") return Value(false);
        if (n == "is_anonymous") return Value(true);
        return Value();
    });
}

Value profile(const models::StudentProfile& p) {
    return object("StudentProfile", idstr("StudentProfile", p.id), [p](std::string_view n) -> Value {
        if (n == "id") return Value(p.id);
        if (n == "user_id") return Value(p.user_id);
        if (n == "student_id") return Value(p.student_id);
        if (n == "meal_id") return Value(p.meal_id);
        if (n == "hall") return Value(p.hall);
        if (n == "room_no") return Value(p.room_no);
        if (n == "faculty") return Value(p.faculty);
        if (n == "department") return Value(p.department);
        if (n == "batch") return Value(p.batch);
        if (n == "blood_group") return Value(p.blood_group);
        if (n == "guardian_name") return Value(p.guardian_name);
        if (n == "guardian_phone") return Value(p.guardian_phone);
        if (n == "home_address") return Value(p.home_address);
        if (n == "face_folder") return Value(p.face_folder);
        if (n == "face_count") return Value(p.face_count);
        if (n == "meal_enabled") return Value(p.meal_enabled);
        if (n == "created_by") return Value(p.created_by);
        if (n == "created_at") return Value(p.created_at);
        if (n == "user" || n == "name" || n == "active") {
            auto u = cached_user(p.user_id);
            if (n == "user") return u ? user(*u) : Value::none();
            if (n == "name") return Value(u ? u->full_name : std::string());
            return Value(u && u->is_active);
        }
        return Value();
    });
}

Value meal_record(const models::MealRecord& r) {
    return object("MealRecord", idstr("MealRecord", r.id), [r](std::string_view n) -> Value {
        if (n == "id") return Value(r.id);
        if (n == "user_id") return Value(r.user_id);
        if (n == "hall") return Value(r.hall);
        if (n == "date") return Value(r.date);
        if (n == "meal_type") return Value(r.meal_type);
        if (n == "status") return Value(r.status);
        if (n == "entitled") return Value(r.entitled);
        if (n == "method") return Value(r.method);
        if (n == "served_by") return Value(r.served_by);
        if (n == "served_at") return Value(r.served_at);
        if (n == "confidence") return Value(r.confidence);
        if (n == "camera") return Value(r.camera);
        if (n == "notes") return Value(r.notes);
        if (n == "student") return user_ref(r.user_id);
        if (n == "server") return user_ref(r.served_by);
        return Value();
    });
}

Value visit(const models::DiningVisit& v) {
    return object("DiningVisit", idstr("DiningVisit", v.id), [v](std::string_view n) -> Value {
        if (n == "id") return Value(v.id);
        if (n == "user_id") return Value(v.user_id);
        if (n == "hall") return Value(v.hall);
        if (n == "date") return Value(v.date);
        if (n == "meal_type") return Value(v.meal_type);
        if (n == "entitled") return Value(v.entitled);
        if (n == "seen_at") return Value(v.seen_at);
        if (n == "camera") return Value(v.camera);
        if (n == "confidence") return Value(v.confidence);
        if (n == "student") return user_ref(v.user_id);
        return Value();
    });
}

Value service_session(const models::ServiceSession& s) {
    return object("ServiceSession", idstr("ServiceSession", s.id), [s](std::string_view n) -> Value {
        if (n == "id") return Value(s.id);
        if (n == "hall") return Value(s.hall);
        if (n == "date") return Value(s.date);
        if (n == "meal_type") return Value(s.meal_type);
        if (n == "started_by") return Value(s.started_by);
        if (n == "started_at") return Value(s.started_at);
        if (n == "ended_at") return Value(s.ended_at);
        if (n == "ended_by") return Value(s.ended_by);
        if (n == "is_open") return Value(s.is_open());
        if (n == "starter") return user_ref(s.started_by);
        return Value();
    });
}

Value movement(const models::MovementLog& l) {
    return object("MovementLog", idstr("MovementLog", l.id), [l](std::string_view n) -> Value {
        if (n == "id") return Value(l.id);
        if (n == "user_id") return Value(l.user_id);
        if (n == "hall") return Value(l.hall);
        if (n == "direction") return Value(l.direction);
        if (n == "timestamp") return Value(l.timestamp);
        if (n == "confidence") return Value(l.confidence);
        if (n == "method") return Value(l.method);
        if (n == "logged_by") return Value(l.logged_by);
        if (n == "date") return Value(l.timestamp.date);
        if (n == "time") return Value(core::strftime(l.timestamp, "%H:%M:%S"));
        if (n == "student") return user_ref(l.user_id);
        return Value();
    });
}

Value alert(const models::Alert& a) {
    return object("Alert", idstr("Alert", a.id), [a](std::string_view n) -> Value {
        if (n == "id") return Value(a.id);
        if (n == "hall") return Value(a.hall);
        if (n == "kind") return Value(a.kind);
        if (n == "level") return Value(a.level);
        if (n == "title") return Value(a.title);
        if (n == "message") return Value(a.message);
        if (n == "user_id") return Value(a.user_id);
        if (n == "created_at") return Value(a.created_at);
        if (n == "resolved") return Value(a.resolved);
        if (n == "student") return user_ref(a.user_id);
        return Value();
    });
}

Value camera(const models::CameraConfig& c) {
    return object("CameraConfig", idstr("CameraConfig", c.id), [c](std::string_view n) -> Value {
        if (n == "id") return Value(c.id);
        if (n == "hall") return Value(c.hall);
        if (n == "slot") return Value(c.slot);
        if (n == "url") return Value(c.url);
        if (n == "label") return Value(c.label);
        if (n == "enabled") return Value(c.enabled);
        if (n == "stream") return Value(c.stream);
        if (n == "sub_url") return Value(c.sub_url);
        if (n == "resolution") return Value(c.resolution);
        return Value();
    });
}

Value notification(const models::Notification& x) {
    return object("Notification", idstr("Notification", x.id), [x](std::string_view n) -> Value {
        if (n == "id") return Value(x.id);
        if (n == "user_id") return Value(x.user_id);
        if (n == "sender_id") return Value(x.sender_id);
        if (n == "title") return Value(x.title);
        if (n == "message") return Value(x.message);
        if (n == "type") return Value(x.type);
        if (n == "link") return Value(x.link);
        if (n == "is_read") return Value(x.is_read);
        if (n == "created_at") return Value(x.created_at);
        if (n == "sender") return user_ref(x.sender_id);
        return Value();
    });
}

Value complaint_update(const models::ComplaintUpdate& u) {
    return object("ComplaintUpdate", idstr("ComplaintUpdate", u.id), [u](std::string_view n) -> Value {
        if (n == "id") return Value(u.id);
        if (n == "complaint_id") return Value(u.complaint_id);
        if (n == "status") return Value(u.status);
        if (n == "note") return Value(u.note);
        if (n == "by_id") return Value(u.by_id);
        if (n == "created_at") return Value(u.created_at);
        if (n == "by") return user_ref(u.by_id);
        return Value();
    });
}

Value complaint(const models::Complaint& c) {
    return object("Complaint", idstr("Complaint", c.id), [c](std::string_view n) -> Value {
        if (n == "id") return Value(c.id);
        if (n == "user_id") return Value(c.user_id);
        if (n == "hall") return Value(c.hall);
        if (n == "category") return Value(c.category);
        if (n == "subject") return Value(c.subject);
        if (n == "description") return Value(c.description);
        if (n == "location") return Value(c.location);
        if (n == "priority") return Value(c.priority);
        if (n == "status") return Value(c.status);
        if (n == "photo") return Value(c.photo);
        if (n == "admin_note") return Value(c.admin_note);
        if (n == "created_at") return Value(c.created_at);
        if (n == "updated_at") return Value(c.updated_at);
        if (n == "resolved_at") return Value(c.resolved_at);
        if (n == "handled_by") return Value(c.handled_by);
        if (n == "ticket") return Value(c.ticket());
        if (n == "is_open") return Value(c.is_open());
        if (n == "student") return user_ref(c.user_id);
        if (n == "handler") return user_ref(c.handled_by);
        if (n == "updates")
            return list(db::all<models::ComplaintUpdate>("SELECT * FROM complaint_updates WHERE complaint_id = ? ORDER BY created_at",
                                                         {c.id}, models::ComplaintUpdate::from_row),
                        complaint_update);
        return Value();
    });
}

Value announcement(const models::Announcement& a) {
    return object("Announcement", idstr("Announcement", a.id), [a](std::string_view n) -> Value {
        if (n == "id") return Value(a.id);
        if (n == "hall") return Value(a.hall);
        if (n == "category") return Value(a.category);
        if (n == "title") return Value(a.title);
        if (n == "body") return Value(a.body);
        if (n == "event_at") return Value(a.event_at);
        if (n == "venue") return Value(a.venue);
        if (n == "pinned") return Value(a.pinned);
        if (n == "expires_on") return Value(a.expires_on);
        if (n == "attachment") return Value(a.attachment);
        if (n == "attachment_name") return Value(a.attachment_name);
        if (n == "created_by") return Value(a.created_by);
        if (n == "created_at") return Value(a.created_at);
        if (n == "updated_at") return Value(a.updated_at);
        if (n == "attachment_is_image") return Value(a.attachment_is_image());
        if (n == "expired") return Value(a.expired());
        if (n == "author") return user_ref(a.created_by);
        return Value();
    });
}

Value expense(const models::Expense& e) {
    return object("Expense", idstr("Expense", e.id), [e](std::string_view n) -> Value {
        if (n == "id") return Value(e.id);
        if (n == "hall") return Value(e.hall);
        if (n == "date") return Value(e.date);
        if (n == "scope") return Value(e.scope);
        if (n == "item") return Value(e.item);
        if (n == "quantity") return Value(e.quantity);
        if (n == "unit") return Value(e.unit);
        if (n == "unit_price") return Value(e.unit_price);
        if (n == "amount") return Value(e.amount);
        if (n == "note") return Value(e.note);
        if (n == "created_by") return Value(e.created_by);
        if (n == "created_at") return Value(e.created_at);
        if (n == "author") return user_ref(e.created_by);
        return Value();
    });
}

Value payment(const models::Payment& p) {
    return object("Payment", idstr("Payment", p.id), [p](std::string_view n) -> Value {
        if (n == "id") return Value(p.id);
        if (n == "user_id") return Value(p.user_id);
        if (n == "hall") return Value(p.hall);
        if (n == "month") return Value(p.month);
        if (n == "amount") return Value(p.amount);
        if (n == "method") return Value(p.method);
        if (n == "reference") return Value(p.reference);
        if (n == "received_by") return Value(p.received_by);
        if (n == "created_at") return Value(p.created_at);
        if (n == "student") return user_ref(p.user_id);
        if (n == "receiver") return user_ref(p.received_by);
        return Value();
    });
}

Value billing_month(const models::BillingMonth& b) {
    return object("BillingMonth", idstr("BillingMonth", b.id), [b](std::string_view n) -> Value {
        if (n == "id") return Value(b.id);
        if (n == "hall") return Value(b.hall);
        if (n == "month") return Value(b.month);
        if (n == "fixed_charge") return Value(b.fixed_charge);
        if (n == "closed") return Value(b.closed);
        if (n == "closed_at") return Value(b.closed_at);
        if (n == "closed_by") return Value(b.closed_by);
        return Value();
    });
}

Value pagination(Value::List items, int64_t total, int64_t page, int64_t per_page) {
    int64_t pages = per_page > 0 ? (total + per_page - 1) / per_page : 0;
    auto shared = std::make_shared<Value::List>(std::move(items));
    return object("Pagination", "pg", [shared, total, page, per_page, pages](std::string_view n) -> Value {
        if (n == "items") return Value(shared);
        if (n == "total") return Value(total);
        if (n == "page") return Value(page);
        if (n == "per_page") return Value(per_page);
        if (n == "pages") return Value(pages);
        if (n == "has_prev") return Value(page > 1);
        if (n == "has_next") return Value(page < pages);
        if (n == "prev_num") return page > 1 ? Value(page - 1) : Value::none();
        if (n == "next_num") return page < pages ? Value(page + 1) : Value::none();
        return Value();
    });
}

}  // namespace app::obj
