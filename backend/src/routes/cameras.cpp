// Camera configuration (gate + dining) and the dining-hall face-recognition monitor (old routes/cameras.py).
#include <algorithm>

#include "core/config.hpp"
#include "core/strings.hpp"
#include "routes/routes.hpp"
#include "services/camera.hpp"
#include "services/constants.hpp"
#include "services/meals.hpp"
#include "services/pipelines.hpp"
#include "services/streams.hpp"

namespace routes {

using namespace app;

namespace {
const std::vector<std::string> kDiningSlots{"dining_1", "dining_2", "dining_3", "dining_4"};

void check(Ctx& c, const std::string& hall, const std::string* slot = nullptr) {
    if (!consts::is_hall(hall) || (slot && !contains(kDiningSlots, *slot))) c.abort(404);
    require_hall_write(c, hall);
}

std::vector<models::CameraConfig> configs(const std::string& hall) {
    return db::all<models::CameraConfig>("SELECT * FROM camera_configs WHERE hall = ? ORDER BY id", {hall}, models::CameraConfig::from_row);
}

Response stream(const std::string& key) {
    Response r;
    r.stream = camera::mjpeg(key);
    r.content_type = "multipart/x-mixed-replace; boundary=frame";
    r.headers = {{"Cache-Control", "no-store"}, {"X-Accel-Buffering", "no"}};
    return r;
}

const std::vector<std::string> kDiningRoles = kWriters;   // hall admins only — cooks have no camera access

std::string text(const json& j, const char* key) {
    if (!j.is_object() || !j.contains(key) || j[key].is_null()) return "";
    return core::trim(j[key].is_string() ? j[key].get<std::string>() : j[key].dump());
}

// what a stream sends (learned from Test or a running camera) and the resolutions offered for it
json stream_json(const std::string& url) {
    auto s = pipelines::known_stream(url);
    if (!s || s->width <= 0 || s->height <= 0) return nullptr;
    json res = json::array();
    for (auto& c : streams::choices(s->width, s->height)) res.push_back({{"value", streams::format(c.w, c.h)}, {"label", c.label}});
    return {{"size", streams::format(s->width, s->height)}, {"codec", s->codec}, {"resolutions", res}};
}

// main / sub URLs of a camera and what is known about each stream
json streams_json(const std::string& url, const std::string& typed_sub) {
    auto v = streams::urls(url);
    std::string sub = typed_sub.empty() ? v.sub : typed_sub;
    return {{"main_url", v.main}, {"sub_auto", v.sub}, {"main", stream_json(v.main)}, {"sub", sub.empty() ? json(nullptr) : stream_json(sub)}};
}

const char* kNoSubUrl = "the sub-stream URL could not be worked out from this camera's URL — type it in the Sub-stream URL box.";
}  // namespace

void register_cameras(App& a) {
    a.route("cameras.config", "/cameras/", GET, roles_required(kWriters), [](Ctx& c) {
        auto d = std::make_shared<view::Dict>();
        for (auto& h : c.me().writable_halls()) d->set(h, obj::list(configs(h), obj::camera));
        return c.render("cameras/config.html", ctx({{"configs", Value(d)}, {"engine", engine_value()}, {"ffmpeg", Value(true)}}));
    });

    a.route("cameras.config_api", "/cameras/api/config", GET_POST, roles_required(kWriters), [](Ctx& c) {
        if (c.req.method == "GET") {
            json out = json::object();
            for (auto& h : c.me().writable_halls()) {
                json slots = json::object();
                for (auto& cc : configs(h)) {
                    std::string url = core::trim(cc.url.value_or("")), typed_sub = core::trim(cc.sub_url.value_or(""));
                    json j = {{"url", cc.url.value_or("")}, {"enabled", cc.enabled}, {"stream", cc.stream}, {"sub_url", typed_sub},
                              {"resolution", cc.resolution.value_or("")}, {"auto_width", pipelines::auto_width(cc.slot)}};
                    j.update(streams_json(url, typed_sub));
                    slots[cc.slot] = j;
                }
                out[h] = slots;
            }
            return Response::json(out);
        }
        json data = c.req.get_json().value_or(json::object());
        std::vector<std::pair<std::string, std::string>> changed;
        if (data.is_object()) {
            db::Transaction tx;
            for (auto it = data.begin(); it != data.end(); ++it) {
                const std::string h = it.key();
                if (!consts::is_hall(h) || !c.me().can_write_hall(h) || !it.value().is_object()) continue;
                for (auto s = it.value().begin(); s != it.value().end(); ++s) {
                    auto cc = models::camera_config(h, s.key());
                    if (!cc) continue;
                    const models::CameraConfig before = *cc;
                    json val = s.value().is_object() ? s.value() : json{{"url", s.value()}};   // older clients send just the URL
                    std::string url;
                    if (val.contains("url") && !val["url"].is_null())
                        url = core::trim(val["url"].is_string() ? val["url"].get<std::string>() : val["url"].dump());
                    if (url != cc->url.value_or("")) changed.emplace_back(h, s.key());
                    if (val.contains("enabled")) {
                        const json& e = val["enabled"];
                        cc->enabled = e.is_boolean() ? e.get<bool>() : e.is_number() ? e.get<double>() != 0
                                                                     : e.is_string() ? !e.get<std::string>().empty() : false;
                    } else if (!url.empty() && cc->url.value_or("").empty()) {
                        cc->enabled = true;   // just paste a URL → it runs
                    }
                    cc->url = url;
                    // main / sub stream and the inference resolution
                    if (val.contains("stream")) cc->stream = text(val, "stream") == "sub" ? "sub" : "main";
                    else if (url != before.url.value_or("")) cc->stream = streams::is_sub_url(url) ? "sub" : "main";   // the typed URL runs
                    if (val.contains("sub_url")) {
                        std::string typed = text(val, "sub_url");
                        cc->sub_url = typed == streams::urls(url).sub ? "" : typed;   // "" = follow the main URL
                    }
                    if (val.contains("resolution")) {
                        auto r = streams::parse_resolution(text(val, "resolution"));
                        cc->resolution = r ? streams::format(r->first, r->second) : "";
                    } else if (cc->stream != before.stream) {
                        cc->resolution = "";   // a resolution belongs to its stream
                    }
                    if (cc->stream == "sub" && !url.empty() && pipelines::sub_url(*cc).empty())
                        return Response::json({{"status", "error"},
                                               {"msg", consts::hall(h)->short_name + " · " + cc->label.value_or(cc->slot) + ": " + kNoSubUrl}},
                                              400);
                    if (url == before.url.value_or("") && (pipelines::source_url(*cc) != pipelines::source_url(before) ||
                                                           cc->resolution.value_or("") != before.resolution.value_or("")))
                        changed.emplace_back(h, s.key());
                    models::update(*cc);
                }
            }
            tx.commit();
        }
        int restarted = 0;
        for (auto& [h, slot] : changed) restarted += pipelines::restart_if_running(h, slot);   // use the new URL now
        return Response::json({{"status", "ok"}, {"restarted", restarted}});
    });

    a.route("cameras.test", "/cameras/api/test", POST, roles_required(kWriters), [](Ctx& c) {
        json data = c.req.get_json().value_or(json::object());
        std::string url = data.is_object() && data.contains("url") && data["url"].is_string() ? core::trim(data["url"].get<std::string>()) : "";
        if (url.empty()) return Response::json({{"ok", false}, {"msg", "No URL provided."}});
        // optional: {"stream": "main"|"sub", "sub_url", "resolution": "1280x720" | "", "max_width"}
        std::string stream = text(data, "stream") == "sub" ? "sub" : "main", target = url;
        if (data.contains("stream")) {
            auto v = streams::urls(url);
            std::string sub = text(data, "sub_url");
            target = stream == "sub" ? (sub.empty() ? v.sub : sub) : v.main;
            if (target.empty()) return Response::json({{"ok", false}, {"stream", stream}, {"msg", std::string("Sub stream: ") + kNoSubUrl}});
        }
        camera::OutputSize size{core::config().max_width_gate};
        if (auto r = streams::parse_resolution(text(data, "resolution"))) {
            size.width = r->first;
            size.height = r->second;
        } else if (data.contains("max_width") && data["max_width"].is_number_integer()) {
            size.max_width = std::clamp(data["max_width"].get<int>(), 160, 8192);
        }
        json r = camera::test_url(target, size);
        int w = r.value("width", 0), h = r.value("height", 0);
        if (r.value("ok", false) && w > 0 && h > 0) {
            pipelines::remember_stream(target, w, h, r.value("codec", ""));
            r.update(stream_json(target));
        }
        r["stream"] = stream;
        r["source"] = camera::mask_url(target);
        return Response::json(r);
    });

    // main / sub URLs worked out from a (possibly not yet saved) URL, and the known resolutions of each stream
    a.route("cameras.streams", "/cameras/api/streams", POST, roles_required(kWriters), [](Ctx& c) {
        json data = c.req.get_json().value_or(json::object());
        return Response::json(streams_json(text(data, "url"), text(data, "sub_url")));
    });

    a.route("cameras.status_all", "/cameras/api/status", GET, roles_required(kWriters), [](Ctx& c) {
        json out = json::object();
        for (auto& h : c.me().writable_halls())
            for (auto& cc : configs(h)) {
                json st = pipelines::status(h, cc.slot);
                json pick = json::object();
                for (const char* k : {"state", "error", "warning", "fps", "gallery", "info", "always_on", "saved", "reconnects"})
                    pick[k] = st.contains(k) ? st[k] : json(nullptr);
                out[h + ":" + cc.slot] = pick;
            }
        return Response::json(out);
    });

    // ── dining monitor ──
    a.route("cameras.dining", "/cameras/dining/<hall>", GET, roles_required(kDiningRoles), [](Ctx& c) {
        std::string hall = c.req.view_args["hall"];
        check(c, hall);
        auto cams = db::all<models::CameraConfig>(
            "SELECT * FROM camera_configs WHERE hall = ? AND slot IN ('dining_1','dining_2','dining_3','dining_4') ORDER BY slot", {hall},
            models::CameraConfig::from_row);
        auto window = meals::serviceable_meal();
        Value mask = Value::function("mask", [](const view::CallArgs& a) {
            Value u = a.get(0, "url");
            return Value(camera::mask_url(u.is_str() ? u.str() : ""));
        });
        return c.render("cameras/dining.html", ctx({{"hall", Value(hall)}, {"cams", obj::list(cams, obj::camera)}, {"mask", mask},
                                                   {"summary", meals::day_summary(hall, core::now().date).value()},
                                                   {"engine", engine_value()}, {"window", Value(window)}}));
    });

    a.route("cameras.dining_start", "/cameras/dining/<hall>/<slot>/start", POST, roles_required(kDiningRoles), [](Ctx& c) {
        std::string hall = c.req.view_args["hall"], slot = c.req.view_args["slot"];
        check(c, hall, &slot);
        auto [_, created] = pipelines::start_slot(hall, slot, c.me().username);
        return Response::json({{"status", created ? "started" : "already_running"}});
    });

    a.route("cameras.dining_stop", "/cameras/dining/<hall>/<slot>/stop", POST, roles_required(kDiningRoles), [](Ctx& c) {
        std::string hall = c.req.view_args["hall"], slot = c.req.view_args["slot"];
        check(c, hall, &slot);
        auto [s, was_auto] = pipelines::stop_slot(hall, slot);
        return Response::json({{"status", s ? "stopped" : "not_running"}, {"recognised", s ? s->saved() : 0}, {"auto_disabled", was_auto}});
    });

    a.route("cameras.dining_feed", "/cameras/dining/<hall>/<slot>/feed", GET, roles_required(kDiningRoles), [](Ctx& c) {
        std::string hall = c.req.view_args["hall"], slot = c.req.view_args["slot"];
        check(c, hall, &slot);
        return stream(pipelines::key_for(hall, slot));
    });

    a.route("cameras.dining_status", "/cameras/dining/<hall>/<slot>/status", GET, roles_required(kDiningRoles), [](Ctx& c) {
        std::string hall = c.req.view_args["hall"], slot = c.req.view_args["slot"];
        check(c, hall, &slot);
        return Response::json(pipelines::status(hall, slot));
    });

    a.route("cameras.dining_today", "/cameras/dining/<hall>/today", GET, roles_required(kDiningRoles), [](Ctx& c) {
        std::string hall = c.req.view_args["hall"];
        check(c, hall);
        auto meal = meals::serviceable_meal();
        std::string m = meal ? *meal : c.req.args.get("meal");
        if (!consts::is_meal(m)) return Response::json({{"meal", nullptr}, {"came", json::array()}, {"no_meal", json::array()}});
        auto today = core::now().date;
        std::vector<meals::AttendanceRow> rows;
        for (auto& r : meals::attendance(hall, today, m))
            if (r.visit) rows.push_back(r);
        std::stable_sort(rows.begin(), rows.end(), [](auto& x, auto& y) { return *x.visit->seen_at > *y.visit->seen_at; });
        json came = json::array(), no_meal = json::array();
        for (auto& r : rows) {
            auto u = models::user_by_id(r.p.user_id);
            json j = {{"name", u ? u->full_name : ""}, {"meal_id", r.p.meal_id}, {"room", r.p.room_no && !r.p.room_no->empty() ? *r.p.room_no : "—"},
                      {"time", core::strftime(*r.visit->seen_at, "%I:%M %p")}, {"served", r.record.has_value()},
                      {"photo", "/media/user/" + std::to_string(r.p.user_id) + "/photo"}};
            (r.visit->entitled ? came : no_meal).push_back(j);
        }
        auto s = meals::day_summary(hall, today);
        const auto& ms = s.meal(m);
        return Response::json({{"meal", m}, {"planned", ms.planned}, {"seen", ms.seen}, {"no_meal_count", ms.no_meal},
                               {"came", came}, {"no_meal", no_meal}});
    });
}

}  // namespace routes
