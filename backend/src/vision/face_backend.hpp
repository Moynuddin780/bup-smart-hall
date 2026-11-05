// Face detection + recognition engine interface, and the factory that picks the hardware.
//
//   NpuFaceEngine   DeepX DX-M1 NPU (DXRT): SCRFD-10G 640x640 + ArcFace w600k_r50 (.dxnn)   ← production
//   OnnxFaceEngine  CPU (ONNX Runtime):     InsightFace buffalo_l det_10g + w600k_r50 (.onnx) ← fallback
//
// Both are thread-safe: every camera worker calls detect()/embed() on the one shared engine.
// detect() returns boxes + landmarks only; embed() runs ArcFace for a batch of faces of one frame
// (on the NPU all faces of the batch run concurrently on the NPU cores).
#pragma once
#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <opencv2/core.hpp>

#include "vision/face_align.hpp"

namespace vision {

struct Face {
    std::array<float, 4> tlbr{};   ///< x1, y1, x2, y2 in source-image pixels
    float score{0.0f};             ///< detection confidence
    Landmarks5 kps{};              ///< 5-point landmarks in source-image pixels
    std::vector<float> embedding;  ///< L2-normalised ArcFace feature; empty until embed()
    float width() const { return tlbr[2] - tlbr[0]; }
    float height() const { return tlbr[3] - tlbr[1]; }
};

struct EngineStats {
    std::uint64_t det_calls{0};
    std::uint64_t rec_calls{0};    ///< embed() calls (one per batch)
    std::uint64_t rec_faces{0};    ///< embeddings produced
    double det_ms{0.0};            ///< summed inference wall time
    double rec_ms{0.0};
};

class FaceEngine {
public:
    virtual ~FaceEngine() = default;

    /// Faces scoring >= min_score (never below the engine's lowest decode threshold).
    /// det_size_hint: detector input size for engines with a dynamic input (CPU); the NPU model
    /// has a fixed input and ignores it (0 = engine default).
    virtual std::vector<Face> detect(const cv::Mat& bgr, float min_score, int det_size_hint = 0) = 0;
    /// ArcFace embeddings for `faces` (aligned on the full-resolution source image).
    virtual void embed(const cv::Mat& bgr, std::vector<Face>& faces) = 0;

    virtual std::string backend() const = 0;     ///< "npu" | "cpu"
    virtual std::string device() const = 0;      ///< human readable: "DeepX DX-M1 NPU (cores: all)"
    virtual std::string model_id() const = 0;    ///< identifies the recognition model (embedding caches)
    virtual std::string summary() const = 0;     ///< one line for logs / status pages
    virtual int embedding_dim() const = 0;
    virtual EngineStats stats() const = 0;
};

struct EngineConfig {
    std::string backend{"auto"};         ///< auto | npu | cpu
    // NPU (DXRT)
    std::string det_model_path;          ///< SCRFD .dxnn
    std::string rec_model_path;          ///< ArcFace .dxnn
    std::string npu_bound{"auto"};       ///< auto | all | 0 | 1 | 2 | 01 | 12 | 02
    // CPU (ONNX Runtime)
    std::string onnx_dir;                ///< folder with det_10g.onnx + w600k_r50.onnx
    int onnx_threads{0};                 ///< intra-op threads (0 = ONNX Runtime default)
    // both
    float det_score_threshold{0.5f};     ///< a face
    float det_low_threshold{0.3f};       ///< weaker detections, only to keep tracks alive
    float det_nms_threshold{0.4f};
};

/// Which engines this binary was built with ("npu", "cpu").
std::vector<std::string> compiled_backends();
/// The DX-M1 device node is present (driver loaded).
bool npu_device_present();

/// Opens the engine EngineConfig::backend asks for. "auto" = the NPU when the binary has DXRT,
/// the device exists and the .dxnn models are present, otherwise the CPU engine. Throws with a
/// readable reason when nothing can be opened.
std::unique_ptr<FaceEngine> open_engine(const EngineConfig& cfg);

}  // namespace vision
