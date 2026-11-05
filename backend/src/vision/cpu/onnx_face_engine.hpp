// InsightFace buffalo_l (SCRFD det_10g + ArcFace w600k_r50) on ONNX Runtime — the CPU fallback for
// machines without the DX-M1 NPU (development PCs, CI). Same pre-processing as InsightFace's Python
// package; the detector input size is dynamic (det_size_hint, default 640).
#pragma once
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "vision/face_backend.hpp"

namespace vision::cpu {

class OnnxFaceEngine final : public FaceEngine {
public:
    explicit OnnxFaceEngine(const EngineConfig& cfg);
    ~OnnxFaceEngine() override;

    std::vector<Face> detect(const cv::Mat& bgr, float min_score, int det_size_hint = 0) override;
    void embed(const cv::Mat& bgr, std::vector<Face>& faces) override;

    std::string backend() const override { return "cpu"; }
    std::string device() const override { return "CPU (ONNX Runtime)"; }
    std::string model_id() const override { return "onnx:w600k_r50"; }
    std::string summary() const override;
    int embedding_dim() const override { return 512; }
    EngineStats stats() const override;

    /// Both model files exist in `dir`.
    static bool models_present(const std::string& dir);

private:
    struct Impl;
    std::unique_ptr<Impl> d_;
    EngineConfig cfg_;
    mutable std::mutex stats_mu_;
    EngineStats stats_;
};

}  // namespace vision::cpu
