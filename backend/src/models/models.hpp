// Table rows as plain structs (same schema the SQLAlchemy app created, so existing databases keep working).
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "core/datetime.hpp"
#include "db/sqlite.hpp"

namespace models {

using core::Date;
using core::DateTime;
using OptStr = std::optional<std::string>;
using OptInt = std::optional<int64_t>;
using OptDbl = std::optional<double>;
using OptDT = std::optional<DateTime>;
using OptDate = std::optional<Date>;

struct User {
    int64_t id = 0;
    std::string username, password_hash, role;
    OptStr hall;
    std::string full_name;
    OptStr email, phone, avatar;
    bool is_active = true;
    bool must_change_password = false;
    OptDT created_at, last_login;

    static User from_row(const db::Row& r);
    std::string hall_or_empty() const { return hall.value_or(""); }
    std::string role_label() const;
    bool is_student() const { return role == "student"; }
    bool is_monitor() const;
    std::vector<std::string> readable_halls() const;
    std::vector<std::string> writable_halls() const;
    bool can_read_hall(const std::string& h) const;
    bool can_write_hall(const std::string& h) const;
    std::string initials() const;
    void set_password(const std::string& pw);
    bool check_password(const std::string& pw);   // upgrades legacy hashes in memory (caller saves)
};

struct StudentProfile {
    int64_t id = 0, user_id = 0;
    std::string student_id, meal_id, hall;
    OptStr room_no, faculty, department, batch, blood_group, guardian_name, guardian_phone, home_address, face_folder;
    int64_t face_count = 0;
    bool meal_enabled = true;
    OptStr created_by;
    OptDT created_at;

    static StudentProfile from_row(const db::Row& r);
};

struct MealPreference {
    int64_t id = 0, user_id = 0;
    Date date;
    bool breakfast = true, lunch = true, dinner = true;
    OptDT updated_at;
    OptInt updated_by;
    static MealPreference from_row(const db::Row& r);
    bool get(const std::string& meal) const;
    void set(const std::string& meal, bool v);
};

struct MealRecord {
    int64_t id = 0, user_id = 0;
    std::string hall;
    Date date;
    std::string meal_type, status = "ate_in_dining";
    bool entitled = true;
    OptStr method;
    OptInt served_by;
    OptDT served_at;
    OptDbl confidence;
    OptStr camera, notes;
    static MealRecord from_row(const db::Row& r);
};

struct DiningVisit {
    int64_t id = 0, user_id = 0;
    std::string hall;
    Date date;
    std::string meal_type;
    bool entitled = true;
    OptDT seen_at;
    OptStr camera;
    OptDbl confidence;
    static DiningVisit from_row(const db::Row& r);
};

struct ServiceSession {
    int64_t id = 0;
    std::string hall;
    Date date;
    std::string meal_type;
    OptInt started_by;
    OptDT started_at, ended_at;
    OptInt ended_by;
    bool is_open() const { return !ended_at.has_value(); }
    static ServiceSession from_row(const db::Row& r);
};

struct DailyMenu {
    int64_t id = 0;
    std::string hall;
    Date date;
    std::string meal_type, items;
    OptInt posted_by;
    OptDT updated_at;
    static DailyMenu from_row(const db::Row& r);
};

struct MovementLog {
    int64_t id = 0, user_id = 0;
    std::string hall, direction;
    DateTime timestamp;
    OptDbl confidence;
    OptStr method, logged_by;
    static MovementLog from_row(const db::Row& r);
};

struct Alert {
    int64_t id = 0;
    OptStr hall, kind, level;
    std::string title;
    OptStr message;
    OptInt user_id;
    OptDT created_at;
    bool resolved = false;
    static Alert from_row(const db::Row& r);
};

struct CameraConfig {
    int64_t id = 0;
    std::string hall, slot;
    OptStr url, label;
    bool enabled = false;
    std::string stream = "main";   // main / sub
    OptStr sub_url;                // typed sub-stream URL ("" = worked out from url)
    OptStr resolution;             // inference size "1280x720" ("" = auto: scaled to the slot's max width)
    static CameraConfig from_row(const db::Row& r);
};

// What a camera stream sends (learned from Test or a running camera), keyed by the masked URL.
struct StreamInfo {
    int width = 0, height = 0;
    std::string codec;
};

struct Notification {
    int64_t id = 0;
    OptInt user_id, sender_id;
    OptStr title, message, type, link;
    bool is_read = false;
    OptDT created_at;
    static Notification from_row(const db::Row& r);
};

struct Complaint {
    int64_t id = 0, user_id = 0;
    std::string hall, category = "other", subject, description;
    OptStr location;
    std::string priority = "normal", status = "pending";
    OptStr photo, admin_note;
    OptDT created_at, updated_at, resolved_at;
    OptInt handled_by;
    static Complaint from_row(const db::Row& r);
    std::string ticket() const;
    bool is_open() const { return status == "pending" || status == "in_progress"; }
};

struct ComplaintUpdate {
    int64_t id = 0, complaint_id = 0;
    OptStr status, note;
    OptInt by_id;
    OptDT created_at;
    static ComplaintUpdate from_row(const db::Row& r);
};

struct Announcement {
    int64_t id = 0;
    OptStr hall;
    std::string category = "general", title, body;
    OptDT event_at;
    OptStr venue;
    bool pinned = false;
    OptDate expires_on;
    OptStr attachment, attachment_name;
    OptInt created_by;
    OptDT created_at, updated_at;
    static Announcement from_row(const db::Row& r);
    bool attachment_is_image() const;
    bool expired() const;
};

struct Expense {
    int64_t id = 0;
    std::string hall;
    Date date;
    std::string scope = "day", item;
    OptDbl quantity;
    OptStr unit;
    OptDbl unit_price;
    double amount = 0;
    OptStr note;
    OptInt created_by;
    OptDT created_at;
    static Expense from_row(const db::Row& r);
};

struct BillingMonth {
    int64_t id = 0;
    std::string hall, month;
    double fixed_charge = 0;
    bool closed = false;
    OptDT closed_at;
    OptInt closed_by;
    static BillingMonth from_row(const db::Row& r);
};

struct Payment {
    int64_t id = 0, user_id = 0;
    std::string hall, month;
    double amount = 0;
    OptStr method, reference;
    OptInt received_by;
    OptDT created_at;
    static Payment from_row(const db::Row& r);
};

// ── persistence ──────────────────────────────────────────────────────────────
// insert() assigns id (and created_at-style defaults); update() writes every column.
void insert(User&);              void update(const User&);
void insert(StudentProfile&);    void update(const StudentProfile&);
void insert(MealRecord&);
void insert(DiningVisit&);
void insert(MovementLog&);
void insert(Alert&);
void insert(Notification&);
void insert(Complaint&);         void update(const Complaint&);
void insert(ComplaintUpdate&);
void insert(Announcement&);      void update(const Announcement&);
void insert(Expense&);
void insert(BillingMonth&);      void update(const BillingMonth&);
void insert(Payment&);
void insert(CameraConfig&);      void update(const CameraConfig&);
void save(MealPreference&);      // insert or update

// common lookups
std::optional<User> user_by_id(int64_t id);
std::optional<User> user_by_username(const std::string& username);
std::optional<StudentProfile> profile_by_id(int64_t id);
std::optional<StudentProfile> profile_by_user(int64_t user_id);
std::optional<CameraConfig> camera_config(const std::string& hall, const std::string& slot);
std::optional<StreamInfo> stream_info(const std::string& source);
void save_stream_info(const std::string& source, const StreamInfo& s);

void create_schema();            // CREATE TABLE IF NOT EXISTS … + new columns on old databases
void seed_defaults();            // default accounts (empty database) + camera slots
std::vector<std::string> default_password_accounts();   // active staff accounts still on their seeded password

}  // namespace models
