#include "vision/face_backend.hpp"

#include <filesystem>
#include <stdexcept>

#include "vision/common.hpp"
#if SMARTHALL_WITH_DXRT
#include "vision/npu/npu_face_engine.hpp"
#endif
#if SMARTHALL_WITH_ONNXRUNTIME
#include "vision/cpu/onnx_face_engine.hpp"
#endif

namespace vision {

namespace {
bool file_ok(const std::string& p) {
    std::error_code ec;
    return !p.empty() && std::filesystem::is_regular_file(p, ec) && std::filesystem::file_size(p, ec) > 0;
}

std::unique_ptr<FaceEngine> open_npu(const EngineConfig& cfg) {
#if SMARTHALL_WITH_DXRT
    if (!npu_device_present()) throw std::runtime_error("DX-M1 NPU device /dev/dxrt0 not found (driver not loaded, or not passed to the container)");
    for (const auto* p : {&cfg.det_model_path, &cfg.rec_model_path})
        if (!file_ok(*p)) throw std::runtime_error("NPU model " + (p->empty() ? std::string("(not set)") : *p) + " not found");
    return std::make_unique<npu::NpuFaceEngine>(cfg);
#else
    (void)cfg;
    throw std::runtime_error("this build has no DeepX NPU support (configure with -DSMARTHALL_WITH_DXRT=ON)");
#endif
}

std::unique_ptr<FaceEngine> open_cpu(const EngineConfig& cfg) {
#if SMARTHALL_WITH_ONNXRUNTIME
    return std::make_unique<cpu::OnnxFaceEngine>(cfg);
#else
    (void)cfg;
    throw std::runtime_error("this build has no CPU face engine (configure with -DSMARTHALL_WITH_ONNXRUNTIME=ON)");
#endif
}
}  // namespace

std::vector<std::string> compiled_backends() {
    std::vector<std::string> v;
#if SMARTHALL_WITH_DXRT
    v.emplace_back("npu");
#endif
#if SMARTHALL_WITH_ONNXRUNTIME
    v.emplace_back("cpu");
#endif
    return v;
}

bool npu_device_present() {
    std::error_code ec;
    return std::filesystem::exists("/dev/dxrt0", ec);
}

std::unique_ptr<FaceEngine> open_engine(const EngineConfig& cfg) {
    if (cfg.backend == "npu") return open_npu(cfg);
    if (cfg.backend == "cpu") return open_cpu(cfg);
    if (cfg.backend != "auto") throw std::invalid_argument("FACE_BACKEND must be auto, npu or cpu (got '" + cfg.backend + "')");
    std::string npu_error;
    try {
        return open_npu(cfg);
    } catch (const std::exception& e) {
        npu_error = e.what();
    }
    try {
        auto engine = open_cpu(cfg);
        log(LogLevel::Warn, "NPU not used (" + npu_error + ") — running face recognition on the CPU");
        return engine;
    } catch (const std::exception& e) {
        throw std::runtime_error("no face engine available — NPU: " + npu_error + "; CPU: " + e.what());
    }
}

}  // namespace vision
