// Face recognition service: the shared face engine (DeepX NPU, or the CPU fallback — see
// vision/face_backend.hpp), per-student face templates and the per-hall gallery.
//
// A student's template is the mean ArcFace embedding of up to 10 of their photos, cached next to the
// photos (embedding.npy + embedding.sig). The signature covers the photos AND the recognition model,
// so switching the model (or editing photos) rebuilds the templates automatically.
#pragma once
#include <array>
#include <atomic>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <opencv2/core.hpp>

#include "vision/face_backend.hpp"

namespace face {

constexpr int kMinFacePx = 20;            // narrower faces are too small to identify at all
constexpr int kSmallFacePx = 40;          // below this, demand a clearer lead over the 2nd-best student
constexpr double kMargin = 0.08;          // best match must beat the 2nd best by this much …
constexpr double kSmallFaceMargin = 0.15; // … or by this much for small (far-away) faces

struct EngineStatus {
    bool available = false;               // an engine can run here (hardware/runtime + models present)
    bool loaded = false;
    std::string gpu = "CPU";              // compute device shown on the status pages
    std::string backend;                  // "npu" | "cpu" | "" (none)
    std::string model;                    // one-line model summary once loaded
    std::string error;
};
EngineStatus engine_status();
bool load();                              // opens the engine once; false if unavailable
void shutdown();                          // releases the engine before exit (call at the end of main)
std::shared_ptr<vision::FaceEngine> engine();   // the shared engine (loads on first use), nullptr if unavailable
double threshold();                       // similarity threshold: SIM_THRESHOLD, or the model's tuned default

struct Face {
    cv::Rect2f bbox;
    float score = 0;
    std::array<cv::Point2f, 5> kps{};
    bool too_small = false;
    std::vector<float> embedding;         // L2-normalised, empty when not computed
};
// detect + embed every face that is large enough (enrollment, tools). det_size: CPU detector input.
std::vector<Face> detect(const cv::Mat& bgr, int det_size);

int64_t gallery_version();
void invalidate();                        // photos / students changed → cameras reload

std::optional<std::vector<float>> student_embedding(const std::string& folder, int max_images = 10);
void warm_student_async(const std::string& folder);
void warm_all_async();                    // build every missing template in the background

struct Entry {
    int64_t user_id = 0;
    std::string student_id, name, meal_id;
};
class Gallery {
public:
    void add(Entry e, const std::vector<float>& emb);
    size_t size() const { return entries_.size(); }
    const Entry& entry(int i) const { return entries_[static_cast<size_t>(i)]; }
    int index_of(int64_t user_id) const;  // -1 if not in this gallery

    struct Ranked {
        int index = -1;                   // best student, -1 when the gallery is empty
        double best = -2, second = -1;    // similarities of the best and the runner-up
    };
    Ranked rank(const std::vector<float>& emb) const;
    double similarity(int index, const std::vector<float>& emb) const;
    // (entry or nullptr, best similarity); a hit must pass the threshold AND beat the runner-up by `margin`
    std::pair<const Entry*, double> match(const std::vector<float>& emb, double threshold, double margin) const;

private:
    std::vector<Entry> entries_;
    std::vector<float> matrix_;           // N × 512
};
// active students of a hall (cached per hall until the next invalidate())
std::shared_ptr<Gallery> build_gallery(const std::string& hall);

}  // namespace face
