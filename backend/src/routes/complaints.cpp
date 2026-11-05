// Complaints: students report problems; the hall office tracks them pending → in process → solved
// (old routes/complaints.py).
#include <filesystem>

#include "core/strings.hpp"
#include "routes/routes.hpp"
#include "services/attachments.hpp"
#include "services/constants.hpp"
#include "services/notify.hpp"

namespace routes {

using namespace app;
using models::Complaint;

namespace {
Complaint get_complaint(Ctx& c, int64_t cid) {
    auto x = db::one<Complaint>("SELECT * FROM complaints WHERE id = ?", {cid}, Complaint::from_row);
    if (!x) c.abort(404);
    if (c.me().role == "student") {
        if (x->user_id != c.me().id) c.abort(403);
    } else if (!contains(kReaders, c.me().role) || !c.me().can_read_hall(x->hall)) {
        c.abort(403);
    }
    return *x;
}

bool can_reopen(const Complaint& x) {
    return x.status == "resolved" && x.resolved_at &&
           core::now() - *x.resolved_at <= core::TimeDelta::days(consts::kComplaintReopenDays);
}

void add_update(int64_t complaint_id, const models::OptStr& status, const models::OptStr& note, int64_t by) {
    models::ComplaintUpdate u;
    u.complaint_id = complaint_id;
    u.status = status;
    u.note = note;
    u.by_id = by;
    models::insert(u);
}

struct Filtered {
    std::vector<std::string> halls;
    std::string hall_filter;
    std::vector<Complaint> rows;
    std::string status, category, q;
};

Filtered filtered(Ctx& c) {
    Filtered f;
    auto ha = hall_arg(c);
    f.halls = ha.halls;
    f.hall_filter = ha.filter;
    std::string sql = "SELECT c.* FROM complaints c JOIN users u ON c.user_id = u.id LEFT JOIN student_profiles s ON s.user_id = u.id"
                      " WHERE c.hall IN " + in_list(f.halls.size());
    auto p = str_params(f.halls);
    f.status = c.req.args.get("status", "open");
    if (f.status == "open") sql += " AND c.status IN ('pending', 'in_progress')";
    else if (consts::is_complaint_status(f.status)) {
        sql += " AND c.status = ?";
        p.emplace_back(f.status);
    }
    f.category = c.req.args.get("category");
    if (consts::is_complaint_category(f.category)) {
        sql += " AND c.category = ?";
        p.emplace_back(f.category);
    }
    f.q = core::trim(c.req.args.get("q"));
    if (!f.q.empty()) {
        std::string like = "%" + f.q + "%";
        sql += " AND (lower(c.subject) LIKE lower(?) OR lower(c.description) LIKE lower(?) OR lower(u.full_name) LIKE lower(?)"
               " OR lower(s.student_id) LIKE lower(?) OR lower(c.location) LIKE lower(?))";
        for (int i = 0; i < 5; ++i) p.emplace_back(like);
    }
    sql += " ORDER BY c.created_at DESC";
    f.rows = db::all<Complaint>(sql, p, Complaint::from_row);
    if (f.status == "open" || f.status == "pending" || f.status == "in_progress") {
        auto rank = [](const std::string& pr) { return pr == "urgent" ? 0 : pr == "high" ? 1 : pr == "normal" ? 2 : 3; };
        std::stable_sort(f.rows.begin(), f.rows.end(), [&](const Complaint& a, const Complaint& b) {
            if (rank(a.priority) != rank(b.priority)) return rank(a.priority) < rank(b.priority);   // most urgent, oldest first
            return a.created_at.value_or(core::DateTime{}) < b.created_at.value_or(core::DateTime{});
        });
    }
    return f;
}
}  // namespace

void register_complaints(App& a) {
    a.route("complaints.mine", "/complaints/mine", GET_POST, roles_required({"student"}), [](Ctx& c) {
        auto p = models::profile_by_user(c.me().id);
        if (!p) c.abort(404);
        if (c.req.method == "POST") {
            std::string subject = core::u8_take(core::trim(c.req.form.get("subject")), 150);
            std::string description = core::trim(c.req.form.get("description"));
            std::string category = c.req.form.get("category", "other");
            if (subject.empty() || description.empty() || !consts::is_complaint_category(category)) {
                c.flash("Choose a category and write a subject and the details.", "warning");
                return c.redirect_to("complaints.mine");
            }
            Complaint x;
            x.user_id = c.me().id;
            x.hall = p->hall;
            x.category = category;
            x.subject = subject;
            x.description = core::u8_take(description, 4000);
            std::string loc = core::u8_take(core::trim(c.req.form.get("location")), 80);
            if (!loc.empty()) x.location = loc;
            else if (p->room_no && !p->room_no->empty()) x.location = "Room " + *p->room_no;
            x.priority = c.req.form.get("urgent").empty() ? "normal" : "urgent";
            db::Transaction tx;
            models::insert(x);
            const auto* photo = c.req.file("photo");
            if (photo && !photo->filename.empty()) {
                x.photo = attachments::save(photo, "cmp" + std::to_string(x.id));
                if (!x.photo) c.flash("The photo was skipped — please attach a JPG/PNG image.", "warning");
                else db::exec("UPDATE complaints SET photo = ? WHERE id = ?", {x.photo, x.id});
            }
            add_update(x.id, std::string("pending"), std::string("Complaint submitted."), c.me().id);
            tx.commit();
            c.flash("Complaint " + x.ticket() + " submitted. You will get a notification when the hall office updates it.", "success");
            return c.redirect_to("complaints.detail", {{"cid", std::to_string(x.id)}});
        }
        auto rows = db::all<Complaint>("SELECT * FROM complaints WHERE user_id = ? ORDER BY created_at DESC", {c.me().id}, Complaint::from_row);
        return c.render("complaints/mine.html", ctx({{"rows", obj::list(rows, obj::complaint)}, {"p", obj::profile(*p)},
                                                    {"categories", consts::complaint_categories_value()}}));
    });

    a.route("complaints.reopen", "/complaints/<int:cid>/reopen", POST, roles_required({"student"}), [](Ctx& c) {
        int64_t cid = view_int(c, "cid");
        auto x = get_complaint(c, cid);
        if (!can_reopen(x)) {
            c.flash("This complaint can no longer be reopened — please submit a new one.", "warning");
            return c.redirect_to("complaints.detail", {{"cid", std::to_string(cid)}});
        }
        std::string note = core::u8_take(core::trim(c.req.form.get("note")), 1000);
        if (note.empty()) note = "The problem is not solved yet.";
        x.status = "pending";
        x.resolved_at.reset();
        x.updated_at = core::now();
        db::Transaction tx;
        models::update(x);
        add_update(x.id, std::string("pending"), "Reopened by student: " + note, c.me().id);
        tx.commit();
        c.flash(x.ticket() + " reopened. The hall office will look at it again.", "info");
        return c.redirect_to("complaints.detail", {{"cid", std::to_string(cid)}});
    });

    a.route("complaints.index", "/complaints/", GET, roles_required(kReaders), [](Ctx& c) {
        auto f = filtered(c);
        std::vector<std::string> count_halls = f.hall_filter.empty() ? f.halls : std::vector<std::string>{f.hall_filter};
        auto counts = std::make_shared<view::Dict>();
        db::each("SELECT status, COUNT(id) FROM complaints WHERE hall IN " + in_list(count_halls.size()) + " GROUP BY status",
                 str_params(count_halls), [&](const db::Row& r) { counts->set(r.s(0), Value(r.i(1))); });
        auto fv = view::Dict::make({{"status", f.status}, {"category", f.category}, {"q", f.q}});
        return c.render("complaints/index.html",
                        ctx({{"rows", obj::list(f.rows, obj::complaint)},
                             {"f", fv},
                             {"hall_filter", Value(f.hall_filter)},
                             {"counts", Value(counts)},
                             {"overdue_before", Value(core::now() - core::TimeDelta::days(consts::kComplaintOverdueDays))},
                             {"categories", consts::complaint_categories_value()}}));
    });

    a.route("complaints.export", "/complaints/export", GET, roles_required(kReaders), [](Ctx& c) {
        auto f = filtered(c);
        std::string out = "\xEF\xBB\xBF";   // Excel opens UTF-8 correctly
        out += csv_row({"Ticket", "Submitted", "Hall", "Student ID", "Student", "Room", "Category", "Subject", "Details", "Location", "Priority",
                        "Status", "Hall office reply", "Handled by", "Solved at"});
        for (auto& x : f.rows) {
            auto u = obj::cached_user(x.user_id);
            auto sp = obj::cached_profile_of(x.user_id);
            std::string handler;
            if (x.handled_by)
                if (auto h = obj::cached_user(*x.handled_by)) handler = h->full_name;
            out += csv_row({x.ticket(), x.created_at ? core::strftime(*x.created_at, "%Y-%m-%d %H:%M") : "", x.hall,
                            sp ? sp->student_id : "", u ? u->full_name : "", sp ? sp->room_no.value_or("") : "",
                            consts::complaint_category_label(x.category), x.subject, x.description, x.location.value_or(""),
                            consts::complaint_priority_label(x.priority), consts::complaint_status_label(x.status), x.admin_note.value_or(""),
                            handler, x.resolved_at ? core::strftime(*x.resolved_at, "%Y-%m-%d %H:%M") : ""});
        }
        return csv_response(out, "complaints_" + (f.hall_filter.empty() ? std::string("all") : f.hall_filter) + "_" +
                                     core::strftime(core::now(), "%Y%m%d") + ".csv");
    });

    a.route("complaints.detail", "/complaints/<int:cid>", GET, login_required(), [](Ctx& c) {
        auto x = get_complaint(c, view_int(c, "cid"));
        return c.render("complaints/detail.html", ctx({{"c", obj::complaint(x)},
                                                      {"statuses", consts::complaint_status_value()},
                                                      {"priorities", consts::complaint_priority_value()},
                                                      {"categories", consts::complaint_categories_value()},
                                                      {"can_write", Value(c.me().can_write_hall(x.hall))},
                                                      {"can_reopen", Value(c.me().id == x.user_id && can_reopen(x))}}));
    });

    a.route("complaints.update", "/complaints/<int:cid>/update", POST, roles_required(kWriters), [](Ctx& c) {
        int64_t cid = view_int(c, "cid");
        auto x = get_complaint(c, cid);
        if (!c.me().can_write_hall(x.hall)) c.abort(403);
        std::string back = safe_next(c, c.url_for("complaints.detail", {{"cid", std::to_string(cid)}}));
        std::string status = c.req.form.get("status", x.status);
        std::string note = core::u8_take(core::trim(c.req.form.get("note")), 2000);
        std::string priority = c.req.form.get("priority", x.priority);
        if (!consts::is_complaint_status(status) || !consts::is_complaint_priority(priority)) c.abort(400);
        bool changed = status != x.status;
        if (!changed && note.empty() && priority == x.priority) {
            c.flash("Nothing to update.", "info");
            return c.redirect(back);
        }
        x.priority = priority;
        x.updated_at = core::now();
        x.handled_by = c.me().id;
        if (!note.empty()) x.admin_note = note;
        if (changed) {
            x.status = status;
            if (status == "resolved") x.resolved_at = core::now();
            else x.resolved_at.reset();
        }
        db::Transaction tx;
        models::update(x);
        add_update(x.id, changed ? models::OptStr(status) : std::nullopt, or_none(note), c.me().id);
        std::string label = consts::complaint_status_label(x.status);
        if (changed || !note.empty()) {
            std::string title;
            if (changed) {
                if (status == "resolved") title = "✅ Solved: " + x.subject;
                else if (status == "in_progress") title = "In process: " + x.subject;
                else if (status == "rejected") title = "Closed: " + x.subject;
                else title = "Update on " + x.ticket();
            } else {
                title = "Reply on " + x.ticket() + ": " + x.subject;
            }
            std::string msg = changed ? "Your complaint " + x.ticket() + " is now \"" + label + "\"."
                                      : "The hall office replied on " + x.ticket() + ".";
            if (!note.empty()) msg += "\n\n" + note;
            if (x.status == "resolved")
                msg += "\n\nIf the problem is still there, you can reopen it within " + std::to_string(consts::kComplaintReopenDays) + " days.";
            notify::send({x.user_id}, title, msg, x.status == "resolved" ? "success" : "info",
                         c.url_for("complaints.detail", {{"cid", std::to_string(x.id)}}), c.me().id);
        }
        tx.commit();
        if (changed || !note.empty()) c.flash(x.ticket() + " updated — " + label + ". The student was notified.", "success");
        else c.flash(x.ticket() + " updated.", "success");
        return c.redirect(back);
    });

    a.route("complaints.photo", "/complaints/<int:cid>/photo", GET, login_required(), [](Ctx& c) {
        auto x = get_complaint(c, view_int(c, "cid"));
        if (!x.photo) c.abort(404);
        std::string path = attachments::path_of(*x.photo);
        std::error_code ec;
        if (!std::filesystem::is_regular_file(path, ec)) c.abort(404);
        return Response::file(path, "", false, 300);
    });
}

}  // namespace routes
