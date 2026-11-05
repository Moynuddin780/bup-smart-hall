#include "models/models.hpp"

#include <algorithm>

#include "core/strings.hpp"
#include "security/passwords.hpp"
#include "services/constants.hpp"
#include "services/streams.hpp"

namespace models {

using db::Param;
using db::Params;

// ── User ─────────────────────────────────────────────────────────────────────
User User::from_row(const db::Row& r) {
    User u;
    u.id = r.i("id");
    u.username = r.s("username");
    u.password_hash = r.s("password_hash");
    u.role = r.s("role");
    u.hall = r.os("hall");
    u.full_name = r.s("full_name");
    u.email = r.os("email");
    u.phone = r.os("phone");
    u.avatar = r.os("avatar");
    u.is_active = r.b("is_active");
    u.must_change_password = r.b("must_change_password");
    u.created_at = r.odt("created_at");
    u.last_login = r.odt("last_login");
    return u;
}

std::string User::role_label() const {
    auto r = consts::role(role);
    return r ? r->label : role;
}

bool User::is_monitor() const {
    return std::find(consts::kMonitorRoles.begin(), consts::kMonitorRoles.end(), role) != consts::kMonitorRoles.end();
}

std::vector<std::string> User::readable_halls() const {
    if (role == "superadmin" || role == "registrar") return consts::hall_keys();
    if (hall && consts::is_hall(*hall)) return {*hall};
    return {};
}

std::vector<std::string> User::writable_halls() const {
    if (role == "superadmin") return consts::hall_keys();
    if (role == "admin" && hall && consts::is_hall(*hall)) return {*hall};
    return {};
}

bool User::can_read_hall(const std::string& h) const {
    auto v = readable_halls();
    return std::find(v.begin(), v.end(), h) != v.end();
}

bool User::can_write_hall(const std::string& h) const {
    auto v = writable_halls();
    return std::find(v.begin(), v.end(), h) != v.end();
}

std::string User::initials() const {
    auto parts = core::split_ws(full_name.empty() ? username : full_name);
    std::string out;
    for (size_t i = 0; i < parts.size() && i < 2; ++i) out += parts[i].substr(0, 1);
    return core::upper(out);
}

void User::set_password(const std::string& pw) { password_hash = security::hash_password(pw); }

bool User::check_password(const std::string& pw) {
    bool ok = security::check_password(password_hash, pw);
    if (ok && security::is_legacy(password_hash)) set_password(pw);
    return ok;
}

void insert(User& u) {
    if (!u.created_at) u.created_at = core::real_now();
    db::exec("INSERT INTO users (username, password_hash, role, hall, full_name, email, phone, avatar, is_active, "
             "must_change_password, created_at, last_login) VALUES (?,?,?,?,?,?,?,?,?,?,?,?)",
             {u.username, u.password_hash, u.role, u.hall, u.full_name, u.email, u.phone, u.avatar, u.is_active,
              u.must_change_password, u.created_at, u.last_login});
    u.id = db::last_insert_id();
}

void update(const User& u) {
    db::exec("UPDATE users SET username=?, password_hash=?, role=?, hall=?, full_name=?, email=?, phone=?, avatar=?, "
             "is_active=?, must_change_password=?, created_at=?, last_login=? WHERE id=?",
             {u.username, u.password_hash, u.role, u.hall, u.full_name, u.email, u.phone, u.avatar, u.is_active,
              u.must_change_password, u.created_at, u.last_login, u.id});
}

// ── StudentProfile ───────────────────────────────────────────────────────────
StudentProfile StudentProfile::from_row(const db::Row& r) {
    StudentProfile p;
    p.id = r.i("id");
    p.user_id = r.i("user_id");
    p.student_id = r.s("student_id");
    p.meal_id = r.s("meal_id");
    p.hall = r.s("hall");
    p.room_no = r.os("room_no");
    p.faculty = r.os("faculty");
    p.department = r.os("department");
    p.batch = r.os("batch");
    p.blood_group = r.os("blood_group");
    p.guardian_name = r.os("guardian_name");
    p.guardian_phone = r.os("guardian_phone");
    p.home_address = r.os("home_address");
    p.face_folder = r.os("face_folder");
    p.face_count = r.oi("face_count").value_or(0);
    p.meal_enabled = r.b("meal_enabled");
    p.created_by = r.os("created_by");
    p.created_at = r.odt("created_at");
    return p;
}

void insert(StudentProfile& p) {
    if (!p.created_at) p.created_at = core::real_now();
    db::exec("INSERT INTO student_profiles (user_id, student_id, meal_id, hall, room_no, faculty, department, batch, "
             "blood_group, guardian_name, guardian_phone, home_address, face_folder, face_count, meal_enabled, "
             "created_by, created_at) VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)",
             {p.user_id, p.student_id, p.meal_id, p.hall, p.room_no, p.faculty, p.department, p.batch, p.blood_group,
              p.guardian_name, p.guardian_phone, p.home_address, p.face_folder, p.face_count, p.meal_enabled,
              p.created_by, p.created_at});
    p.id = db::last_insert_id();
}

void update(const StudentProfile& p) {
    db::exec("UPDATE student_profiles SET user_id=?, student_id=?, meal_id=?, hall=?, room_no=?, faculty=?, department=?, "
             "batch=?, blood_group=?, guardian_name=?, guardian_phone=?, home_address=?, face_folder=?, face_count=?, "
             "meal_enabled=?, created_by=?, created_at=? WHERE id=?",
             {p.user_id, p.student_id, p.meal_id, p.hall, p.room_no, p.faculty, p.department, p.batch, p.blood_group,
              p.guardian_name, p.guardian_phone, p.home_address, p.face_folder, p.face_count, p.meal_enabled,
              p.created_by, p.created_at, p.id});
}

// ── meals ────────────────────────────────────────────────────────────────────
MealPreference MealPreference::from_row(const db::Row& r) {
    MealPreference m;
    m.id = r.i("id");
    m.user_id = r.i("user_id");
    m.date = r.d("date");
    m.breakfast = r.b("breakfast");
    m.lunch = r.b("lunch");
    m.dinner = r.b("dinner");
    m.updated_at = r.odt("updated_at");
    m.updated_by = r.oi("updated_by");
    return m;
}

bool MealPreference::get(const std::string& meal) const {
    if (meal == "breakfast") return breakfast;
    if (meal == "lunch") return lunch;
    return dinner;
}

void MealPreference::set(const std::string& meal, bool v) {
    if (meal == "breakfast") breakfast = v;
    else if (meal == "lunch") lunch = v;
    else dinner = v;
}

void save(MealPreference& m) {
    m.updated_at = core::real_now();
    if (m.id == 0) {
        db::exec("INSERT INTO meal_preferences (user_id, date, breakfast, lunch, dinner, updated_at, updated_by) VALUES (?,?,?,?,?,?,?)",
                 {m.user_id, m.date, m.breakfast, m.lunch, m.dinner, m.updated_at, m.updated_by});
        m.id = db::last_insert_id();
    } else {
        db::exec("UPDATE meal_preferences SET breakfast=?, lunch=?, dinner=?, updated_at=?, updated_by=? WHERE id=?",
                 {m.breakfast, m.lunch, m.dinner, m.updated_at, m.updated_by, m.id});
    }
}

MealRecord MealRecord::from_row(const db::Row& r) {
    MealRecord m;
    m.id = r.i("id");
    m.user_id = r.i("user_id");
    m.hall = r.s("hall");
    m.date = r.d("date");
    m.meal_type = r.s("meal_type");
    m.status = r.s("status");
    m.entitled = r.b("entitled");
    m.method = r.os("method");
    m.served_by = r.oi("served_by");
    m.served_at = r.odt("served_at");
    m.confidence = r.of("confidence");
    m.camera = r.os("camera");
    m.notes = r.os("notes");
    return m;
}

void insert(MealRecord& m) {
    if (!m.served_at) m.served_at = core::real_now();
    if (!m.method) m.method = "counter";
    db::exec("INSERT INTO meal_records (user_id, hall, date, meal_type, status, entitled, method, served_by, served_at, "
             "confidence, camera, notes) VALUES (?,?,?,?,?,?,?,?,?,?,?,?)",
             {m.user_id, m.hall, m.date, m.meal_type, m.status, m.entitled, m.method, m.served_by, m.served_at,
              m.confidence, m.camera, m.notes});
    m.id = db::last_insert_id();
}

DiningVisit DiningVisit::from_row(const db::Row& r) {
    DiningVisit v;
    v.id = r.i("id");
    v.user_id = r.i("user_id");
    v.hall = r.s("hall");
    v.date = r.d("date");
    v.meal_type = r.s("meal_type");
    v.entitled = r.b("entitled");
    v.seen_at = r.odt("seen_at");
    v.camera = r.os("camera");
    v.confidence = r.of("confidence");
    return v;
}

void insert(DiningVisit& v) {
    if (!v.seen_at) v.seen_at = core::real_now();
    db::exec("INSERT INTO dining_visits (user_id, hall, date, meal_type, entitled, seen_at, camera, confidence) VALUES (?,?,?,?,?,?,?,?)",
             {v.user_id, v.hall, v.date, v.meal_type, v.entitled, v.seen_at, v.camera, v.confidence});
    v.id = db::last_insert_id();
}

ServiceSession ServiceSession::from_row(const db::Row& r) {
    ServiceSession s;
    s.id = r.i("id");
    s.hall = r.s("hall");
    s.date = r.d("date");
    s.meal_type = r.s("meal_type");
    s.started_by = r.oi("started_by");
    s.started_at = r.odt("started_at");
    s.ended_at = r.odt("ended_at");
    s.ended_by = r.oi("ended_by");
    return s;
}

DailyMenu DailyMenu::from_row(const db::Row& r) {
    DailyMenu m;
    m.id = r.i("id");
    m.hall = r.s("hall");
    m.date = r.d("date");
    m.meal_type = r.s("meal_type");
    m.items = r.s("items");
    m.posted_by = r.oi("posted_by");
    m.updated_at = r.odt("updated_at");
    return m;
}

// ── gate ─────────────────────────────────────────────────────────────────────
MovementLog MovementLog::from_row(const db::Row& r) {
    MovementLog l;
    l.id = r.i("id");
    l.user_id = r.i("user_id");
    l.hall = r.s("hall");
    l.direction = r.s("direction");
    l.timestamp = r.dt("timestamp");
    l.confidence = r.of("confidence");
    l.method = r.os("method");
    l.logged_by = r.os("logged_by");
    return l;
}

void insert(MovementLog& l) {
    if (!l.method) l.method = "face";
    db::exec("INSERT INTO movement_logs (user_id, hall, direction, timestamp, confidence, method, logged_by) VALUES (?,?,?,?,?,?,?)",
             {l.user_id, l.hall, l.direction, l.timestamp, l.confidence, l.method, l.logged_by});
    l.id = db::last_insert_id();
}

Alert Alert::from_row(const db::Row& r) {
    Alert a;
    a.id = r.i("id");
    a.hall = r.os("hall");
    a.kind = r.os("kind");
    a.level = r.os("level");
    a.title = r.s("title");
    a.message = r.os("message");
    a.user_id = r.oi("user_id");
    a.created_at = r.odt("created_at");
    a.resolved = r.ob("resolved").value_or(false);
    return a;
}

void insert(Alert& a) {
    if (!a.created_at) a.created_at = core::real_now();
    if (!a.kind) a.kind = "gate";
    if (!a.level) a.level = "warning";
    db::exec("INSERT INTO alerts (hall, kind, level, title, message, user_id, created_at, resolved) VALUES (?,?,?,?,?,?,?,?)",
             {a.hall, a.kind, a.level, a.title, a.message, a.user_id, a.created_at, a.resolved});
    a.id = db::last_insert_id();
}

CameraConfig CameraConfig::from_row(const db::Row& r) {
    CameraConfig c;
    c.id = r.i("id");
    c.hall = r.s("hall");
    c.slot = r.s("slot");
    c.url = r.os("url");
    c.label = r.os("label");
    c.enabled = r.b("enabled");
    c.stream = r.s("stream") == "sub" ? "sub" : "main";
    c.sub_url = r.os("sub_url");
    c.resolution = r.os("resolution");
    return c;
}

void insert(CameraConfig& c) {
    db::exec("INSERT INTO camera_configs (hall, slot, url, label, enabled, stream, sub_url, resolution) VALUES (?,?,?,?,?,?,?,?)",
             {c.hall, c.slot, c.url, c.label, c.enabled, c.stream, c.sub_url, c.resolution});
    c.id = db::last_insert_id();
}

void update(const CameraConfig& c) {
    db::exec("UPDATE camera_configs SET url=?, label=?, enabled=?, stream=?, sub_url=?, resolution=? WHERE id=?",
             {c.url, c.label, c.enabled, c.stream, c.sub_url, c.resolution, c.id});
}

Notification Notification::from_row(const db::Row& r) {
    Notification n;
    n.id = r.i("id");
    n.user_id = r.oi("user_id");
    n.sender_id = r.oi("sender_id");
    n.title = r.os("title");
    n.message = r.os("message");
    n.type = r.os("type");
    n.link = r.os("link");
    n.is_read = r.ob("is_read").value_or(false);
    n.created_at = r.odt("created_at");
    return n;
}

void insert(Notification& n) {
    if (!n.created_at) n.created_at = core::real_now();
    if (!n.type) n.type = "info";
    db::exec("INSERT INTO notifications (user_id, sender_id, title, message, type, link, is_read, created_at) VALUES (?,?,?,?,?,?,?,?)",
             {n.user_id, n.sender_id, n.title, n.message, n.type, n.link, n.is_read, n.created_at});
    n.id = db::last_insert_id();
}

// ── complaints / notices ─────────────────────────────────────────────────────
Complaint Complaint::from_row(const db::Row& r) {
    Complaint c;
    c.id = r.i("id");
    c.user_id = r.i("user_id");
    c.hall = r.s("hall");
    c.category = r.s("category");
    c.subject = r.s("subject");
    c.description = r.s("description");
    c.location = r.os("location");
    c.priority = r.s("priority");
    c.status = r.s("status");
    c.photo = r.os("photo");
    c.admin_note = r.os("admin_note");
    c.created_at = r.odt("created_at");
    c.updated_at = r.odt("updated_at");
    c.resolved_at = r.odt("resolved_at");
    c.handled_by = r.oi("handled_by");
    return c;
}

std::string Complaint::ticket() const {
    char buf[32];
    std::snprintf(buf, sizeof buf, "C-%05lld", static_cast<long long>(id));
    return buf;
}

void insert(Complaint& c) {
    auto now = core::real_now();
    if (!c.created_at) c.created_at = now;
    if (!c.updated_at) c.updated_at = now;
    db::exec("INSERT INTO complaints (user_id, hall, category, subject, description, location, priority, status, photo, "
             "admin_note, created_at, updated_at, resolved_at, handled_by) VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?,?)",
             {c.user_id, c.hall, c.category, c.subject, c.description, c.location, c.priority, c.status, c.photo,
              c.admin_note, c.created_at, c.updated_at, c.resolved_at, c.handled_by});
    c.id = db::last_insert_id();
}

void update(const Complaint& c) {
    db::exec("UPDATE complaints SET category=?, subject=?, description=?, location=?, priority=?, status=?, photo=?, "
             "admin_note=?, updated_at=?, resolved_at=?, handled_by=? WHERE id=?",
             {c.category, c.subject, c.description, c.location, c.priority, c.status, c.photo, c.admin_note,
              c.updated_at, c.resolved_at, c.handled_by, c.id});
}

ComplaintUpdate ComplaintUpdate::from_row(const db::Row& r) {
    ComplaintUpdate u;
    u.id = r.i("id");
    u.complaint_id = r.i("complaint_id");
    u.status = r.os("status");
    u.note = r.os("note");
    u.by_id = r.oi("by_id");
    u.created_at = r.odt("created_at");
    return u;
}

void insert(ComplaintUpdate& u) {
    if (!u.created_at) u.created_at = core::real_now();
    db::exec("INSERT INTO complaint_updates (complaint_id, status, note, by_id, created_at) VALUES (?,?,?,?,?)",
             {u.complaint_id, u.status, u.note, u.by_id, u.created_at});
    u.id = db::last_insert_id();
}

Announcement Announcement::from_row(const db::Row& r) {
    Announcement a;
    a.id = r.i("id");
    a.hall = r.os("hall");
    a.category = r.s("category");
    a.title = r.s("title");
    a.body = r.s("body");
    a.event_at = r.odt("event_at");
    a.venue = r.os("venue");
    a.pinned = r.b("pinned");
    a.expires_on = r.od("expires_on");
    a.attachment = r.os("attachment");
    a.attachment_name = r.os("attachment_name");
    a.created_by = r.oi("created_by");
    a.created_at = r.odt("created_at");
    a.updated_at = r.odt("updated_at");
    return a;
}

bool Announcement::attachment_is_image() const { return attachment && !core::ends_with(core::lower(*attachment), ".pdf"); }
bool Announcement::expired() const { return expires_on && *expires_on < core::real_now().date; }

void insert(Announcement& a) {
    auto now = core::real_now();
    if (!a.created_at) a.created_at = now;
    if (!a.updated_at) a.updated_at = now;
    db::exec("INSERT INTO announcements (hall, category, title, body, event_at, venue, pinned, expires_on, attachment, "
             "attachment_name, created_by, created_at, updated_at) VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?)",
             {a.hall, a.category, a.title, a.body, a.event_at, a.venue, a.pinned, a.expires_on, a.attachment,
              a.attachment_name, a.created_by, a.created_at, a.updated_at});
    a.id = db::last_insert_id();
}

void update(const Announcement& a) {
    db::exec("UPDATE announcements SET hall=?, category=?, title=?, body=?, event_at=?, venue=?, pinned=?, expires_on=?, "
             "attachment=?, attachment_name=?, updated_at=? WHERE id=?",
             {a.hall, a.category, a.title, a.body, a.event_at, a.venue, a.pinned, a.expires_on, a.attachment,
              a.attachment_name, a.updated_at, a.id});
}

// ── billing ──────────────────────────────────────────────────────────────────
Expense Expense::from_row(const db::Row& r) {
    Expense e;
    e.id = r.i("id");
    e.hall = r.s("hall");
    e.date = r.d("date");
    e.scope = r.s("scope");
    e.item = r.s("item");
    e.quantity = r.of("quantity");
    e.unit = r.os("unit");
    e.unit_price = r.of("unit_price");
    e.amount = r.f("amount");
    e.note = r.os("note");
    e.created_by = r.oi("created_by");
    e.created_at = r.odt("created_at");
    return e;
}

void insert(Expense& e) {
    if (!e.created_at) e.created_at = core::real_now();
    db::exec("INSERT INTO expenses (hall, date, scope, item, quantity, unit, unit_price, amount, note, created_by, created_at) "
             "VALUES (?,?,?,?,?,?,?,?,?,?,?)",
             {e.hall, e.date, e.scope, e.item, e.quantity, e.unit, e.unit_price, e.amount, e.note, e.created_by, e.created_at});
    e.id = db::last_insert_id();
}

BillingMonth BillingMonth::from_row(const db::Row& r) {
    BillingMonth b;
    b.id = r.i("id");
    b.hall = r.s("hall");
    b.month = r.s("month");
    b.fixed_charge = r.f("fixed_charge");
    b.closed = r.b("closed");
    b.closed_at = r.odt("closed_at");
    b.closed_by = r.oi("closed_by");
    return b;
}

void insert(BillingMonth& b) {
    db::exec("INSERT INTO billing_months (hall, month, fixed_charge, closed, closed_at, closed_by) VALUES (?,?,?,?,?,?)",
             {b.hall, b.month, b.fixed_charge, b.closed, b.closed_at, b.closed_by});
    b.id = db::last_insert_id();
}

void update(const BillingMonth& b) {
    db::exec("UPDATE billing_months SET fixed_charge=?, closed=?, closed_at=?, closed_by=? WHERE id=?",
             {b.fixed_charge, b.closed, b.closed_at, b.closed_by, b.id});
}

Payment Payment::from_row(const db::Row& r) {
    Payment p;
    p.id = r.i("id");
    p.user_id = r.i("user_id");
    p.hall = r.s("hall");
    p.month = r.s("month");
    p.amount = r.f("amount");
    p.method = r.os("method");
    p.reference = r.os("reference");
    p.received_by = r.oi("received_by");
    p.created_at = r.odt("created_at");
    return p;
}

void insert(Payment& p) {
    if (!p.created_at) p.created_at = core::real_now();
    if (!p.method) p.method = "cash";
    db::exec("INSERT INTO payments (user_id, hall, month, amount, method, reference, received_by, created_at) VALUES (?,?,?,?,?,?,?,?)",
             {p.user_id, p.hall, p.month, p.amount, p.method, p.reference, p.received_by, p.created_at});
    p.id = db::last_insert_id();
}

// ── lookups ──────────────────────────────────────────────────────────────────
std::optional<User> user_by_id(int64_t id) { return db::one<User>("SELECT * FROM users WHERE id = ?", {id}, User::from_row); }
std::optional<User> user_by_username(const std::string& username) {
    return db::one<User>("SELECT * FROM users WHERE username = ?", {username}, User::from_row);
}
std::optional<StudentProfile> profile_by_id(int64_t id) {
    return db::one<StudentProfile>("SELECT * FROM student_profiles WHERE id = ?", {id}, StudentProfile::from_row);
}
std::optional<StudentProfile> profile_by_user(int64_t user_id) {
    return db::one<StudentProfile>("SELECT * FROM student_profiles WHERE user_id = ?", {user_id}, StudentProfile::from_row);
}
std::optional<CameraConfig> camera_config(const std::string& hall, const std::string& slot) {
    return db::one<CameraConfig>("SELECT * FROM camera_configs WHERE hall = ? AND slot = ?", {hall, slot}, CameraConfig::from_row);
}

std::optional<StreamInfo> stream_info(const std::string& source) {
    return db::one<StreamInfo>("SELECT * FROM camera_streams WHERE source = ?", {source}, [](const db::Row& r) {
        return StreamInfo{static_cast<int>(r.i("width")), static_cast<int>(r.i("height")), r.os("codec").value_or("")};
    });
}

void save_stream_info(const std::string& source, const StreamInfo& s) {
    db::exec("INSERT INTO camera_streams (source, width, height, codec, probed_at) VALUES (?,?,?,?,?) "
             "ON CONFLICT(source) DO UPDATE SET width = excluded.width, height = excluded.height, codec = excluded.codec, "
             "probed_at = excluded.probed_at",
             {source, static_cast<int64_t>(s.width), static_cast<int64_t>(s.height), s.codec, core::real_now()});
}

// ── schema ───────────────────────────────────────────────────────────────────
void create_schema() {
    db::exec_script(R"SQL(
CREATE TABLE IF NOT EXISTS users (
	id INTEGER NOT NULL, username VARCHAR(60) NOT NULL, password_hash VARCHAR(256) NOT NULL, role VARCHAR(20) NOT NULL,
	hall VARCHAR(20), full_name VARCHAR(120) NOT NULL, email VARCHAR(120), phone VARCHAR(30), avatar VARCHAR(255),
	is_active BOOLEAN NOT NULL, must_change_password BOOLEAN NOT NULL, created_at DATETIME, last_login DATETIME,
	PRIMARY KEY (id));
CREATE UNIQUE INDEX IF NOT EXISTS ix_users_username ON users (username);
CREATE INDEX IF NOT EXISTS ix_users_role ON users (role);
CREATE INDEX IF NOT EXISTS ix_users_hall ON users (hall);
CREATE TABLE IF NOT EXISTS student_profiles (
	id INTEGER NOT NULL, user_id INTEGER NOT NULL, student_id VARCHAR(30) NOT NULL, meal_id VARCHAR(12) NOT NULL,
	hall VARCHAR(20) NOT NULL, room_no VARCHAR(20), faculty VARCHAR(120), department VARCHAR(120), batch VARCHAR(20),
	blood_group VARCHAR(5), guardian_name VARCHAR(120), guardian_phone VARCHAR(30), home_address VARCHAR(255),
	face_folder VARCHAR(255), face_count INTEGER, meal_enabled BOOLEAN NOT NULL, created_by VARCHAR(60), created_at DATETIME,
	PRIMARY KEY (id), UNIQUE (user_id), FOREIGN KEY(user_id) REFERENCES users (id));
CREATE UNIQUE INDEX IF NOT EXISTS ix_student_profiles_student_id ON student_profiles (student_id);
CREATE UNIQUE INDEX IF NOT EXISTS ix_student_profiles_meal_id ON student_profiles (meal_id);
CREATE INDEX IF NOT EXISTS ix_student_profiles_hall ON student_profiles (hall);
CREATE TABLE IF NOT EXISTS meal_preferences (
	id INTEGER NOT NULL, user_id INTEGER NOT NULL, date DATE NOT NULL, breakfast BOOLEAN NOT NULL, lunch BOOLEAN NOT NULL,
	dinner BOOLEAN NOT NULL, updated_at DATETIME, updated_by INTEGER, PRIMARY KEY (id),
	CONSTRAINT uq_pref_user_date UNIQUE (user_id, date), FOREIGN KEY(user_id) REFERENCES users (id),
	FOREIGN KEY(updated_by) REFERENCES users (id));
CREATE INDEX IF NOT EXISTS ix_meal_preferences_user_id ON meal_preferences (user_id);
CREATE INDEX IF NOT EXISTS ix_meal_preferences_date ON meal_preferences (date);
CREATE TABLE IF NOT EXISTS meal_records (
	id INTEGER NOT NULL, user_id INTEGER NOT NULL, hall VARCHAR(20) NOT NULL, date DATE NOT NULL, meal_type VARCHAR(20) NOT NULL,
	status VARCHAR(20) NOT NULL, entitled BOOLEAN NOT NULL, method VARCHAR(20), served_by INTEGER, served_at DATETIME,
	confidence FLOAT, camera VARCHAR(30), notes VARCHAR(255), PRIMARY KEY (id),
	CONSTRAINT uq_record_user_date_meal UNIQUE (user_id, date, meal_type), FOREIGN KEY(user_id) REFERENCES users (id),
	FOREIGN KEY(served_by) REFERENCES users (id));
CREATE INDEX IF NOT EXISTS ix_meal_records_user_id ON meal_records (user_id);
CREATE INDEX IF NOT EXISTS ix_meal_records_hall ON meal_records (hall);
CREATE INDEX IF NOT EXISTS ix_meal_records_date ON meal_records (date);
CREATE TABLE IF NOT EXISTS dining_visits (
	id INTEGER NOT NULL, user_id INTEGER NOT NULL, hall VARCHAR(20) NOT NULL, date DATE NOT NULL, meal_type VARCHAR(20) NOT NULL,
	entitled BOOLEAN NOT NULL, seen_at DATETIME, camera VARCHAR(30), confidence FLOAT, PRIMARY KEY (id),
	CONSTRAINT uq_visit_user_date_meal UNIQUE (user_id, date, meal_type), FOREIGN KEY(user_id) REFERENCES users (id));
CREATE INDEX IF NOT EXISTS ix_dining_visits_user_id ON dining_visits (user_id);
CREATE INDEX IF NOT EXISTS ix_dining_visits_hall ON dining_visits (hall);
CREATE INDEX IF NOT EXISTS ix_dining_visits_date ON dining_visits (date);
CREATE TABLE IF NOT EXISTS service_sessions (
	id INTEGER NOT NULL, hall VARCHAR(20) NOT NULL, date DATE NOT NULL, meal_type VARCHAR(20) NOT NULL, started_by INTEGER,
	started_at DATETIME, ended_at DATETIME, ended_by INTEGER, PRIMARY KEY (id),
	CONSTRAINT uq_service_hall_date_meal UNIQUE (hall, date, meal_type), FOREIGN KEY(started_by) REFERENCES users (id),
	FOREIGN KEY(ended_by) REFERENCES users (id));
CREATE INDEX IF NOT EXISTS ix_service_sessions_hall ON service_sessions (hall);
CREATE TABLE IF NOT EXISTS daily_menus (
	id INTEGER NOT NULL, hall VARCHAR(20) NOT NULL, date DATE NOT NULL, meal_type VARCHAR(20) NOT NULL, items VARCHAR(500) NOT NULL,
	posted_by INTEGER, updated_at DATETIME, PRIMARY KEY (id), CONSTRAINT uq_menu_hall_date_meal UNIQUE (hall, date, meal_type),
	FOREIGN KEY(posted_by) REFERENCES users (id));
CREATE TABLE IF NOT EXISTS movement_logs (
	id INTEGER NOT NULL, user_id INTEGER NOT NULL, hall VARCHAR(20) NOT NULL, direction VARCHAR(4) NOT NULL, timestamp DATETIME NOT NULL,
	confidence FLOAT, method VARCHAR(10), logged_by VARCHAR(60), PRIMARY KEY (id), FOREIGN KEY(user_id) REFERENCES users (id));
CREATE INDEX IF NOT EXISTS ix_movement_logs_user_id ON movement_logs (user_id);
CREATE INDEX IF NOT EXISTS ix_movement_logs_hall ON movement_logs (hall);
CREATE INDEX IF NOT EXISTS ix_movement_logs_timestamp ON movement_logs (timestamp);
CREATE TABLE IF NOT EXISTS alerts (
	id INTEGER NOT NULL, hall VARCHAR(20), kind VARCHAR(10), level VARCHAR(10), title VARCHAR(200) NOT NULL, message VARCHAR(500),
	user_id INTEGER, created_at DATETIME, resolved BOOLEAN, PRIMARY KEY (id), FOREIGN KEY(user_id) REFERENCES users (id));
CREATE INDEX IF NOT EXISTS ix_alerts_hall ON alerts (hall);
CREATE INDEX IF NOT EXISTS ix_alerts_created_at ON alerts (created_at);
CREATE TABLE IF NOT EXISTS camera_configs (
	id INTEGER NOT NULL, hall VARCHAR(20) NOT NULL, slot VARCHAR(20) NOT NULL, url VARCHAR(500), label VARCHAR(60),
	enabled BOOLEAN NOT NULL, stream VARCHAR(8) NOT NULL DEFAULT 'main', sub_url VARCHAR(500), resolution VARCHAR(16),
	PRIMARY KEY (id), CONSTRAINT uq_camera_hall_slot UNIQUE (hall, slot));
CREATE TABLE IF NOT EXISTS food_routines (
	id INTEGER NOT NULL, hall VARCHAR(20) NOT NULL, weekday INTEGER NOT NULL, meal_type VARCHAR(20) NOT NULL,
	items VARCHAR(300) NOT NULL DEFAULT '', updated_by INTEGER, updated_at DATETIME, PRIMARY KEY (id),
	CONSTRAINT uq_routine_hall_day_meal UNIQUE (hall, weekday, meal_type), FOREIGN KEY(updated_by) REFERENCES users (id));
CREATE TABLE IF NOT EXISTS camera_streams (
	source VARCHAR(500) NOT NULL, width INTEGER NOT NULL, height INTEGER NOT NULL, codec VARCHAR(20), probed_at DATETIME,
	PRIMARY KEY (source));
CREATE TABLE IF NOT EXISTS notifications (
	id INTEGER NOT NULL, user_id INTEGER, sender_id INTEGER, title VARCHAR(200), message TEXT, type VARCHAR(20), link VARCHAR(255),
	is_read BOOLEAN, created_at DATETIME, PRIMARY KEY (id), FOREIGN KEY(user_id) REFERENCES users (id),
	FOREIGN KEY(sender_id) REFERENCES users (id));
CREATE INDEX IF NOT EXISTS ix_notifications_user_id ON notifications (user_id);
CREATE TABLE IF NOT EXISTS settings ("key" VARCHAR(60) NOT NULL, value TEXT, PRIMARY KEY ("key"));
CREATE TABLE IF NOT EXISTS complaints (
	id INTEGER NOT NULL, user_id INTEGER NOT NULL, hall VARCHAR(20) NOT NULL, category VARCHAR(20) NOT NULL, subject VARCHAR(150) NOT NULL,
	description TEXT NOT NULL, location VARCHAR(80), priority VARCHAR(10) NOT NULL, status VARCHAR(20) NOT NULL, photo VARCHAR(255),
	admin_note TEXT, created_at DATETIME, updated_at DATETIME, resolved_at DATETIME, handled_by INTEGER, PRIMARY KEY (id),
	FOREIGN KEY(user_id) REFERENCES users (id), FOREIGN KEY(handled_by) REFERENCES users (id));
CREATE INDEX IF NOT EXISTS ix_complaints_user_id ON complaints (user_id);
CREATE INDEX IF NOT EXISTS ix_complaints_hall ON complaints (hall);
CREATE INDEX IF NOT EXISTS ix_complaints_status ON complaints (status);
CREATE INDEX IF NOT EXISTS ix_complaints_created_at ON complaints (created_at);
CREATE TABLE IF NOT EXISTS complaint_updates (
	id INTEGER NOT NULL, complaint_id INTEGER NOT NULL, status VARCHAR(20), note TEXT, by_id INTEGER, created_at DATETIME,
	PRIMARY KEY (id), FOREIGN KEY(complaint_id) REFERENCES complaints (id), FOREIGN KEY(by_id) REFERENCES users (id));
CREATE INDEX IF NOT EXISTS ix_complaint_updates_complaint_id ON complaint_updates (complaint_id);
CREATE TABLE IF NOT EXISTS announcements (
	id INTEGER NOT NULL, hall VARCHAR(20), category VARCHAR(20) NOT NULL, title VARCHAR(200) NOT NULL, body TEXT NOT NULL,
	event_at DATETIME, venue VARCHAR(120), pinned BOOLEAN NOT NULL, expires_on DATE, attachment VARCHAR(255),
	attachment_name VARCHAR(255), created_by INTEGER, created_at DATETIME, updated_at DATETIME, PRIMARY KEY (id),
	FOREIGN KEY(created_by) REFERENCES users (id));
CREATE INDEX IF NOT EXISTS ix_announcements_hall ON announcements (hall);
CREATE INDEX IF NOT EXISTS ix_announcements_created_at ON announcements (created_at);
CREATE TABLE IF NOT EXISTS expenses (
	id INTEGER NOT NULL, hall VARCHAR(20) NOT NULL, date DATE NOT NULL, scope VARCHAR(10) NOT NULL, item VARCHAR(120) NOT NULL,
	quantity FLOAT, unit VARCHAR(20), unit_price FLOAT, amount FLOAT NOT NULL, note VARCHAR(255), created_by INTEGER,
	created_at DATETIME, PRIMARY KEY (id), FOREIGN KEY(created_by) REFERENCES users (id));
CREATE INDEX IF NOT EXISTS ix_expenses_hall ON expenses (hall);
CREATE INDEX IF NOT EXISTS ix_expenses_date ON expenses (date);
CREATE TABLE IF NOT EXISTS billing_months (
	id INTEGER NOT NULL, hall VARCHAR(20) NOT NULL, month VARCHAR(7) NOT NULL, fixed_charge FLOAT NOT NULL, closed BOOLEAN NOT NULL,
	closed_at DATETIME, closed_by INTEGER, PRIMARY KEY (id), CONSTRAINT uq_billing_hall_month UNIQUE (hall, month),
	FOREIGN KEY(closed_by) REFERENCES users (id));
CREATE TABLE IF NOT EXISTS payments (
	id INTEGER NOT NULL, user_id INTEGER NOT NULL, hall VARCHAR(20) NOT NULL, month VARCHAR(7) NOT NULL, amount FLOAT NOT NULL,
	method VARCHAR(20), reference VARCHAR(60), received_by INTEGER, created_at DATETIME, PRIMARY KEY (id),
	FOREIGN KEY(user_id) REFERENCES users (id), FOREIGN KEY(received_by) REFERENCES users (id));
CREATE INDEX IF NOT EXISTS ix_payments_user_id ON payments (user_id);
CREATE INDEX IF NOT EXISTS ix_payments_hall ON payments (hall);
CREATE INDEX IF NOT EXISTS ix_payments_month ON payments (month);
)SQL");

    // columns added after the first release (older databases)
    struct Col {
        const char *table, *name, *ddl;
    };
    static const Col kNew[] = {{"camera_configs", "enabled", "BOOLEAN NOT NULL DEFAULT 0"},
                               {"alerts", "kind", "VARCHAR(10) DEFAULT 'gate'"},
                               {"notifications", "link", "VARCHAR(255)"},
                               {"camera_configs", "stream", "VARCHAR(8) NOT NULL DEFAULT 'main'"},
                               {"camera_configs", "sub_url", "VARCHAR(500)"},
                               {"camera_configs", "resolution", "VARCHAR(16)"}};
    bool added_stream = false;
    for (auto& c : kNew) {
        bool have = false;
        db::each(std::string("PRAGMA table_info(") + c.table + ")", {}, [&](const db::Row& r) { have |= r.s("name") == c.name; });
        if (!have) {
            db::exec(std::string("ALTER TABLE ") + c.table + " ADD COLUMN " + c.name + " " + c.ddl);
            added_stream |= std::string(c.name) == "stream";
        }
    }
    if (added_stream)   // a sub-stream URL typed before streams could be chosen keeps running the sub-stream
        for (auto& c : db::all<CameraConfig>("SELECT * FROM camera_configs", {}, CameraConfig::from_row))
            if (c.url && streams::is_sub_url(core::trim(*c.url)))
                db::exec("UPDATE camera_configs SET stream = 'sub' WHERE id = ?", {c.id});
}

namespace {
struct Seed {
    const char *username, *password, *role, *hall, *name, *email;
};
const Seed kUsers[] = {
        {"superadmin", "hallguard@2024", "superadmin", nullptr, "Super Administrator", "superadmin@bup.edu.bd"},
        {"male_admin1", "male@2024", "admin", "male", "Male Hall Admin 1", "malehall1@bup.edu.bd"},
        {"male_admin2", "male@2024", "admin", "male", "Male Hall Admin 2", "malehall2@bup.edu.bd"},
        {"female_admin1", "female@2024", "admin", "female", "Female Hall Admin 1", "femalehall1@bup.edu.bd"},
        {"female_admin2", "female@2024", "admin", "female", "Female Hall Admin 2", "femalehall2@bup.edu.bd"},
        {"provost_male", "provost@2024", "provost", "male", "Provost – Male Hall", "provost.male@bup.edu.bd"},
        {"provost_female", "provost@2024", "provost", "female", "Provost – Female Hall", "provost.female@bup.edu.bd"},
        {"registrar", "registrar@2024", "registrar", nullptr, "University Registrar", "registrar@bup.edu.bd"},
        {"cook_male", "cook@2024", "cook", "male", "Male Hall Cook", nullptr},
        {"cook_female", "cook@2024", "cook", "female", "Female Hall Cook", nullptr},
        {"serve_male", "serve@2024", "distributor", "male", "Male Hall Distributor", nullptr},
        {"serve_female", "serve@2024", "distributor", "female", "Female Hall Distributor", nullptr},
};
}  // namespace

std::vector<std::string> default_password_accounts() {
    std::vector<std::string> out;
    for (auto& s : kUsers) {
        auto u = user_by_username(s.username);
        if (u && u->is_active && security::check_password(u->password_hash, s.password)) out.emplace_back(s.username);
    }
    return out;
}

void seed_defaults() {
    db::Transaction tx;
    if (db::scalar_int("SELECT COUNT(*) FROM users") == 0) {
        for (auto& s : kUsers) {
            User u;
            u.username = s.username;
            u.role = s.role;
            if (s.hall) u.hall = s.hall;
            u.full_name = s.name;
            if (s.email) u.email = s.email;
            u.set_password(s.password);
            insert(u);
        }
    }
    for (auto& h : consts::hall_keys())
        for (auto& [slot, label] : consts::kCameraSlotLabels)
            if (!camera_config(h, slot)) {
                CameraConfig c;
                c.hall = h;
                c.slot = slot;
                c.url = "";
                c.label = label;
                insert(c);
            }
    tx.commit();
}

}  // namespace models
