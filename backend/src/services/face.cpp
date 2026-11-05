#include "services/face.hpp"

#include <sys/stat.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <mutex>
#include <sstream>
#include <thread>

#include "core/config.hpp"
#include "core/strings.hpp"
#include "db/sqlite.hpp"
#include "models/models.hpp"
#include "services/constants.hpp"
#include "services/images.hpp"

namespace face {

namespace fs = std::filesystem;

namespace {
constexpr size_t kDim = 512;

std::mutex g_mu;
// Never destroyed by static teardown: DXRT's own singletons are gone by then and an InferenceEngine
// destructor run from an exit handler crashes. shutdown() releases the engine while DXRT is alive.
std::shared_ptr<vision::FaceEngine>& g_engine = *new std::shared_ptr<vision::FaceEngine>();
std::string g_error;
bool g_tried = false;
std::atomic<int64_t> g_version{0};
std::mutex g_folder_mu;
std::map<std::string, std::shared_ptr<std::mutex>> g_folder_locks;

vision::EngineConfig engine_config() {
    const auto& c = core::config();
    vision::EngineConfig e;
    e.backend = c.face_backend;
    e.det_model_path = c.det_model_path;
    e.rec_model_path = c.rec_model_path;
    e.npu_bound = c.npu_bound;
    e.onnx_dir = c.onnx_models_dir;
    e.det_score_threshold = static_cast<float>(c.det_score_threshold);
    e.det_low_threshold = static_cast<float>(c.det_low_threshold);
    return e;
}

bool file_ok(const std::string& p) {
    std::error_code ec;
    return !p.empty() && fs::is_regular_file(p, ec) && fs::file_size(p, ec) > 0;
}

// What would run here, without opening anything: (backend, reason it cannot run)
std::pair<std::string, std::string> probe() {
    const auto& c = core::config();
    auto compiled = vision::compiled_backends();
    auto has = [&](const char* b) { return std::find(compiled.begin(), compiled.end(), b) != compiled.end(); };
    std::string why;
    if (c.face_backend != "cpu") {
        if (!has("npu")) why = "this build has no DeepX NPU support";
        else if (!vision::npu_device_present()) why = "DX-M1 NPU device /dev/dxrt0 not found";
        else if (!file_ok(c.det_model_path)) why = "NPU detection model not found: " + c.det_model_path;
        else if (!file_ok(c.rec_model_path)) why = "NPU recognition model not found: " + c.rec_model_path;
        else return {"npu", ""};
        if (c.face_backend == "npu") return {"", why};
    }
    if (has("cpu") && file_ok(c.onnx_models_dir + "/det_10g.onnx") && file_ok(c.onnx_models_dir + "/w600k_r50.onnx"))
        return {"cpu", ""};
    std::string cpu_why = has("cpu") ? "face models not found in " + c.onnx_models_dir : "this build has no CPU face engine";
    return {"", why.empty() ? cpu_why : why + "; CPU fallback: " + cpu_why};
}

// ── .npy cache (numpy float32 1-D) ──
std::optional<std::vector<float>> read_npy(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return std::nullopt;
    char magic[6];
    f.read(magic, 6);
    if (!f || std::memcmp(magic, "\x93NUMPY", 6) != 0) return std::nullopt;
    unsigned char ver[2];
    f.read(reinterpret_cast<char*>(ver), 2);
    uint32_t hlen = 0;
    if (ver[0] == 1) {
        unsigned char b[2];
        f.read(reinterpret_cast<char*>(b), 2);
        hlen = b[0] | (b[1] << 8);
    } else {
        unsigned char b[4];
        f.read(reinterpret_cast<char*>(b), 4);
        hlen = b[0] | (b[1] << 8) | (b[2] << 16) | (static_cast<uint32_t>(b[3]) << 24);
    }
    std::string header(hlen, '\0');
    f.read(header.data(), hlen);
    bool f4 = header.find("'<f4'") != std::string::npos, f8 = header.find("'<f8'") != std::string::npos;
    if (!f4 && !f8) return std::nullopt;
    if (header.find("True") != std::string::npos) return std::nullopt;   // fortran order
    std::stringstream ss;
    ss << f.rdbuf();
    std::string data = ss.str();
    std::vector<float> out;
    if (f4) {
        out.resize(data.size() / 4);
        std::memcpy(out.data(), data.data(), out.size() * 4);
    } else {
        std::vector<double> d(data.size() / 8);
        std::memcpy(d.data(), data.data(), d.size() * 8);
        out.assign(d.begin(), d.end());
    }
    if (out.size() != kDim) return std::nullopt;
    return out;
}

void write_npy(const std::string& path, const std::vector<float>& v) {
    std::string header = "{'descr': '<f4', 'fortran_order': False, 'shape': (" + std::to_string(v.size()) + ",), }";
    size_t total = 10 + header.size() + 1;
    size_t pad = (64 - total % 64) % 64;
    header += std::string(pad, ' ') + "\n";
    // write to a temp file and rename: a camera reading the cache never sees half a file
    const std::string tmp = path + ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary);
        f.write("\x93NUMPY\x01\x00", 8);
        uint16_t hl = static_cast<uint16_t>(header.size());
        char b[2] = {static_cast<char>(hl & 0xff), static_cast<char>(hl >> 8)};
        f.write(b, 2);
        f.write(header.data(), static_cast<std::streamsize>(header.size()));
        f.write(reinterpret_cast<const char*>(v.data()), static_cast<std::streamsize>(v.size() * 4));
    }
    std::error_code ec;
    fs::rename(tmp, path, ec);
}

std::vector<std::string> image_files(const std::string& folder) {
    std::vector<std::string> out;
    std::error_code ec;
    for (auto& e : fs::directory_iterator(folder, ec)) {
        if (!e.is_regular_file()) continue;
        std::string name = e.path().filename().string();
        auto dot = name.rfind('.');
        if (dot == std::string::npos || dot == 0) continue;
        std::string ext = name.substr(dot + 1);
        if (std::find(consts::kAllowedImg.begin(), consts::kAllowedImg.end(), ext) != consts::kAllowedImg.end())
            out.push_back(folder + (folder.back() == '/' ? "" : "/") + name);
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::string signature(const std::vector<std::string>& files, const std::string& model_id) {
    std::string data = "v3|" + model_id + "|";
    for (auto& f : files) {
        struct stat sb{};
        stat(f.c_str(), &sb);
        data += fs::path(f).filename().string() + ":" + std::to_string(static_cast<long long>(sb.st_size)) + ":" +
                std::to_string(static_cast<long long>(sb.st_mtime));
    }
    return core::sha1_hex(data);
}

std::shared_ptr<std::mutex> folder_lock(const std::string& folder) {
    std::lock_guard lk(g_folder_mu);
    auto& m = g_folder_locks[folder];
    if (!m) m = std::make_shared<std::mutex>();
    return m;
}
}  // namespace

bool load() { return engine() != nullptr; }

void shutdown() {
    std::shared_ptr<vision::FaceEngine> e;
    {
        std::lock_guard lk(g_mu);
        e.swap(g_engine);
        g_tried = true;   // no re-open while the process exits
    }
    // destroyed here unless a worker thread still holds it (then it is simply never destroyed)
}

std::shared_ptr<vision::FaceEngine> engine() {
    std::lock_guard lk(g_mu);
    if (g_engine) return g_engine;
    if (g_tried) return nullptr;
    g_tried = true;
    try {
        g_engine = vision::open_engine(engine_config());
        g_error.clear();
        std::cerr << "[FaceEngine] " << g_engine->summary() << std::endl;
    } catch (const std::exception& ex) {
        g_error = ex.what();
        std::cerr << "[FaceEngine] init failed: " << g_error << std::endl;
    }
    return g_engine;
}

EngineStatus engine_status() {
    EngineStatus s;
    std::shared_ptr<vision::FaceEngine> e;
    {
        std::lock_guard lk(g_mu);
        e = g_engine;
        s.error = g_error;
    }
    if (e) {
        s.available = s.loaded = true;
        s.backend = e->backend();
        s.gpu = e->device();
        s.model = e->summary();
        return s;
    }
    auto [backend, why] = probe();
    s.available = !backend.empty();
    s.backend = backend;
    s.gpu = backend == "npu" ? "DeepX DX-M1 NPU" : "CPU";
    if (s.error.empty()) s.error = why;
    return s;
}

double threshold() {
    const auto& c = core::config();
    if (c.sim_threshold > 0) return c.sim_threshold;
    auto e = engine();
    // tuned per model: w600k_r50 on the NPU (INT8) keeps strangers under 1 % at 0.42 while still
    // accepting blurred CCTV faces; the older models and the CPU path use 0.45
    if (e && e->model_id().find("w600k_r50") != std::string::npos && e->backend() == "npu") return 0.42;
    return 0.45;
}

std::vector<Face> detect(const cv::Mat& img, int det_size) {
    auto e = engine();
    if (!e) return {};
    const auto& c = core::config();
    auto found = e->detect(img, static_cast<float>(c.det_score_threshold), det_size);
    std::vector<vision::Face> big;
    std::vector<size_t> big_idx;
    for (size_t i = 0; i < found.size(); ++i)
        if (found[i].width() >= kMinFacePx) {
            big.push_back(found[i]);
            big_idx.push_back(i);
        }
    e->embed(img, big);
    std::vector<Face> out;
    out.reserve(found.size());
    for (auto& f : found) {
        Face x;
        x.bbox = cv::Rect2f(cv::Point2f(f.tlbr[0], f.tlbr[1]), cv::Point2f(f.tlbr[2], f.tlbr[3]));
        x.score = f.score;
        x.kps = f.kps;
        x.too_small = f.width() < kMinFacePx;
        out.push_back(std::move(x));
    }
    for (size_t k = 0; k < big.size(); ++k) out[big_idx[k]].embedding = std::move(big[k].embedding);
    return out;
}

int64_t gallery_version() { return g_version.load(); }
void invalidate() { ++g_version; }

std::optional<std::vector<float>> student_embedding(const std::string& folder, int max_images) {
    std::error_code ec;
    if (folder.empty() || !fs::is_directory(folder, ec)) return std::nullopt;
    auto e = engine();
    if (!e) return std::nullopt;
    auto lock = folder_lock(folder);
    std::lock_guard lk(*lock);
    auto files = image_files(folder);
    if (files.size() > static_cast<size_t>(max_images)) files.resize(static_cast<size_t>(max_images));
    if (files.empty()) return std::nullopt;
    std::string sig = signature(files, e->model_id());
    std::string base = folder + (folder.back() == '/' ? "" : "/");
    std::string npy = base + "embedding.npy", sig_file = base + "embedding.sig";
    {
        std::ifstream sf(sig_file);
        std::string stored;
        if (sf && std::getline(sf, stored) && core::trim(stored) == sig)
            if (auto v = read_npy(npy)) return v;
    }
    std::vector<std::vector<float>> embs;
    for (auto& f : files) {
        auto img = images::read(f);
        if (!img) continue;
        try {
            auto faces = detect(*img, 640);
            const Face* best = nullptr;
            float best_area = -1;
            for (auto& x : faces) {
                if (x.embedding.size() != kDim) continue;
                float area = x.bbox.width * x.bbox.height;
                if (area > best_area) {
                    best_area = area;
                    best = &x;
                }
            }
            if (best) embs.push_back(best->embedding);
        } catch (const std::exception& ex) {
            std::cerr << "[FaceEngine] " << f << ": " << ex.what() << std::endl;
        }
    }
    if (embs.empty()) return std::nullopt;
    std::vector<float> avg(kDim, 0.0f);
    for (auto& v : embs)
        for (size_t i = 0; i < kDim; ++i) avg[i] += v[i];
    double norm = 0;
    for (float x : avg) norm += static_cast<double>(x) * x;
    norm = std::sqrt(norm);
    if (norm <= 0) return std::nullopt;
    for (auto& x : avg) x = static_cast<float>(x / norm);
    try {
        write_npy(npy, avg);
        std::ofstream(sig_file) << sig;
    } catch (...) {
    }
    return avg;
}

void warm_student_async(const std::string& folder) {
    std::thread([folder] {
        try {
            student_embedding(folder);
        } catch (const std::exception& e) {
            std::cerr << "[FaceEngine] " << e.what() << std::endl;
        }
        invalidate();
    }).detach();
}

void warm_all_async() {
    std::thread([] {
        try {
            if (!load()) return;
            auto t0 = std::chrono::steady_clock::now();
            int ready = 0, total = 0;
            for (auto& p : db::all<models::StudentProfile>("SELECT * FROM student_profiles ORDER BY id", {},
                                                           models::StudentProfile::from_row)) {
                ++total;
                if (student_embedding(core::config().faces_dir + "/" + p.face_folder.value_or(""))) ++ready;
            }
            auto secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            std::cerr << "[FaceEngine] face templates ready: " << ready << "/" << total << " students ("
                      << static_cast<int>(secs) << " s)" << std::endl;
            invalidate();
        } catch (const std::exception& e) {
            std::cerr << "[FaceEngine] warm-up: " << e.what() << std::endl;
        }
    }).detach();
}

void Gallery::add(Entry e, const std::vector<float>& emb) {
    entries_.push_back(std::move(e));
    std::vector<float> v(kDim, 0.0f);
    std::copy_n(emb.begin(), std::min(kDim, emb.size()), v.begin());
    matrix_.insert(matrix_.end(), v.begin(), v.end());
}

int Gallery::index_of(int64_t user_id) const {
    for (size_t i = 0; i < entries_.size(); ++i)
        if (entries_[i].user_id == user_id) return static_cast<int>(i);
    return -1;
}

double Gallery::similarity(int index, const std::vector<float>& emb) const {
    if (index < 0 || static_cast<size_t>(index) >= entries_.size() || emb.size() < kDim) return -2.0;
    const float* row = &matrix_[static_cast<size_t>(index) * kDim];
    float s = 0;
    for (size_t k = 0; k < kDim; ++k) s += row[k] * emb[k];
    return s;
}

Gallery::Ranked Gallery::rank(const std::vector<float>& emb) const {
    Ranked r;
    if (entries_.empty() || emb.size() < kDim) return r;
    for (size_t i = 0; i < entries_.size(); ++i) {
        const float* row = &matrix_[i * kDim];
        float s = 0;
        for (size_t k = 0; k < kDim; ++k) s += row[k] * emb[k];
        if (s > r.best) {
            r.second = r.best;
            r.best = s;
            r.index = static_cast<int>(i);
        } else if (s > r.second) {
            r.second = s;
        }
    }
    if (entries_.size() == 1) r.second = -1.0;
    return r;
}

std::pair<const Entry*, double> Gallery::match(const std::vector<float>& emb, double threshold, double margin) const {
    Ranked r = rank(emb);
    if (r.index < 0) return {nullptr, 0.0};
    bool ok = r.best >= threshold && r.best - r.second >= margin;
    return {ok ? &entries_[static_cast<size_t>(r.index)] : nullptr, r.best};
}

std::shared_ptr<Gallery> build_gallery(const std::string& hall) {
    // every camera of a hall shares one gallery per version: six cameras starting together build it once
    struct Cached {
        std::mutex mu;
        int64_t version = -1;
        std::shared_ptr<Gallery> gallery;
    };
    static std::mutex cache_mu;
    static std::map<std::string, std::shared_ptr<Cached>> cache;
    std::shared_ptr<Cached> slot;
    {
        std::lock_guard lk(cache_mu);
        auto& s = cache[hall];
        if (!s) s = std::make_shared<Cached>();
        slot = s;
    }
    std::lock_guard lk(slot->mu);
    const int64_t ver = gallery_version();
    if (slot->gallery && slot->version == ver) return slot->gallery;
    auto g = std::make_shared<Gallery>();
    auto rows = db::all<models::StudentProfile>(
        "SELECT s.* FROM student_profiles s JOIN users u ON s.user_id = u.id WHERE s.hall = ? AND u.is_active = 1 ORDER BY s.id",
        {hall}, models::StudentProfile::from_row);
    for (auto& p : rows) {
        auto emb = student_embedding(core::config().faces_dir + "/" + p.face_folder.value_or(""));
        if (!emb) continue;
        auto u = models::user_by_id(p.user_id);
        g->add({p.user_id, p.student_id, u ? u->full_name : "", p.meal_id}, *emb);
    }
    // a template rebuilt meanwhile (warm-up thread) bumps the version: the next call rebuilds the gallery
    slot->version = ver;
    slot->gallery = g;
    return g;
}

}  // namespace face
