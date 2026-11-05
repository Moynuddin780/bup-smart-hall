// Small JSON endpoints shared across pages (old routes/api.py).
#include <cmath>

#include "core/strings.hpp"
#include "db/sqlite.hpp"
#include "routes/routes.hpp"
#include "services/camera.hpp"
#include "services/constants.hpp"
#include "services/face.hpp"
#include "services/meals.hpp"

namespace routes {

using namespace app;

void register_api(App& a) {
    // Liveness / readiness for Docker, systemd and load balancers — no login, no session. 200 while the
    // database answers; the face engine and cameras are reported but never fail the probe (a camera
    // outage must not make the orchestrator restart the whole server).
    a.route("api.health", "/healthz", GET, nullptr, [](Ctx&) {
        bool db_ok = true;
        std::string db_error;
        try {
            db::scalar_int("SELECT 1");
        } catch (const std::exception& e) {
            db_ok = false;
            db_error = e.what();
        }
        auto e = face::engine_status();
        json engine = {{"available", e.available}, {"loaded", e.loaded}, {"backend", e.backend}, {"device", e.gpu}};
        if (e.loaded)
            if (auto eng = face::engine()) {   // cumulative inference counters (NPU submit → result wall time)
                auto st = eng->stats();
                engine["detections"] = st.det_calls;
                engine["detect_ms_avg"] = st.det_calls ? std::round(st.det_ms / st.det_calls * 10) / 10 : 0.0;
                engine["embeddings"] = st.rec_faces;
                engine["embed_batch_ms_avg"] = st.rec_calls ? std::round(st.rec_ms / st.rec_calls * 10) / 10 : 0.0;
            }
        json cams = json::object();
        for (auto& [k, s] : camera::sessions()) cams[k] = s->state();
        json j = {{"status", db_ok ? "ok" : "error"},
                  {"version", SMARTHALL_VERSION},
                  {"database", db_ok ? json("ok") : json(db_error)},
                  {"face_engine", engine},
                  {"cameras", cams}};
        return Response::json(j, db_ok ? 200 : 503);
    });

    a.route("api.clock", "/api/clock", GET, login_required(), [](Ctx&) {
        auto cur = meals::current_meal();
        auto [nxt, at] = meals::next_meal();
        auto first = meals::first_editable_date();
        json j = {{"current_meal", cur ? json(*cur) : json(nullptr)},
                  {"current_label", cur ? json(consts::meal(*cur)->label) : json(nullptr)},
                  {"next_meal", nxt ? json(*nxt) : json(nullptr)},
                  {"next_at", at ? json(at->iso()) : json(nullptr)},
                  {"next_cutoff", meals::cutoff_for(first).iso()}};
        return Response::json(j);
    });

    a.route("api.search_students", "/api/students/search", GET, roles_required(kReaders), [](Ctx& c) {
        std::string q = core::trim(c.req.args.get("q"));
        std::string hall = c.req.args.get("hall");
        auto readable = c.me().readable_halls();
        std::vector<std::string> halls = contains(readable, hall) ? std::vector<std::string>{hall} : readable;
        if (core::u8_len(q) < 2) return Response::json(json::array());
        std::string like = "%" + q + "%";
        auto p = str_params(halls);
        for (int i = 0; i < 3; ++i) p.emplace_back(like);
        auto rows = db::all<models::StudentProfile>(
            "SELECT s.* FROM student_profiles s JOIN users u ON s.user_id = u.id WHERE s.hall IN " + in_list(halls.size()) +
                " AND u.is_active = 1 AND (lower(u.full_name) LIKE lower(?) OR lower(s.student_id) LIKE lower(?) "
                "OR lower(s.meal_id) LIKE lower(?)) ORDER BY s.id LIMIT 20",
            p, models::StudentProfile::from_row);
        json out = json::array();
        for (auto& s : rows) {
            auto u = models::user_by_id(s.user_id);
            out.push_back({{"student_id", s.student_id}, {"name", u ? u->full_name : ""}, {"room_no", s.room_no.value_or("")},
                           {"meal_id", s.meal_id}});
        }
        return Response::json(out);
    });

    a.route("api.override_meal", "/api/students/<int:pid>/meals", POST, roles_required(kWriters), [](Ctx& c) {
        auto p = models::profile_by_id(view_int(c, "pid"));
        if (!p || !c.me().can_write_hall(p->hall)) return Response::json({{"ok", false}, {"msg", "Not allowed."}}, 403);
        json data = c.req.get_json().value_or(json::object());
        if (!data.is_object()) data = json::object();
        std::string date_s = data.contains("date") && data["date"].is_string() ? data["date"].get<std::string>() : "";
        auto d = core::Date::parse(date_s);
        if (!d) return Response::json({{"ok", false}, {"msg", "Invalid date."}}, 400);
        std::string meal = data.contains("meal") && data["meal"].is_string() ? data["meal"].get<std::string>() : "";
        bool value = data.contains("value") && (data["value"].is_boolean() ? data["value"].get<bool>()
                                                : data["value"].is_number() ? data["value"].get<double>() != 0
                                                : data["value"].is_string() ? !data["value"].get<std::string>().empty()
                                                                            : false);
        auto [ok, msg] = meals::set_pref(p->user_id, *d, meal, value, c.me().id, false);
        return Response::json({{"ok", ok}, {"msg", msg}}, ok ? 200 : 400);
    });
}

}  // namespace routes
