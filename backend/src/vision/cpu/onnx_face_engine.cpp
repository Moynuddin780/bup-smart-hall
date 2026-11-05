#include "vision/cpu/onnx_face_engine.hpp"

#include <onnxruntime_cxx_api.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <stdexcept>

#include <opencv2/imgproc.hpp>

#include "vision/common.hpp"

namespace vision::cpu {

namespace {
constexpr float kDetMean = 127.5f, kDetStd = 128.0f;
constexpr float kRecMean = 127.5f, kRecStd = 127.5f;
constexpr int kStrides[3] = {8, 16, 32};

std::vector<std::string> io_names(Ort::Session& s, bool inputs) {
    Ort::AllocatorWithDefaultOptions alloc;
    std::vector<std::string> out;
    const size_t n = inputs ? s.GetInputCount() : s.GetOutputCount();
    for (size_t i = 0; i < n; ++i) {
        auto p = inputs ? s.GetInputNameAllocated(i, alloc) : s.GetOutputNameAllocated(i, alloc);
        out.emplace_back(p.get());
    }
    return out;
}

// cv2.dnn.blobFromImage(img, 1/std, size, (mean,)*3, swapRB=True) for an image already of that size
std::vector<float> blob_from(const cv::Mat& bgr, float mean, float stdv) {
    const int h = bgr.rows, w = bgr.cols;
    std::vector<float> blob(static_cast<size_t>(3) * h * w);
    const float scale = 1.0f / stdv;
    const size_t plane = static_cast<size_t>(h) * w;
    for (int y = 0; y < h; ++y) {
        const uint8_t* row = bgr.ptr<uint8_t>(y);
        for (int x = 0; x < w; ++x) {
            const uint8_t* px = row + 3 * x;
            const size_t i = static_cast<size_t>(y) * w + x;
            blob[i] = (static_cast<float>(px[2]) - mean) * scale;              // R
            blob[plane + i] = (static_cast<float>(px[1]) - mean) * scale;      // G
            blob[2 * plane + i] = (static_cast<float>(px[0]) - mean) * scale;  // B
        }
    }
    return blob;
}
}  // namespace

struct OnnxFaceEngine::Impl {
    Ort::Env env{ORT_LOGGING_LEVEL_ERROR, "smarthall"};
    std::unique_ptr<Ort::Session> det, rec;
    std::string det_in, rec_in;
    std::vector<std::string> det_out, rec_out;

    std::vector<Ort::Value> run(Ort::Session& s, const std::string& in_name, const std::vector<std::string>& out_names,
                                std::vector<float>& blob, const std::array<int64_t, 4>& shape) {
        auto mem = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
        Ort::Value input = Ort::Value::CreateTensor<float>(mem, blob.data(), blob.size(), shape.data(), shape.size());
        const char* in_names[] = {in_name.c_str()};
        std::vector<const char*> outs;
        for (auto& n : out_names) outs.push_back(n.c_str());
        return s.Run(Ort::RunOptions{nullptr}, in_names, &input, 1, outs.data(), outs.size());
    }
};

bool OnnxFaceEngine::models_present(const std::string& dir) {
    std::error_code ec;
    return std::filesystem::exists(dir + "/det_10g.onnx", ec) && std::filesystem::exists(dir + "/w600k_r50.onnx", ec);
}

OnnxFaceEngine::OnnxFaceEngine(const EngineConfig& cfg) : d_(std::make_unique<Impl>()), cfg_(cfg) {
    if (!models_present(cfg_.onnx_dir))
        throw std::runtime_error("ONNX face models (det_10g.onnx, w600k_r50.onnx) not found in " + cfg_.onnx_dir +
                                 " — run scripts/fetch_models.sh");
    Ort::SessionOptions so;
    so.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
    if (cfg_.onnx_threads > 0) so.SetIntraOpNumThreads(cfg_.onnx_threads);
    d_->det = std::make_unique<Ort::Session>(d_->env, (cfg_.onnx_dir + "/det_10g.onnx").c_str(), so);
    d_->rec = std::make_unique<Ort::Session>(d_->env, (cfg_.onnx_dir + "/w600k_r50.onnx").c_str(), so);
    d_->det_in = io_names(*d_->det, true).at(0);
    d_->det_out = io_names(*d_->det, false);
    d_->rec_in = io_names(*d_->rec, true).at(0);
    d_->rec_out = io_names(*d_->rec, false);
    if (d_->det_out.size() != 9) throw std::runtime_error("unexpected detector outputs (expected SCRFD with 9 outputs)");
    log(LogLevel::Info, summary());
}

OnnxFaceEngine::~OnnxFaceEngine() = default;

std::string OnnxFaceEngine::summary() const {
    return "SCRFD det_10g + ArcFace w600k_r50 -> 512-d on CPU (ONNX Runtime), models in " + cfg_.onnx_dir;
}

std::vector<Face> OnnxFaceEngine::detect(const cv::Mat& img, float min_score, int det_size_hint) {
    if (img.empty() || img.type() != CV_8UC3) throw std::invalid_argument("detect() expects a non-empty 8-bit BGR image");
    const double t0 = mono_ms();
    const int det_size = det_size_hint > 0 ? det_size_hint : 640;
    const float thresh = std::max(min_score, std::min(cfg_.det_score_threshold, cfg_.det_low_threshold));
    // RetinaFace.detect: keep the aspect, paste top-left into a det_size x det_size canvas
    const float im_ratio = static_cast<float>(img.rows) / static_cast<float>(img.cols);
    int new_w, new_h;
    if (im_ratio > 1.0f) {
        new_h = det_size;
        new_w = static_cast<int>(static_cast<float>(new_h) / im_ratio);
    } else {
        new_w = det_size;
        new_h = static_cast<int>(static_cast<float>(new_w) * im_ratio);
    }
    const float det_scale = static_cast<float>(new_h) / static_cast<float>(img.rows);
    cv::Mat resized, canvas = cv::Mat::zeros(det_size, det_size, CV_8UC3);
    cv::resize(img, resized, cv::Size(new_w, new_h));
    resized.copyTo(canvas(cv::Rect(0, 0, new_w, new_h)));
    auto blob = blob_from(canvas, kDetMean, kDetStd);
    auto outs = d_->run(*d_->det, d_->det_in, d_->det_out, blob, {1, 3, det_size, det_size});

    struct Cand {
        float score;
        float box[4];
        float kps[10];
    };
    std::vector<Cand> cands;
    for (int idx = 0; idx < 3; ++idx) {
        const int stride = kStrides[idx];
        const float* scores = outs[static_cast<size_t>(idx)].GetTensorData<float>();
        const float* bbox = outs[static_cast<size_t>(idx + 3)].GetTensorData<float>();
        const float* kps = outs[static_cast<size_t>(idx + 6)].GetTensorData<float>();
        const int w = det_size / stride;
        const size_t count = outs[static_cast<size_t>(idx)].GetTensorTypeAndShapeInfo().GetElementCount();
        for (size_t i = 0; i < count; ++i) {
            if (scores[i] < thresh) continue;
            const size_t loc = i / 2;  // two anchors per location
            const float cx = static_cast<float>(static_cast<int>(loc) % w * stride);
            const float cy = static_cast<float>(static_cast<int>(loc) / w * stride);
            Cand c;
            c.score = scores[i];
            c.box[0] = (cx - bbox[i * 4 + 0] * stride) / det_scale;
            c.box[1] = (cy - bbox[i * 4 + 1] * stride) / det_scale;
            c.box[2] = (cx + bbox[i * 4 + 2] * stride) / det_scale;
            c.box[3] = (cy + bbox[i * 4 + 3] * stride) / det_scale;
            for (int k = 0; k < 5; ++k) {
                c.kps[2 * k] = (cx + kps[i * 10 + 2 * k] * stride) / det_scale;
                c.kps[2 * k + 1] = (cy + kps[i * 10 + 2 * k + 1] * stride) / det_scale;
            }
            cands.push_back(c);
        }
    }
    std::stable_sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.score > b.score; });
    std::vector<Face> faces;
    std::vector<bool> removed(cands.size(), false);
    for (size_t i = 0; i < cands.size(); ++i) {
        if (removed[i]) continue;
        const auto& a = cands[i];
        const float area_a = (a.box[2] - a.box[0] + 1) * (a.box[3] - a.box[1] + 1);
        for (size_t j = i + 1; j < cands.size(); ++j) {
            if (removed[j]) continue;
            const auto& b = cands[j];
            const float xx1 = std::max(a.box[0], b.box[0]), yy1 = std::max(a.box[1], b.box[1]);
            const float xx2 = std::min(a.box[2], b.box[2]), yy2 = std::min(a.box[3], b.box[3]);
            const float iw = std::max(0.0f, xx2 - xx1 + 1), ih = std::max(0.0f, yy2 - yy1 + 1);
            const float inter = iw * ih;
            const float area_b = (b.box[2] - b.box[0] + 1) * (b.box[3] - b.box[1] + 1);
            if (inter / (area_a + area_b - inter) > cfg_.det_nms_threshold) removed[j] = true;
        }
        Face f;
        f.tlbr = {a.box[0], a.box[1], a.box[2], a.box[3]};
        f.score = a.score;
        for (int k = 0; k < 5; ++k) f.kps[static_cast<size_t>(k)] = cv::Point2f(a.kps[2 * k], a.kps[2 * k + 1]);
        faces.push_back(std::move(f));
    }
    std::lock_guard lk(stats_mu_);
    stats_.det_calls += 1;
    stats_.det_ms += mono_ms() - t0;
    return faces;
}

void OnnxFaceEngine::embed(const cv::Mat& img, std::vector<Face>& faces) {
    if (faces.empty()) return;
    const double t0 = mono_ms();
    for (auto& f : faces) {
        cv::Mat aligned = align_face(img, f.kps, 112, 112);
        auto blob = blob_from(aligned, kRecMean, kRecStd);
        auto out = d_->run(*d_->rec, d_->rec_in, d_->rec_out, blob, {1, 3, 112, 112});
        const float* p = out[0].GetTensorData<float>();
        const size_t n = out[0].GetTensorTypeAndShapeInfo().GetElementCount();
        std::vector<float> v(p, p + n);
        double norm = 0;
        for (float x : v) norm += static_cast<double>(x) * x;
        norm = std::sqrt(norm);
        if (norm > 0)
            for (auto& x : v) x = static_cast<float>(x / norm);
        f.embedding = std::move(v);
    }
    std::lock_guard lk(stats_mu_);
    stats_.rec_calls += 1;
    stats_.rec_faces += faces.size();
    stats_.rec_ms += mono_ms() - t0;
}

EngineStats OnnxFaceEngine::stats() const {
    std::lock_guard lk(stats_mu_);
    return stats_;
}

}  // namespace vision::cpu
