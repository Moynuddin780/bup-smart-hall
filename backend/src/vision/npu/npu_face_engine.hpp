// SCRFD-10G detection + ArcFace recognition on the DeepX DX-M1 NPU (DXRT).
//
// Thread-safe: any number of camera workers call detect()/embed() at once. Every face of a frame
// is submitted with RunAsync before any Wait, so the faces are recognised in parallel on the NPU
// cores instead of one after another; detection calls of different cameras land on different cores.
#pragma once
#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

// DXRT >= 3.4 ships the single-header C++ API (dxrt_api.h became an obsolete alias of it);
// DXRT <= 3.3 only has dxrt_api.h. Both expose the same dxrt:: classes used here.
#if __has_include(<dxrt/dxrt_cxx_api.h>)
#include <dxrt/dxrt_cxx_api.h>
#else
#include <dxrt/dxrt_api.h>
#endif

#include "vision/face_backend.hpp"
#include "vision/npu/scrfd_factories.hpp"

namespace vision::npu {

class NpuFaceEngine final : public FaceEngine {
public:
    explicit NpuFaceEngine(const EngineConfig& cfg);
    ~NpuFaceEngine() override;
    NpuFaceEngine(const NpuFaceEngine&) = delete;
    NpuFaceEngine& operator=(const NpuFaceEngine&) = delete;

    std::vector<Face> detect(const cv::Mat& bgr, float min_score, int det_size_hint = 0) override;
    void embed(const cv::Mat& bgr, std::vector<Face>& faces) override;

    std::string backend() const override { return "npu"; }
    std::string device() const override;
    std::string model_id() const override;
    std::string summary() const override;
    int embedding_dim() const override { return emb_dim_; }
    EngineStats stats() const override;

private:
    using EnginePtr = std::unique_ptr<dxrt::InferenceEngine>;
    /// "auto" = one NPU_ALL engine per model (DXRT spreads jobs over the 3 cores). When dxrtd refuses
    /// NPU_ALL — it does while another process holds 3 distinct core bindings (DXRT BoundManager allows
    /// at most 3 bound types per device) — it opens one engine per core and spreads the work itself.
    static std::vector<EnginePtr> open_pool(const std::string& path, const std::string& what, const std::string& bound,
                                            std::vector<std::string>& granted);
    static void parse_nhwc_uint8(dxrt::InferenceEngine& ie, const std::string& what, int& w, int& h, std::size_t& bytes);
    static void copy_input(const cv::Mat& pre, std::vector<uint8_t>& buf, const char* what);
    static std::string join(const std::vector<std::string>& v);

    EngineConfig cfg_;
    ScrfdFactory det_factory_;
    ArcFaceFactory rec_factory_;
    std::vector<std::string> det_bounds_, rec_bounds_;
    std::vector<EnginePtr> det_pool_, rec_pool_;
    std::atomic<std::uint32_t> det_rr_{0}, rec_rr_{0};
    dxapp::PreprocessorPtr det_pre_, rec_pre_;
    dxapp::PostprocessorPtr<dxapp::FaceDetectionResult> det_post_;
    dxapp::PostprocessorPtr<dxapp::EmbeddingResult> rec_post_;
    int det_w_{0}, det_h_{0}, rec_w_{0}, rec_h_{0}, emb_dim_{0};
    std::size_t det_in_bytes_{0}, rec_in_bytes_{0};

    mutable std::mutex stats_mu_;
    EngineStats stats_;
};

}  // namespace vision::npu
