// What happens when a camera recognises a student, and keeping cameras running.
//
//   gate_in / gate_out → movement log saved at once (+ late-night alert after curfew)
//   dining_1 … 4       → dining visit for the current meal window:
//                          meal ON  → "came to eat"
//                          meal OFF → "came without meal" (flagged + hall alert)
//
// "Always on" cameras are started by the supervisor when the server boots and are restarted
// automatically (with back-off) if they fail.
//
// Each slot runs its main or sub stream (chosen in Camera configuration) at the chosen inference
// resolution — or, on "Auto", scaled down to the slot's max width (gate 1280 px, dining 1920 px).
#pragma once
#include <map>
#include <memory>
#include <string>
#include <utility>

#include <json.hpp>

#include "models/models.hpp"
#include "services/camera.hpp"

namespace pipelines {

std::string sub_url(const models::CameraConfig& c);      // typed, or worked out from the main URL ("" = unknown)
std::string source_url(const models::CameraConfig& c);   // the URL the slot opens (main or sub stream)
int auto_width(const std::string& slot);                 // "Auto" resolution: max width for the slot
// what a stream sends (from Test or a running camera)
std::optional<models::StreamInfo> known_stream(const std::string& url);
void remember_stream(const std::string& url, int w, int h, const std::string& info);

std::string key_for(const std::string& hall, const std::string& slot);
std::pair<std::shared_ptr<camera::Session>, bool> start_slot(const std::string& hall, const std::string& slot,
                                                             const std::string& started_by = "system", bool auto_start = false);
// (stopped session or nullptr, whether "Always on" was switched off)
std::pair<std::shared_ptr<camera::Session>, bool> stop_slot(const std::string& hall, const std::string& slot, bool disable_auto = true);
bool restart_if_running(const std::string& hall, const std::string& slot);
nlohmann::json status(const std::string& hall, const std::string& slot);

struct Backoff {
    double next = 0, delay = 10;
};
void supervise_once(std::map<std::string, Backoff>& state);
void start_supervisor(int interval_s = 10);
void stop_supervisor();
int gate_rearm_seconds();
void set_gate_rearm_seconds(int s);   // tests

}  // namespace pipelines
