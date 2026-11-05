// Runtime configuration (environment variables → defaults), mirrors the old app/config.py.
#pragma once
#include <map>
#include <string>

namespace core {

struct MealWindow {
    std::string start, end;   // "HH:MM"
};

struct Config {
    std::string base_dir;            // project root
    std::string frontend_dir;        // templates/ + static/
    std::string templates_dir, static_dir;
    std::string instance_dir, database_path;
    std::string data_dir, faces_dir, avatars_dir, exports_dir, attach_dir;
    // face engine (see vision/face_backend.hpp)
    std::string face_backend = "auto";   // auto | npu | cpu
    std::string models_dir;              // <root>/models — the NPU .dxnn models
    std::string det_model_path;          // SCRFD .dxnn
    std::string rec_model_path;          // ArcFace .dxnn
    std::string npu_bound = "auto";      // NPU core binding: auto | all | 0 | 1 | 2 | 01 | 12 | 02
    std::string onnx_models_dir;         // CPU fallback: ~/.insightface/models/buffalo_l
    double det_score_threshold = 0.5;    // a face
    double det_low_threshold = 0.3;      // weaker detections only keep a face's track alive
    bool warm_faces_on_start = true;     // build missing face templates in the background at start
    std::string host = "0.0.0.0";
    int port = 5000;
    int threads = 64;
    size_t max_content_length = 32 * 1024 * 1024;
    bool debug = false;              // template auto-reload, verbose errors
    bool testing = false;            // SMARTHALL_TESTING=1 → test hooks, CSRF optional
    bool csrf_enabled = true;
    bool secure_cookies = false;     // set when served over HTTPS
    double sim_threshold = -1;       // SIM_THRESHOLD; <= 0 = the recognition model's tuned default

    std::map<std::string, MealWindow> default_meal_schedule{
        {"breakfast", {"08:00", "10:00"}}, {"lunch", {"13:00", "15:00"}}, {"dinner", {"20:00", "22:00"}}};
    int default_cutoff_hour = 2;
    int default_service_grace_min = 30;
    int plan_days_ahead = 7;
    int default_late_hour = 23;

    // camera pipeline
    int camera_max_fps = 10;         // detection passes per second and camera
    int gate_rearm_seconds = 90;
    int det_size_gate = 320, det_size_dining = 640;   // CPU engine only (the NPU model is 640×640)
    int max_width_gate = 1280, max_width_dining = 1920;
    // tracking (ByteTrack): a face keeps its identity while it stays in view
    double track_lost_s = 2.0;       // a hidden face keeps its track (and name) this long
    double track_reverify_s = 1.0;   // a recognised track is re-checked against its student this often
    int max_embed_per_frame = 12;    // ArcFace budget per frame and camera (unknown faces first)
    // video
    bool hw_decode = true;           // Intel VA-API GPU decoding when available (HW_DECODE=off disables)
    std::string rtsp_transport = "tcp";
    int rtsp_latency_ms = 200;       // jitter buffer floor (raised automatically on slow links)
    std::string substream_aspect = "auto";   // auto | off | W:H — squashed D1 sub-streams are re-stretched
    int live_smooth_ms = 0;          // playout buffer for bursty Wi-Fi cameras (0 = off)
    double camera_stats_log_s = 60;  // one status line per running camera in the log this often (0 = off)

    static Config from_env();
};

const Config& config();
void set_config(Config c);

}  // namespace core
