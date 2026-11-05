// Gate entry/exit (HallGuard): live cameras, manual log, who's inside, logs, alerts (old routes/gate.py).
#include "core/strings.hpp"
#include "routes/routes.hpp"
#include "services/camera.hpp"
#include "services/constants.hpp"
#include "services/movement.hpp"
#include "services/pipelines.hpp"

namespace routes {

using namespace app;

namespace {
void check(Ctx& c, const std::string& hall, const std::string& direction) {
    if (!consts::is_hall(hall) || (direction != "in" && direction != "out")) c.abort(404);
    require_hall_write(c, hall);
}

struct LogQuery {
    std::string sql;   // FROM … WHERE … (no ORDER BY)
    db::Params params;
    Value f;
};

LogQuery filtered_logs(Ctx& c) {
    auto [halls, hall_filter] = hall_arg(c);
    LogQuery q;
    q.sql = " FROM movement_logs m JOIN users u ON m.user_id = u.id WHERE m.hall IN " + in_list(halls.size());
    q.params = str_params(halls);
    std::string date = c.req.args.get("date"), direction = c.req.args.get("direction"),
                search = core::trim(c.req.args.get("search")), method = c.req.args.get("method");
    if (!date.empty())
        if (auto d = core::Date::parse(date)) {
            q.sql += " AND m.timestamp >= ? AND m.timestamp <= ?";
            q.params.emplace_back(core::DateTime::combine(*d, core::Time{}));
            q.params.emplace_back(core::DateTime::combine(*d, core::Time{23, 59, 59, 999999}));
        }
    if (direction == "in" || direction == "out") {
        q.sql += " AND m.direction = ?";
        q.params.emplace_back(direction);
    }
    if (method == "face" || method == "manual") {
        q.sql += " AND m.method = ?";
        q.params.emplace_back(method);
    }
    if (!search.empty()) {
        std::string like = "%" + search + "%";
        q.sql += " AND (lower(u.full_name) LIKE lower(?) OR lower(u.username) LIKE lower(?))";
        q.params.emplace_back(like);
        q.params.emplace_back(like);
    }
    q.f = view::Dict::make({{"hall", hall_filter}, {"date", date}, {"direction", direction}, {"search", search}, {"method", method}});
    return q;
}

std::string back_or(Ctx& c, const std::string& endpoint) {
    std::string ref = c.req.referrer();
    return ref.empty() ? c.url_for(endpoint) : ref;
}
}  // namespace

void register_gate(App& a) {
    a.route("gate.console", "/gate/<hall>", GET, roles_required(kWriters), [](Ctx& c) {
        std::string hall = c.req.view_args["hall"];
        if (!consts::is_hall(hall)) c.abort(404);
        require_hall_write(c, hall);
        auto in = models::camera_config(hall, "gate_in"), out = models::camera_config(hall, "gate_out");
        return c.render("gate/console.html", ctx({{"hall", Value(hall)},
                                                 {"engine", engine_value()},
                                                 {"cam_in", Value(camera::mask_url(in && in->url ? *in->url : ""))},
                                                 {"cam_out", Value(camera::mask_url(out && out->url ? *out->url : ""))}}));
    });

    a.route("gate.start", "/gate/<hall>/start/<direction>", POST, roles_required(kWriters), [](Ctx& c) {
        std::string hall = c.req.view_args["hall"], direction = c.req.view_args["direction"];
        check(c, hall, direction);
        auto [_, created] = pipelines::start_slot(hall, "gate_" + direction, c.me().username);
        return Response::json({{"status", created ? "started" : "already_running"}});
    });

    a.route("gate.stop", "/gate/<hall>/stop/<direction>", POST, roles_required(kWriters), [](Ctx& c) {
        std::string hall = c.req.view_args["hall"], direction = c.req.view_args["direction"];
        check(c, hall, direction);
        auto [s, was_auto] = pipelines::stop_slot(hall, "gate_" + direction);
        return Response::json({{"status", s ? "stopped" : "not_running"}, {"saved", s ? s->saved() : 0}, {"auto_disabled", was_auto}});
    });

    a.route("gate.feed", "/gate/<hall>/feed/<direction>", GET, roles_required(kWriters), [](Ctx& c) {
        std::string hall = c.req.view_args["hall"], direction = c.req.view_args["direction"];
        check(c, hall, direction);
        Response r;
        r.stream = camera::mjpeg(pipelines::key_for(hall, "gate_" + direction));
        r.content_type = "multipart/x-mixed-replace; boundary=frame";
        r.headers = {{"Cache-Control", "no-store"}, {"X-Accel-Buffering", "no"}};
        return r;
    });

    a.route("gate.detections", "/gate/<hall>/detections/<direction>", GET, roles_required(kWriters), [](Ctx& c) {
        std::string hall = c.req.view_args["hall"], direction = c.req.view_args["direction"];
        check(c, hall, direction);
        return Response::json(pipelines::status(hall, "gate_" + direction));
    });

    a.route("gate.manual", "/gate/<hall>/manual", POST, roles_required(kWriters), [](Ctx& c) {
        std::string hall = c.req.view_args["hall"];
        require_hall_write(c, hall);
        json data = c.req.get_json().value_or(json::object());
        if (!data.is_object()) data = json::object();
        std::string sid = core::trim(data.contains("student_id") && data["student_id"].is_string() ? data["student_id"].get<std::string>() : "");
        std::string direction = data.contains("direction") && data["direction"].is_string() ? data["direction"].get<std::string>() : "in";
        if (direction != "in" && direction != "out") return Response::json({{"status", "error"}, {"msg", "Invalid direction."}});
        auto p = db::one<models::StudentProfile>("SELECT * FROM student_profiles WHERE student_id = ? AND hall = ?", {sid, hall},
                                                 models::StudentProfile::from_row);
        if (!p) return Response::json({{"status", "error"}, {"msg", "Student not found in this hall."}});
        auto u = *models::user_by_id(p->user_id);
        movement::add_log(u, hall, direction, std::nullopt, 1.0, "manual", c.me().username);
        return Response::json({{"status", "ok"}, {"name", u.full_name}});
    });

    a.route("gate.inside", "/gate/inside", GET, roles_required(kReaders), [](Ctx& c) {
        auto [halls, hall_filter] = hall_arg(c);
        std::vector<std::pair<std::string, models::MovementLog>> rows;
        for (auto& h : halls)
            for (auto& l : movement::inside_list(h)) {
                auto u = obj::cached_user(l.user_id);
                rows.emplace_back(u ? u->full_name : "", l);
            }
        std::stable_sort(rows.begin(), rows.end(), [](auto& x, auto& y) { return x.first < y.first; });
        Value::List out;
        for (auto& [_, l] : rows) out.push_back(obj::movement(l));
        return c.render("gate/inside.html", ctx({{"rows", Value(std::move(out))}, {"hall_filter", Value(hall_filter)}}));
    });

    a.route("gate.logs", "/gate/logs", GET, roles_required(kReaders), [](Ctx& c) {
        auto q = filtered_logs(c);
        int64_t page = std::max<int64_t>(1, page_arg(c));
        int64_t total = db::scalar_int("SELECT COUNT(*)" + q.sql, q.params);
        auto p = q.params;
        p.emplace_back(int64_t{50});
        p.emplace_back((page - 1) * 50);
        auto rows = db::all<models::MovementLog>("SELECT m.*" + q.sql + " ORDER BY m.timestamp DESC LIMIT ? OFFSET ?", p,
                                                 models::MovementLog::from_row);
        Value::List items;
        for (auto& l : rows) items.push_back(obj::movement(l));
        return c.render("gate/logs.html", ctx({{"pg", obj::pagination(std::move(items), total, page, 50)}, {"f", q.f}}));
    });

    a.route("gate.export", "/gate/logs/export", GET, roles_required(kReaders), [](Ctx& c) {
        auto q = filtered_logs(c);
        std::string out = csv_row({"Student ID", "Name", "Hall", "Direction", "Date", "Time", "Method", "Confidence", "Logged By"});
        for (auto& l : db::all<models::MovementLog>("SELECT m.*" + q.sql + " ORDER BY m.timestamp DESC", q.params, models::MovementLog::from_row)) {
            auto u = obj::cached_user(l.user_id);
            auto h = consts::hall(l.hall);
            bool manual = l.method && *l.method == "manual";
            out += csv_row({u ? u->username : "", u ? u->full_name : "", h ? h->name : l.hall, l.direction == "in" ? "ENTRY" : "EXIT",
                            l.timestamp.date.iso(), core::strftime(l.timestamp, "%H:%M:%S"), manual ? "Manual" : "Face ID",
                            manual ? "" : core::fixed(l.confidence.value_or(0) * 100, 0) + "%", l.logged_by.value_or("")});
        }
        return csv_response(out, "movement_log_" + core::strftime(core::now(), "%Y%m%d_%H%M%S") + ".csv");
    });

    a.route("gate.delete_log", "/gate/logs/<int:log_id>/delete", POST, roles_required(kWriters), [](Ctx& c) {
        auto log = db::one<models::MovementLog>("SELECT * FROM movement_logs WHERE id = ?", {view_int(c, "log_id")},
                                                models::MovementLog::from_row);
        if (!log) c.abort(404);
        require_hall_write(c, log->hall);
        db::exec("DELETE FROM movement_logs WHERE id = ?", {log->id});
        c.flash("Log deleted.", "success");
        return c.redirect(back_or(c, "gate.logs"));
    });

    a.route("gate.alerts", "/gate/alerts", GET, roles_required(kReaders), [](Ctx& c) {
        auto [halls, hall_filter] = hall_arg(c);
        std::string show = c.req.args.get("show", "open"), kind = c.req.args.get("kind");
        std::string sql = "SELECT * FROM alerts WHERE hall IN " + in_list(halls.size());
        auto p = str_params(halls);
        if (show == "open") sql += " AND resolved = 0";
        if (kind == "gate" || kind == "dining") {
            sql += " AND kind = ?";
            p.emplace_back(kind);
        }
        sql += " ORDER BY created_at DESC LIMIT 300";
        return c.render("gate/alerts.html", ctx({{"alerts", obj::list(db::all<models::Alert>(sql, p, models::Alert::from_row), obj::alert)},
                                                {"show", Value(show)}, {"kind", Value(kind)}, {"hall_filter", Value(hall_filter)}}));
    });

    a.route("gate.resolve_alert", "/gate/alerts/<int:aid>/resolve", POST, roles_required(kWriters), [](Ctx& c) {
        auto al = db::one<models::Alert>("SELECT * FROM alerts WHERE id = ?", {view_int(c, "aid")}, models::Alert::from_row);
        if (!al) c.abort(404);
        require_hall_write(c, al->hall.value_or(""));
        db::exec("UPDATE alerts SET resolved = 1 WHERE id = ?", {al->id});
        return c.redirect(back_or(c, "gate.alerts"));
    });

    a.route("gate.resolve_all", "/gate/alerts/resolve-all", POST, roles_required(kWriters), [](Ctx& c) {
        auto halls = c.me().writable_halls();
        db::exec("UPDATE alerts SET resolved = 1 WHERE hall IN " + in_list(halls.size()) + " AND resolved = 0", str_params(halls));
        c.flash("All alerts marked as resolved.", "success");
        return c.redirect_to("gate.alerts");
    });
}

}  // namespace routes
