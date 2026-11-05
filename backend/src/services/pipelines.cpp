#include "services/pipelines.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <iostream>
#include <mutex>
#include <thread>

#include "core/config.hpp"
#include "core/strings.hpp"
#include "models/models.hpp"
#include "services/constants.hpp"
#include "services/meals.hpp"
#include "services/movement.hpp"
#include "services/streams.hpp"

namespace pipelines {

using camera::DetEvent;
using camera::EventResult;
using json = nlohmann::json;

namespace {
std::atomic<int> g_rearm{-1};

double mono() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

std::function<std::shared_ptr<face::Gallery>()> gallery_fn(const std::string& hall) {
    return [hall] { return face::build_gallery(hall); };
}

// gate_in / gate_out → movement log saved at once (+ late-night alert after curfew)
std::function<EventResult(const DetEvent&)> gate_handler(const std::string& hall, const std::string& direction,
                                                         const std::string& started_by) {
    std::string other = key_for(hall, direction == "in" ? "gate_out" : "gate_in");
    return [hall, direction, started_by, other](const DetEvent& det) -> EventResult {
        auto user = models::user_by_id(det.user_id);
        if (!user || !user->is_active) return {"Inactive student — not logged", "warn", false};
        auto last = db::one<models::MovementLog>(
            "SELECT * FROM movement_logs WHERE user_id = ? AND hall = ? ORDER BY timestamp DESC LIMIT 1", {user->id, hall},
            models::MovementLog::from_row);
        if (last && last->direction == direction && (det.at - last->timestamp).total_seconds() < gate_rearm_seconds())
            // same passage seen again (e.g. after a restart, or by a second camera)
            return {std::string(direction == "in" ? "Entry" : "Exit") + " already logged " + core::strftime(last->timestamp, "%H:%M"),
                    "muted", false};
        movement::add_log(*user, hall, direction, det.at, det.confidence, "face", started_by);
        camera::rearm(other, det.user_id);   // passing the other camera starts a new passage
        return {direction == "in" ? "Entry saved" : "Exit saved", "ok", true};
    };
}

// dining_1 … 4 → dining visit for the current meal window
std::function<std::optional<camera::Epoch>()> dining_epoch() {
    return []() -> std::optional<camera::Epoch> {
        auto m = meals::serviceable_meal();
        return camera::Epoch{meals::now().date, m.value_or("")};
    };
}

std::string dining_label(const std::optional<camera::Epoch>& epoch) {
    if (!epoch) return "checking schedule";
    return epoch->second.empty() ? "outside meal time" : core::upper(consts::meal(epoch->second)->label);
}

std::function<EventResult(const DetEvent&)> dining_handler(const std::string& cam_label) {
    return [cam_label](const DetEvent& det) -> EventResult {
        if (!det.epoch || det.epoch->second.empty()) return {"Outside meal time — not recorded", "muted", false};
        const auto& [d, meal] = *det.epoch;
        auto p = models::profile_by_user(det.user_id);
        if (!p) return {"Student not found", "warn", false};
        auto [visit, created] = meals::record_visit(*p, d, meal, cam_label, det.confidence, det.at);
        std::string label = consts::meal(meal)->label;
        if (!visit.entitled)
            return {created ? "NO MEAL — came to " + label + " without meal" : "NO MEAL (already flagged)", "bad", created};
        return {created ? label + ": meal ON ✓" : label + ": seen earlier", created ? "ok" : "muted", created};
    };
}

std::mutex g_sup_mu;
std::condition_variable g_sup_cv;
bool g_sup_running = false, g_sup_stop = false;
std::thread g_sup_thread;
}  // namespace

int gate_rearm_seconds() {
    int v = g_rearm.load();
    return v >= 0 ? v : core::config().gate_rearm_seconds;
}
void set_gate_rearm_seconds(int s) { g_rearm = s; }

std::string key_for(const std::string& hall, const std::string& slot) { return hall + ":" + slot; }

std::string sub_url(const models::CameraConfig& c) {
    std::string typed = core::trim(c.sub_url.value_or(""));
    return typed.empty() ? streams::urls(core::trim(c.url.value_or(""))).sub : typed;
}

std::string source_url(const models::CameraConfig& c) {
    std::string url = core::trim(c.url.value_or(""));
    if (c.stream == "sub" && !url.empty()) {
        std::string sub = sub_url(c);
        if (!sub.empty()) return sub;
    }
    return streams::urls(url).main;
}

int auto_width(const std::string& slot) {
    return core::starts_with(slot, "gate_") ? core::config().max_width_gate : core::config().max_width_dining;
}

std::optional<models::StreamInfo> known_stream(const std::string& url) { return models::stream_info(camera::mask_url(url)); }

void remember_stream(const std::string& url, int w, int h, const std::string& info) {
    if (w <= 0 || h <= 0) return;
    auto words = core::split_ws(info);
    models::save_stream_info(camera::mask_url(url), {w, h, words.empty() ? "" : words[0]});
}

std::pair<std::shared_ptr<camera::Session>, bool> start_slot(const std::string& hall, const std::string& slot,
                                                             const std::string& started_by, bool auto_start) {
    const auto& cfg = core::config();
    auto cc = models::camera_config(hall, slot);
    std::string url = cc ? source_url(*cc) : "";
    std::string cam_label = cc && cc->label && !cc->label->empty() ? *cc->label : slot;
    camera::Options o;
    o.key = key_for(hall, slot);
    o.hall = hall;
    o.slot = slot;
    o.url = url;
    o.gallery_fn = gallery_fn(hall);
    o.threshold = face::threshold();
    o.auto_start = auto_start;
    o.started_by = started_by;
    std::string short_name = consts::hall(hall)->short_name;
    if (core::starts_with(slot, "gate_")) {
        std::string direction = slot.substr(5);
        o.label = std::string(direction == "in" ? "ENTRY" : "EXIT") + " | " + short_name;
        o.on_event = gate_handler(hall, direction, started_by);
        // Entry and exit on one camera (its main or sub stream) would log every student IN and OUT in turn:
        // each gate camera re-arms the other
        auto other = models::camera_config(hall, direction == "in" ? "gate_out" : "gate_in");
        std::string other_url = other ? source_url(*other) : "";
        if (!url.empty() && !other_url.empty() && streams::urls(other_url).main == streams::urls(url).main)
            o.config_error = "Gate entry and exit use the same camera — every student would be logged IN and OUT "
                             "over and over. Give each gate direction its own camera.";
        o.det_size = cfg.det_size_gate;
        o.max_width = cfg.max_width_gate;
        o.rearm_seconds = gate_rearm_seconds();
    } else {
        o.label = cam_label + " | " + short_name;
        o.on_event = dining_handler(cam_label);
        o.det_size = cfg.det_size_dining;
        o.max_width = cfg.max_width_dining;
        o.epoch_fn = dining_epoch();
        o.epoch_label = dining_label;
    }
    if (auto r = streams::parse_resolution(cc ? cc->resolution.value_or("") : "")) {
        o.width = r->first;
        o.height = r->second;
        o.max_width = r->first;
    }
    o.on_source = [url](int w, int h, const std::string& info) { remember_stream(url, w, h, info); };
    return camera::start(std::move(o));
}

std::pair<std::shared_ptr<camera::Session>, bool> stop_slot(const std::string& hall, const std::string& slot, bool disable_auto) {
    bool was_auto = false;
    if (disable_auto) {
        auto cc = models::camera_config(hall, slot);
        if (cc && cc->enabled) {
            cc->enabled = false;
            models::update(*cc);
            was_auto = true;
        }
    }
    return {camera::stop(key_for(hall, slot)), was_auto};
}

bool restart_if_running(const std::string& hall, const std::string& slot) {
    auto s = camera::get(key_for(hall, slot));
    if (s && s->alive()) {
        std::string by = s->started_by();
        bool a = s->auto_start();
        camera::stop(s->key());
        start_slot(hall, slot, by, a);
        return true;
    }
    return false;
}

json status(const std::string& hall, const std::string& slot) {
    auto s = camera::get(key_for(hall, slot));
    auto cc = models::camera_config(hall, slot);
    json base = {{"always_on", cc && cc->enabled}, {"configured_source", camera::mask_url(cc ? source_url(*cc) : "")}};
    if (!s) {
        base.update({{"running", false}, {"state", "stopped"}, {"connecting", false}, {"error", nullptr},
                     {"detections", json::array()}, {"source", nullptr}});
        return base;
    }
    base.update(s->status());
    return base;
}

void supervise_once(std::map<std::string, Backoff>& state) {
    double now = mono();
    std::map<std::string, models::CameraConfig> wanted;
    for (auto& c : db::all<models::CameraConfig>("SELECT * FROM camera_configs WHERE enabled = 1", {}, models::CameraConfig::from_row))
        if (consts::is_hall(c.hall)) wanted[key_for(c.hall, c.slot)] = c;
    for (auto& [key, c] : wanted) {
        auto s = camera::get(key);
        auto& st = state[key];
        if (s && s->alive()) {
            if (s->state() == "live" && (core::real_now() - s->started_at()).total_seconds() > 120) st.delay = 10;   // healthy again
            continue;
        }
        if (now < st.next) continue;
        std::cout << "[supervisor] starting " << key;
        if (s && !s->error().empty()) std::cout << " (last error: " << s->error() << ")";
        std::cout << std::endl;
        start_slot(c.hall, c.slot, "auto", true);
        st.next = now + st.delay;
        st.delay = std::min(st.delay * 2, 300.0);   // 10 s → 20 s → … → 5 min between retries
    }
    for (auto& [key, s] : camera::sessions())
        if (s->auto_start() && !wanted.count(key)) camera::stop(key);
}

void start_supervisor(int interval_s) {
    std::lock_guard lk(g_sup_mu);
    if (g_sup_running) return;
    g_sup_running = true;
    g_sup_stop = false;
    g_sup_thread = std::thread([interval_s] {
        std::map<std::string, Backoff> state;
        std::unique_lock lk(g_sup_mu);
        g_sup_cv.wait_for(lk, std::chrono::seconds(2), [] { return g_sup_stop; });
        while (!g_sup_stop) {
            lk.unlock();
            try {
                supervise_once(state);
            } catch (const std::exception& e) {
                std::cerr << "[supervisor] " << e.what() << std::endl;
            }
            lk.lock();
            g_sup_cv.wait_for(lk, std::chrono::seconds(interval_s), [] { return g_sup_stop; });
        }
    });
}

void stop_supervisor() {
    {
        std::lock_guard lk(g_sup_mu);
        if (!g_sup_running) return;
        g_sup_stop = true;
    }
    g_sup_cv.notify_all();
    if (g_sup_thread.joinable()) g_sup_thread.join();
    std::lock_guard lk(g_sup_mu);
    g_sup_running = false;
}

}  // namespace pipelines
