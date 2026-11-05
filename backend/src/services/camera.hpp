// Live camera pipeline — gate entry/exit and dining-hall cameras.
//
//   rtsp:// ──► vision::RtspCapture (one shared connection per stream, Intel VA-API GPU decoding with a
//               persistent decoder, link-scaled timeouts, key-frame gate after packet loss, newest frame only)
//   files, webcam, http ──► GStreamer uridecodebin / v4l2src
//                  → scaled to the chosen resolution (letterboxed) — or ≤ max width on "Auto"
//                                        │
//                  recognition thread (≤ CAMERA_MAX_FPS):
//                    SCRFD on the NPU → ByteTrack (every face keeps its track and its identity)
//                    → ArcFace only for new / due tracks (batched on the NPU cores)
//                    → identity from the track's aggregated embeddings → confirm (2 sightings)
//                                        │
//                  on_event() writes to the database immediately
//                  (gate: movement log · dining: visit + meal ON/OFF check)
//
//   The MJPEG preview is encoded from the live frames (not only the analysed ones), with the
//   latest boxes drawn on top — so the picture stays smooth while recognition runs at its own pace.
//
// A blank URL means the server's local webcam. Sessions reconnect by themselves when a stream
// drops; "Always on" cameras are (re)started by the supervisor in pipelines.cpp.
#pragma once
#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <json.hpp>
#include <opencv2/core.hpp>

#include "core/datetime.hpp"
#include "http/http.hpp"
#include "services/face.hpp"

namespace camera {

std::string gst_version();
std::string mask_url(const std::string& url);       // hide the password
std::string explain(const std::string& error_text);  // stream errors → advice an admin can act on

// Size of the frames a source delivers: exactly width×height when both are set (the admin picked a
// resolution), otherwise the camera's own size scaled down to ≤ max_width.
struct OutputSize {
    int max_width = 1280;
    int width = 0, height = 0;
    bool exact() const { return width > 0 && height > 0; }
};

// {"ok", "msg"} + on success {"width", "height", "codec"} = what the camera itself sends
nlohmann::json test_url(const std::string& url, const OutputSize& size, int timeout_s = 30);

// A source of frames. The default is GStreamer; tests can plug in a fake one.
class FrameSource {
public:
    virtual ~FrameSource() = default;
    // Wait up to timeout_ms for a frame newer than the last one returned. false = no frame (yet).
    virtual bool next(cv::Mat& out, int timeout_ms) = 0;
    virtual bool ok() const = 0;                  // false once the stream has failed / ended
    virtual std::string error() const = 0;        // last error, already explained
    virtual std::string info() const = 0;         // "H264 1920×1080 → 1280×720"
    virtual cv::Size source_size() const { return {}; }   // what the camera sends, before scaling (0×0 = unknown)
    // true: the source reconnects by itself (RTSP capture) — a pause in frames is not a reason to reopen it
    virtual bool self_healing() const { return false; }
    virtual void close() = 0;
};
using SourceFactory = std::function<std::unique_ptr<FrameSource>(const std::string& url, const OutputSize& size, std::string& error)>;
void set_source_factory(SourceFactory f);         // nullptr → GStreamer
std::unique_ptr<FrameSource> open_source(const std::string& url, const OutputSize& size, std::string& error);

using Epoch = std::pair<core::Date, std::string>;   // (date, meal) — meal "" = outside meal time
struct DetEvent {
    int64_t user_id = 0;
    std::string student_id, name, meal_id;
    double confidence = 0;
    core::DateTime at;
    std::optional<Epoch> epoch;
};
struct EventResult {
    std::string result, kind;   // kind: ok / bad / warn / muted
    bool saved = false;
};

struct Options {
    std::string key, hall, slot, url, label;
    std::function<std::shared_ptr<face::Gallery>()> gallery_fn;
    std::function<EventResult(const DetEvent&)> on_event;
    double threshold = 0.45;    // similarity threshold (face::threshold())
    int det_size = 320;         // detector input on the CPU engine (the NPU model is fixed at 640×640)
    std::function<std::optional<Epoch>()> epoch_fn;
    std::function<std::string(const std::optional<Epoch>&)> epoch_label;
    int rearm_seconds = 0;      // gate: unseen this long → a new passage
    bool auto_start = false;
    std::string started_by;
    int max_width = 1280;
    int width = 0, height = 0;  // chosen inference resolution (0 = auto: ≤ max_width)
    // called once per connection with the camera's own size and the source info (e.g. to remember it)
    std::function<void(int w, int h, const std::string& info)> on_source;
    // set when the slot must not run as configured: the session starts in the "error" state with this text
    std::string config_error;
};

class Session;
std::shared_ptr<Session> get(const std::string& key);
std::map<std::string, std::shared_ptr<Session>> sessions();
std::vector<std::string> running_keys();
std::pair<std::shared_ptr<Session>, bool> start(Options opts);   // (session, created)
std::shared_ptr<Session> stop(const std::string& key, double wait_s = 3.0);
void stop_all();
void rearm(const std::string& key, int64_t user_id);
http::StreamFn mjpeg(const std::string& key);

class Session : public std::enable_shared_from_this<Session> {
public:
    explicit Session(Options o);
    ~Session();
    void begin();
    void stop();
    void join(double timeout_s);
    bool alive() const;
    std::string state() const;      // live / connecting / loading / reconnecting / error / stopped
    nlohmann::json status() const;
    std::string source() const { return mask_url(opt_.url); }
    // newest preview JPEG and its sequence number
    std::pair<std::shared_ptr<const std::string>, int64_t> jpeg();
    void rearm_student(int64_t user_id);
    int saved() const { return saved_.load(); }
    bool auto_start() const { return opt_.auto_start; }
    const std::string& started_by() const { return opt_.started_by; }
    const std::string& key() const { return opt_.key; }
    core::DateTime started_at() const { return started_at_; }
    std::string error() const;
    std::string grab_error() const;

    struct Impl;   // shared with the worker threads (defined in camera.cpp)

private:
    Options opt_;
    std::unique_ptr<Impl> d_;
    std::atomic<int> saved_{0};
    core::DateTime started_at_;
    friend http::StreamFn mjpeg(const std::string& key);
};

}  // namespace camera
