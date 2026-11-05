// Student management: admins write their own hall, provost/registrar read (old routes/students.py).
#include "core/strings.hpp"
#include "routes/routes.hpp"
#include "services/attachments.hpp"
#include "services/billing.hpp"
#include "services/constants.hpp"
#include "services/face.hpp"
#include "services/meals.hpp"
#include "services/movement.hpp"
#include "services/students.hpp"

namespace routes {

using namespace app;
using models::StudentProfile;

namespace {
StudentProfile get_profile(Ctx& c, int64_t pid) {
    auto p = models::profile_by_id(pid);
    if (!p) c.abort(404);
    require_hall_read(c, p->hall);
    return *p;
}

Vars form_ctx(const Value& s, const Value& form) {
    return ctx({{"s", s}, {"form", form}, {"faculties", consts::string_list(consts::kFaculties)},
                {"blood_groups", consts::string_list(consts::kBloodGroups)}});
}
}  // namespace

void register_students(App& a) {
    a.route("students.index", "/students/", GET, roles_required(kReaders), [](Ctx& c) {
        auto [halls, hall_filter] = hall_arg(c);
        std::string q = core::trim(c.req.args.get("q"));
        std::string status = c.req.args.get("status");
        std::string sql = "SELECT s.* FROM student_profiles s JOIN users u ON s.user_id = u.id WHERE s.hall IN " + in_list(halls.size());
        auto p = str_params(halls);
        if (!q.empty()) {
            std::string like = "%" + q + "%";
            sql += " AND (lower(u.full_name) LIKE lower(?) OR lower(s.student_id) LIKE lower(?) OR lower(s.meal_id) LIKE lower(?)"
                   " OR lower(s.department) LIKE lower(?) OR s.room_no = ?)";
            for (int i = 0; i < 4; ++i) p.emplace_back(like);
            p.emplace_back(q);
        }
        if (status == "active") sql += " AND u.is_active = 1";
        else if (status == "inactive") sql += " AND u.is_active = 0";
        else if (status == "nophotos") sql += " AND (s.face_count = 0 OR s.face_count IS NULL)";
        sql += " ORDER BY s.hall, u.full_name";
        auto rows = db::all<StudentProfile>(sql, p, StudentProfile::from_row);
        std::vector<int64_t> inside;
        for (auto& h : halls)
            for (auto& [uid, l] : movement::last_direction_map(h))
                if (l.direction == "in") inside.push_back(uid);
        return c.render("students/index.html", ctx({{"students", obj::list(rows, obj::profile)}, {"q", Value(q)},
                                                    {"hall_filter", Value(hall_filter)}, {"status", Value(status)},
                                                    {"inside", int_list(inside)}}));
    });

    a.route("students.add", "/students/add", GET_POST, roles_required(kWriters), [](Ctx& c) {
        if (c.req.method == "POST") {
            std::string hall = c.me().role == "superadmin" ? c.req.form.get("hall") : c.me().hall_or_empty();
            require_hall_write(c, hall);
            auto [profile, err] = students::create_student(c.req.form, hall, c.me());
            if (!err.empty()) {
                c.flash(err, "danger");
                return c.render("students/form.html", form_ctx(Value::none(), form_dict(c.req)));
            }
            int saved = students::save_face_photos(*profile, c.req.file_list("photos"));
            models::update(*profile);
            if (saved) face::warm_student_async(students::face_dir(*profile));
            std::string name = models::user_by_id(profile->user_id)->full_name;
            c.flash("Student " + name + " added — Meal ID " + profile->meal_id + ". Login: " + profile->student_id +
                        " / initial password " + (c.req.form.get("password").empty() ? profile->student_id : "(as set)") + ".",
                    "success");
            return c.redirect_to("students.photos", {{"pid", std::to_string(profile->id)}});
        }
        auto suggested = std::make_shared<view::Dict>();
        for (auto& h : c.me().writable_halls()) suggested->set(h, Value(students::next_meal_id(h)));
        auto v = form_ctx(Value::none(), view::Dict::make());
        v->set("suggested", Value(suggested));
        return c.render("students/form.html", v);
    });

    a.route("students.detail", "/students/<int:pid>", GET, roles_required(kReaders), [](Ctx& c) {
        auto p = get_profile(c, view_int(c, "pid"));
        auto logs = db::all<models::MovementLog>("SELECT * FROM movement_logs WHERE user_id = ? ORDER BY timestamp DESC LIMIT 200",
                                                 {p.user_id}, models::MovementLog::from_row);
        auto records = db::all<models::MealRecord>("SELECT * FROM meal_records WHERE user_id = ? ORDER BY date DESC, served_at DESC LIMIT 60",
                                                   {p.user_id}, models::MealRecord::from_row);
        auto visits = db::all<models::DiningVisit>("SELECT * FROM dining_visits WHERE user_id = ? ORDER BY date DESC, seen_at DESC LIMIT 60",
                                                   {p.user_id}, models::DiningVisit::from_row);
        auto dates = meals::planning_dates();
        auto prefs = meals::get_pref_map(p.user_id, dates);
        auto prefs_v = std::make_shared<view::Dict>();
        Value::List dates_v;
        for (auto& d : dates) {
            dates_v.emplace_back(d);
            auto m = std::make_shared<view::Dict>();
            for (auto& [k, on] : prefs[d]) m->set(k, Value(on));
            prefs_v->set(Value(d), Value(m));
        }
        auto month = core::now().date.first_of_month();
        int64_t month_records = db::scalar_int("SELECT COUNT(*) FROM meal_records WHERE user_id = ? AND date >= ?", {p.user_id, month});
        auto complaints = db::all<models::Complaint>("SELECT * FROM complaints WHERE user_id = ? ORDER BY created_at DESC LIMIT 20",
                                                     {p.user_id}, models::Complaint::from_row);
        return c.render("students/detail.html",
                        ctx({{"p", obj::profile(p)},
                             {"logs", obj::list(logs, obj::movement)},
                             {"records", obj::list(records, obj::meal_record)},
                             {"visits", obj::list(visits, obj::visit)},
                             {"dates", Value(std::move(dates_v))},
                             {"prefs", Value(prefs_v)},
                             {"month_records", Value(month_records)},
                             {"away", Value(movement::fmt_delta(movement::away_duration(p.user_id, p.hall)))},
                             {"photos", obj::strings(students::list_face_photos(p))},
                             {"can_write", Value(c.me().can_write_hall(p.hall))},
                             {"complaints", obj::list(complaints, obj::complaint)},
                             {"bill", billing::student_bill(p, billing::parse_month(c.req.args.get("month"))).value()}}));
    });

    a.route("students.edit", "/students/<int:pid>/edit", GET_POST, roles_required(kWriters), [](Ctx& c) {
        int64_t pid = view_int(c, "pid");
        auto p = get_profile(c, pid);
        require_hall_write(c, p.hall);
        if (c.req.method == "POST") {
            const auto& f = c.req.form;
            auto u = *models::user_by_id(p.user_id);
            std::string new_name = core::trim(f.get("full_name"));
            if (!new_name.empty() && new_name != u.full_name) {
                students::rename_face_folder(p, new_name);
                u.full_name = new_name;
            }
            std::string meal_id = core::upper(core::trim(f.get("meal_id")));
            if (!meal_id.empty() && meal_id != p.meal_id) {
                if (students::meal_id_taken(meal_id, p.id)) {
                    c.flash("Meal ID " + meal_id + " is already used.", "danger");
                    return c.redirect_to("students.edit", {{"pid", std::to_string(pid)}});
                }
                p.meal_id = meal_id;
            }
            auto opt = [&](const char* k) { return or_none(core::trim(f.get(k))); };
            p.room_no = opt("room_no");
            p.faculty = opt("faculty");
            p.department = opt("department");
            p.batch = opt("batch");
            p.blood_group = opt("blood_group");
            p.guardian_name = opt("guardian_name");
            p.guardian_phone = opt("guardian_phone");
            p.home_address = opt("home_address");
            u.email = opt("email");
            u.phone = opt("phone");
            u.is_active = f.get("active") == "on";
            p.meal_enabled = f.get("meal_enabled") == "on";
            db::Transaction tx;
            models::update(u);
            models::update(p);
            tx.commit();
            face::invalidate();
            c.flash("Student updated.", "success");
            return c.redirect_to("students.detail", {{"pid", std::to_string(pid)}});
        }
        return c.render("students/form.html", form_ctx(obj::profile(p), view::Dict::make()));
    });

    a.route("students.delete", "/students/<int:pid>/delete", POST, roles_required(kWriters), [](Ctx& c) {
        auto p = get_profile(c, view_int(c, "pid"));
        require_hall_write(c, p.hall);
        auto user = *models::user_by_id(p.user_id);
        std::string name = user.full_name;
        db::Transaction tx;
        for (const char* t : {"movement_logs", "meal_records", "meal_preferences", "alerts", "notifications", "dining_visits", "payments"})
            db::exec(std::string("DELETE FROM ") + t + " WHERE user_id = ?", {user.id});
        for (auto& cm : db::all<models::Complaint>("SELECT * FROM complaints WHERE user_id = ?", {user.id}, models::Complaint::from_row)) {
            attachments::remove(cm.photo);
            db::exec("DELETE FROM complaint_updates WHERE complaint_id = ?", {cm.id});
            db::exec("DELETE FROM complaints WHERE id = ?", {cm.id});
        }
        students::delete_face_folder(p);
        students::remove_avatar(user);
        db::exec("DELETE FROM student_profiles WHERE id = ?", {p.id});
        db::exec("DELETE FROM users WHERE id = ?", {user.id});
        tx.commit();
        face::invalidate();
        c.flash("Student " + name + " and all their records were deleted.", "success");
        return c.redirect_to("students.index");
    });

    a.route("students.reset_password", "/students/<int:pid>/reset-password", POST, roles_required(kWriters), [](Ctx& c) {
        int64_t pid = view_int(c, "pid");
        auto p = get_profile(c, pid);
        require_hall_write(c, p.hall);
        auto u = *models::user_by_id(p.user_id);
        u.set_password(p.student_id);
        u.must_change_password = true;
        models::update(u);
        c.flash("Password reset. " + u.full_name + " can sign in with " + p.student_id + " / " + p.student_id + ".", "info");
        return c.redirect_to("students.detail", {{"pid", std::to_string(pid)}});
    });

    a.route("students.photos", "/students/<int:pid>/photos", GET_POST, roles_required(kWriters), [](Ctx& c) {
        int64_t pid = view_int(c, "pid");
        auto p = get_profile(c, pid);
        require_hall_write(c, p.hall);
        if (c.req.method == "POST") {
            int n = students::save_face_photos(p, c.req.file_list("photos"));
            models::update(p);
            if (n) face::warm_student_async(students::face_dir(p));
            if (n) c.flash(std::to_string(n) + " photo(s) uploaded.", "success");
            else c.flash("No valid images were selected.", "warning");
            return c.redirect_to("students.photos", {{"pid", std::to_string(pid)}});
        }
        return c.render("students/photos.html", ctx({{"p", obj::profile(p)}, {"photos", obj::strings(students::list_face_photos(p))}}));
    });

    a.route("students.delete_photo", "/students/<int:pid>/photos/<path:filename>/delete", POST, roles_required(kWriters), [](Ctx& c) {
        int64_t pid = view_int(c, "pid");
        auto p = get_profile(c, pid);
        require_hall_write(c, p.hall);
        students::delete_face_photo(p, c.req.view_args["filename"]);
        models::update(p);
        face::warm_student_async(students::face_dir(p));
        c.flash("Photo deleted.", "success");
        return c.redirect_to("students.photos", {{"pid", std::to_string(pid)}});
    });

    a.route("students.cards", "/students/cards", GET, roles_required(kWriters), [](Ctx& c) {
        auto [all, _] = hall_arg(c);
        std::vector<std::string> halls;
        for (auto& h : all)
            if (c.me().can_write_hall(h)) halls.push_back(h);
        std::vector<int64_t> ids;
        for (auto& v : c.req.args.getlist("id"))
            if (core::is_digits(core::trim(v))) ids.push_back(std::stoll(core::trim(v)));
        std::string sql = "SELECT s.* FROM student_profiles s JOIN users u ON s.user_id = u.id WHERE s.hall IN " + in_list(halls.size()) +
                          " AND u.is_active = 1";
        auto p = str_params(halls);
        if (!ids.empty()) {
            sql += " AND s.id IN " + in_list(ids.size());
            for (auto i : ids) p.emplace_back(i);
        }
        sql += " ORDER BY s.meal_id";
        return c.render("students/cards.html", ctx({{"students", obj::list(db::all<StudentProfile>(sql, p, StudentProfile::from_row), obj::profile)}}));
    });
}

}  // namespace routes
