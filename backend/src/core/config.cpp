#include "core/config.hpp"

#include <unistd.h>

#include <climits>
#include <cstdlib>
#include <filesystem>
#include <memory>

#include "core/strings.hpp"

namespace core {

namespace {
std::unique_ptr<Config> g_cfg;

std::string env(const char* name, const std::string& fallback = "") {
    const char* v = std::getenv(name);
    return v && *v ? std::string(v) : fallback;
}
int env_int(const char* name, int fallback) {
    const char* v = std::getenv(name);
    if (!v || !*v) return fallback;
    try {
        return std::stoi(v);
    } catch (...) {
        return fallback;
    }
}
double env_double(const char* name, double fallback) {
    const char* v = std::getenv(name);
    if (!v || !*v) return fallback;
    try {
        return std::stod(v);
    } catch (...) {
        return fallback;
    }
}

std::string find_base_dir() {
    namespace fs = std::filesystem;
    if (auto b = env("SMARTHALL_HOME"); !b.empty()) return fs::absolute(b).string();
    // binary lives in <root>/backend/build/smarthall or <root>/bin/smarthall; walk up to the folder with frontend/
    char buf[PATH_MAX];
    ssize_t n = readlink("/proc/self/exe", buf, sizeof buf - 1);
    fs::path p = n > 0 ? fs::path(std::string(buf, static_cast<size_t>(n))).parent_path() : fs::current_path();
    for (fs::path cur = p; !cur.empty() && cur != cur.root_path(); cur = cur.parent_path())
        if (fs::exists(cur / "frontend" / "templates")) return cur.string();
    for (fs::path cur = fs::current_path(); !cur.empty() && cur != cur.root_path(); cur = cur.parent_path())
        if (fs::exists(cur / "frontend" / "templates")) return cur.string();
    return fs::current_path().string();
}
}  // namespace

Config Config::from_env() {
    Config c;
    c.base_dir = find_base_dir();
    c.frontend_dir = env("SMARTHALL_FRONTEND", c.base_dir + "/frontend");
    c.templates_dir = c.frontend_dir + "/templates";
    c.static_dir = c.frontend_dir + "/static";
    c.instance_dir = env("SMARTHALL_INSTANCE", c.base_dir + "/instance");
    c.database_path = env("DATABASE_PATH", c.instance_dir + "/smarthall.db");
    c.data_dir = env("SMARTHALL_DATA", c.base_dir + "/data");
    c.faces_dir = env("FACES_DIR", c.data_dir + "/faces");
    c.avatars_dir = env("AVATARS_DIR", c.data_dir + "/avatars");
    c.exports_dir = env("EXPORTS_DIR", c.data_dir + "/exports");
    c.attach_dir = env("ATTACH_DIR", c.data_dir + "/attachments");
    auto rooted = [&c](const std::string& p) {   // relative paths are relative to the project folder
        return p.empty() || p[0] == '/' ? p : c.base_dir + "/" + p;
    };
    c.face_backend = core::lower(env("FACE_BACKEND", c.face_backend));
    c.models_dir = rooted(env("MODELS_DIR", "models"));
    c.det_model_path = rooted(env("DET_MODEL_PATH", c.models_dir + "/scrfd-10g_640x640.dxnn"));
    c.rec_model_path = rooted(env("REC_MODEL_PATH", c.models_dir + "/arcface_w600k_r50_112x112.dxnn"));
    c.npu_bound = env("NPU_BOUND", c.npu_bound);
    c.onnx_models_dir = rooted(env("FACE_MODELS_DIR", env("HOME", "/root") + "/.insightface/models/buffalo_l"));
    c.det_score_threshold = env_double("DET_SCORE_THRESHOLD", c.det_score_threshold);
    c.det_low_threshold = env_double("DET_LOW_THRESHOLD", c.det_low_threshold);
    c.warm_faces_on_start = env("WARM_FACES_ON_START", "1") != "0";
    c.host = env("HOST", c.host);
    c.port = env_int("PORT", c.port);
    c.threads = env_int("HTTP_THREADS", c.threads);
    c.debug = env("SMARTHALL_DEBUG") == "1";
    c.testing = env("SMARTHALL_TESTING") == "1";
    c.csrf_enabled = env("SMARTHALL_CSRF", "1") != "0";
    c.secure_cookies = env("SECURE_COOKIES") == "1";
    c.sim_threshold = env_double("SIM_THRESHOLD", c.sim_threshold);
    c.camera_max_fps = env_int("CAMERA_MAX_FPS", c.camera_max_fps);
    c.gate_rearm_seconds = env_int("GATE_REARM_SECONDS", c.gate_rearm_seconds);
    c.det_size_gate = env_int("FACE_DET_SIZE_GATE", c.det_size_gate);
    c.det_size_dining = env_int("FACE_DET_SIZE_DINING", c.det_size_dining);
    c.max_width_gate = env_int("CAMERA_MAX_WIDTH_GATE", c.max_width_gate);
    c.max_width_dining = env_int("CAMERA_MAX_WIDTH_DINING", c.max_width_dining);
    c.track_lost_s = env_double("TRACK_LOST_S", c.track_lost_s);
    c.track_reverify_s = env_double("TRACK_REVERIFY_S", c.track_reverify_s);
    c.max_embed_per_frame = env_int("MAX_EMBED_PER_FRAME", c.max_embed_per_frame);
    c.hw_decode = core::lower(env("HW_DECODE", "auto")) != "off";
    c.rtsp_transport = core::lower(env("RTSP_TRANSPORT", c.rtsp_transport));
    c.rtsp_latency_ms = env_int("RTSP_LATENCY_MS", c.rtsp_latency_ms);
    c.substream_aspect = env("SUBSTREAM_ASPECT", c.substream_aspect);
    c.live_smooth_ms = env_int("LIVE_SMOOTH_MS", c.live_smooth_ms);
    c.camera_stats_log_s = env_double("CAMERA_STATS_LOG_S", c.camera_stats_log_s);
    return c;
}

const Config& config() {
    if (!g_cfg) g_cfg = std::make_unique<Config>(Config::from_env());
    return *g_cfg;
}

void set_config(Config c) { g_cfg = std::make_unique<Config>(std::move(c)); }

}  // namespace core
