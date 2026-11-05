#include "services/camera.hpp"

#include <gst/app/gstappsink.h>
#include <gst/gst.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <iostream>
#include <mutex>
#include <set>
#include <thread>
#include <tuple>

#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

#include "core/config.hpp"
#include "core/strings.hpp"
#include "models/models.hpp"
#include "services/streams.hpp"
#include "vision/byte_tracker.hpp"
#include "vision/common.hpp"
#include "vision/rtsp_capture.hpp"

namespace camera {

using json = nlohmann::json;
using Clock = std::chrono::steady_clock;

namespace {
constexpr int kConfirmHits = 2;          // a student must be recognised this many times …
constexpr double kConfirmWindow = 4.0;   // … within this many seconds before anything is recorded
constexpr double kStallSeconds = 12;     // no new frame for this long → restart the stream
constexpr int kPreviewQuality = 78;
constexpr double kPreviewMinInterval = 1.0 / 15;   // smooth live preview, capped at 15 fps
constexpr double kStaleSeconds = 3;      // self-healing source without frames this long → shown as reconnecting
// recognition on tracks (see process())
constexpr double kStrongMargin = 0.12;   // one embedding this far above the threshold names a track at once
constexpr double kVerifySlack = 0.10;    // re-check: still the same student down to threshold − slack
constexpr double kRetryUnknownS = 0.4;   // an unrecognised track (stranger, turned away) is retried this often
constexpr double kLostDrawS = 0.5;       // a recognised face hidden this long still shows (predicted box)
constexpr double kGapS = 0.3;            // hidden longer than this: the identity is checked again before it counts

double mono() { return std::chrono::duration<double>(Clock::now().time_since_epoch()).count(); }

void gst_init_once() {
    static std::once_flag once;
    std::call_once(once, [] { gst_init(nullptr, nullptr); });
}

bool is_rtsp(const std::string& url) {
    std::string l = core::lower(url);
    return core::starts_with(l, "rtsp://") || core::starts_with(l, "rtsps://");
}

bool is_network(const std::string& url) {
    std::string l = core::lower(url);
    for (const char* p : {"rtsp://", "rtsps://", "rtmp://", "http://", "https://", "udp://", "tcp://", "srt://"})
        if (core::starts_with(l, p)) return true;
    return false;
}

std::string codec_name(const std::string& factory) {
    std::string f = core::lower(factory);
    if (core::contains(f, "h264")) return "H264";
    if (core::contains(f, "h265") || core::contains(f, "hevc")) return "HEVC";
    if (core::contains(f, "jpeg") || core::contains(f, "jpg")) return "MJPEG";
    if (core::contains(f, "vp8")) return "VP8";
    if (core::contains(f, "vp9")) return "VP9";
    if (core::contains(f, "av1")) return "AV1";
    if (core::contains(f, "mpeg4")) return "MPEG4";
    return core::upper(factory);
}
}  // namespace

// ═════════════════════════════════════════════════════════════════════════════
// helpers
// ═════════════════════════════════════════════════════════════════════════════
std::string gst_version() {
    gst_init_once();
    gchar* v = gst_version_string();
    std::string s = v ? v : "";
    g_free(v);
    auto sp = s.rfind(' ');
    return sp == std::string::npos ? s : s.substr(sp + 1);
}

std::string mask_url(const std::string& url) {
    if (url.empty()) return "Local webcam (index 0)";
    auto scheme_end = url.find("://");
    if (scheme_end == std::string::npos) return url;
    size_t auth_start = scheme_end + 3;
    size_t path_start = url.find_first_of("/?#", auth_start);
    std::string netloc = url.substr(auth_start, path_start == std::string::npos ? std::string::npos : path_start - auth_start);
    auto at = netloc.rfind('@');
    if (at == std::string::npos) return url;
    std::string userinfo = netloc.substr(0, at), hostport = netloc.substr(at + 1);
    auto colon = userinfo.find(':');
    if (colon == std::string::npos) return url;   // no password
    std::string user = userinfo.substr(0, colon);
    return url.substr(0, auth_start) + user + ":•••@" + core::lower(hostport) +
           (path_start == std::string::npos ? "" : url.substr(path_start));
}

std::string explain(const std::string& text) {
    std::string t = core::lower(text);
    struct Rule {
        std::vector<const char*> keys;
        const char* msg;
    };
    static const std::vector<Rule> rules = {
        {{"401", "unauthorized", "not authorized"}, "Wrong camera username or password (401 Unauthorized)."},
        {{"404", "not found"}, "Stream path not found on the camera (404) — check the part of the URL after the IP:port."},
        {{"connection refused", "failed to connect"}, "Camera refused the connection — check the IP address and RTSP port (usually 554)."},
        {{"no route to host", "network is unreachable"}, "Camera is unreachable from this server — check the network / IP address."},
        {{"name or service not known", "failed to resolve", "temporary failure in name resolution", "could not resolve"},
         "Unknown camera host name."},
        {{"timed out", "timeout", "operation not permitted", "could not connect to server", "could not receive any", "could not receive message"},
         "No response from the camera — is it powered on and on the same network?"},
        {{"vps 0 does not exist", "pps id", "sps id"},
         "H.265 stream could not be decoded — set the camera to H.264 or use the sub-stream (subtype=1)."},
        {{"invalid data found", "could not determine type of stream", "no suitable plugins", "missing plugin", "not-negotiated"},
         "The camera sent data that could not be decoded — check the stream URL and codec."},
        {{"cannot identify device", "could not open device", "no such file or directory"},
         "No local webcam on this server — enter the camera RTSP URL."},
    };
    for (auto& r : rules)
        for (auto k : r.keys)
            if (t.find(k) != std::string::npos) return r.msg;
    std::vector<std::string> lines;
    for (auto& l : core::split(text, "\n"))
        if (!core::trim(l).empty()) lines.push_back(core::trim(l));
    return lines.empty() ? "Could not open the stream." : core::u8_take(lines.back(), 220);
}

// ═════════════════════════════════════════════════════════════════════════════
// GStreamer source:  uridecodebin / v4l2src → videoscale (chosen W×H, or ≤ max width keeping the aspect) →
//                    videoconvert → BGR → appsink (drop=true, max-buffers=1)
// ═════════════════════════════════════════════════════════════════════════════
namespace {
class GstSource : public FrameSource {
public:
    GstSource(std::string url, OutputSize size) : url_(std::move(url)), size_(size) {}
    ~GstSource() override { close(); }

    bool open(std::string& err, double timeout_s) {
        gst_init_once();
        // a chosen resolution with another aspect ratio than the camera's is letterboxed, never stretched
        std::string caps = size_.exact() ? "video/x-raw,width=" + std::to_string(size_.width) + ",height=" + std::to_string(size_.height)
                                         : "video/x-raw,width=[1," + std::to_string(size_.max_width) + "]";
        std::string scaler = "videoscale n-threads=2 add-borders=true ! " + caps +
                             ",pixel-aspect-ratio=1/1 ! videoconvert n-threads=2 ! video/x-raw,format=BGR";
        std::string desc;
        file_ = false;
        if (url_.empty()) {
            desc = "v4l2src device=/dev/video0 ! decodebin ! " + scaler;
        } else {
            std::string uri = url_;
            if (!is_network(url_) && !core::starts_with(core::lower(url_), "file://")) {
                std::error_code ec;
                std::string abs = std::filesystem::absolute(url_, ec).string();
                gchar* u = gst_filename_to_uri(abs.c_str(), nullptr);
                uri = u ? u : url_;
                g_free(u);
                file_ = true;
            } else if (core::starts_with(core::lower(url_), "file://")) {
                file_ = true;
            }
            // the URI goes in as a property (never through the parser) so passwords with special characters are safe
            desc = "uridecodebin name=src ! " + scaler;
            uri_ = uri;
        }
        desc += " ! appsink name=sink emit-signals=false max-buffers=1 drop=true sync=" + std::string(file_ ? "true" : "false");
        GError* gerr = nullptr;
        pipeline_ = gst_parse_launch(desc.c_str(), &gerr);
        if (!pipeline_ || gerr) {
            err = explain(gerr ? gerr->message : "could not build the video pipeline");
            if (gerr) g_error_free(gerr);
            return false;
        }
        if (GstElement* src = gst_bin_get_by_name(GST_BIN(pipeline_), "src")) {
            GstCaps* video_only = gst_caps_from_string("video/x-raw(ANY)");   // ignore camera audio tracks
            g_object_set(src, "uri", uri_.c_str(), "caps", video_only, "expose-all-streams", FALSE, nullptr);
            gst_caps_unref(video_only);
            g_signal_connect(src, "source-setup", G_CALLBACK(+[](GstElement*, GstElement* source, gpointer) {
                                 GstElementFactory* f = gst_element_get_factory(source);
                                 std::string name = f ? GST_OBJECT_NAME(f) : "";
                                 if (name == "rtspsrc") {
                                     gst_util_set_object_arg(G_OBJECT(source), "protocols", "tcp");
                                     g_object_set(source, "latency", 200u, "drop-on-latency", TRUE, "tcp-timeout",
                                                  static_cast<guint64>(10000000), nullptr);
                                 } else if (g_object_class_find_property(G_OBJECT_GET_CLASS(source), "timeout")) {
                                     gst_util_set_object_arg(G_OBJECT(source), "timeout", "10");
                                 }
                             }),
                             nullptr);
            gst_object_unref(src);
        }
        g_signal_connect(pipeline_, "deep-element-added", G_CALLBACK(+[](GstBin*, GstBin*, GstElement* el, gpointer self) {
                             GstElementFactory* f = gst_element_get_factory(el);
                             if (!f) return;
                             const gchar* klass = gst_element_factory_get_metadata(f, GST_ELEMENT_METADATA_KLASS);
                             if (klass && std::string(klass).find("Decoder/Video") != std::string::npos) {
                                 auto* s = static_cast<GstSource*>(self);
                                 std::lock_guard lk(s->mu_);
                                 s->decoder_ = GST_OBJECT_NAME(f);
                             }
                         }),
                         this);
        sink_ = gst_bin_get_by_name(GST_BIN(pipeline_), "sink");
        bus_ = gst_element_get_bus(pipeline_);
        if (gst_element_set_state(pipeline_, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE) {
            poll_bus(0);
            err = error_.empty() ? explain("could not start the video pipeline") : error_;
            return false;
        }
        // wait for the first frame (or a clear error)
        auto deadline = mono() + timeout_s;
        while (mono() < deadline) {
            if (!poll_bus(0)) {
                err = error_;
                return false;
            }
            GstSample* s = gst_app_sink_try_pull_sample(GST_APP_SINK(sink_), 100 * GST_MSECOND);
            if (s) {
                store(s);
                gst_sample_unref(s);
                return true;
            }
        }
        err = "No response from the camera within " + std::to_string(static_cast<int>(timeout_s)) +
              " s — check the IP address and that the camera is on.";
        return false;
    }

    bool next(cv::Mat& out, int timeout_ms) override {
        if (!poll_bus(0)) return false;
        if (pending_.empty()) {
            GstSample* s = gst_app_sink_try_pull_sample(GST_APP_SINK(sink_), static_cast<GstClockTime>(timeout_ms) * GST_MSECOND);
            if (!s) {
                if (gst_app_sink_is_eos(GST_APP_SINK(sink_)) && !file_) {
                    fail("Stream ended — reconnecting…");
                }
                return false;
            }
            store(s);
            gst_sample_unref(s);
        }
        out = pending_;
        pending_ = cv::Mat();
        return true;
    }

    bool ok() const override { return ok_; }
    std::string error() const override {
        std::lock_guard lk(mu_);
        return error_;
    }
    std::string info() const override {
        std::lock_guard lk(mu_);
        std::string codec = decoder_.empty() ? (url_.empty() ? "WEBCAM" : "VIDEO") : codec_name(decoder_);
        std::string s = codec;
        if (src_w_) s += " " + std::to_string(src_w_) + "×" + std::to_string(src_h_);
        if (w_ && (w_ != src_w_ || h_ != src_h_)) s += " → " + std::to_string(w_) + "×" + std::to_string(h_);
        return s;
    }
    cv::Size source_size() const override {
        std::lock_guard lk(mu_);
        return {src_w_, src_h_};
    }

    void close() override {
        if (pipeline_) {
            gst_element_set_state(pipeline_, GST_STATE_NULL);
            if (sink_) gst_object_unref(sink_);
            if (bus_) gst_object_unref(bus_);
            gst_object_unref(pipeline_);
            pipeline_ = nullptr;
            sink_ = nullptr;
            bus_ = nullptr;
        }
        ok_ = false;
    }

private:
    void fail(const std::string& msg) {
        std::lock_guard lk(mu_);
        if (error_.empty()) error_ = msg;
        ok_ = false;
    }

    // returns false once the pipeline has failed
    bool poll_bus(int timeout_ms) {
        if (!bus_) return ok_;
        while (GstMessage* m = gst_bus_timed_pop_filtered(bus_, static_cast<GstClockTime>(timeout_ms) * GST_MSECOND,
                                                           static_cast<GstMessageType>(GST_MESSAGE_ERROR | GST_MESSAGE_EOS))) {
            if (GST_MESSAGE_TYPE(m) == GST_MESSAGE_ERROR) {
                GError* e = nullptr;
                gchar* dbg = nullptr;
                gst_message_parse_error(m, &e, &dbg);
                std::string text = std::string(e ? e->message : "error") + "\n" + (dbg ? dbg : "");
                if (e) g_error_free(e);
                g_free(dbg);
                fail(explain(text));
            } else if (GST_MESSAGE_TYPE(m) == GST_MESSAGE_EOS) {
                if (file_) {   // video file: loop forever like ffmpeg -stream_loop -1
                    gst_element_seek_simple(pipeline_, GST_FORMAT_TIME, static_cast<GstSeekFlags>(GST_SEEK_FLAG_FLUSH | GST_SEEK_FLAG_KEY_UNIT), 0);
                } else {
                    fail("Stream ended — reconnecting…");
                }
            }
            gst_message_unref(m);
            timeout_ms = 0;
        }
        return ok_;
    }

    void store(GstSample* s) {
        GstCaps* caps = gst_sample_get_caps(s);
        GstStructure* st = gst_caps_get_structure(caps, 0);
        int w = 0, h = 0;
        gst_structure_get_int(st, "width", &w);
        gst_structure_get_int(st, "height", &h);
        GstBuffer* buf = gst_sample_get_buffer(s);
        GstMapInfo map;
        if (!w || !h || !gst_buffer_map(buf, &map, GST_MAP_READ)) return;
        size_t stride = (static_cast<size_t>(w) * 3 + 3) & ~static_cast<size_t>(3);
        if (map.size >= stride * static_cast<size_t>(h)) {
            cv::Mat view(h, w, CV_8UC3, map.data, stride);
            pending_ = view.clone();
        }
        gst_buffer_unmap(buf, &map);
        std::lock_guard lk(mu_);
        w_ = w;
        h_ = h;
        if (!src_w_) {
            // source size: the caps entering the scaler
            if (GstElement* scale = find_scaler()) {
                GstPad* pad = gst_element_get_static_pad(scale, "sink");
                if (GstCaps* c = pad ? gst_pad_get_current_caps(pad) : nullptr) {
                    GstStructure* cs = gst_caps_get_structure(c, 0);
                    gst_structure_get_int(cs, "width", &src_w_);
                    gst_structure_get_int(cs, "height", &src_h_);
                    gst_caps_unref(c);
                }
                if (pad) gst_object_unref(pad);
                gst_object_unref(scale);
            }
            if (!src_w_) {
                src_w_ = w;
                src_h_ = h;
            }
        }
    }

    GstElement* find_scaler() {
        GstIterator* it = gst_bin_iterate_elements(GST_BIN(pipeline_));
        GValue item = G_VALUE_INIT;
        GstElement* found = nullptr;
        while (gst_iterator_next(it, &item) == GST_ITERATOR_OK) {
            GstElement* el = GST_ELEMENT(g_value_get_object(&item));
            GstElementFactory* f = gst_element_get_factory(el);
            if (f && std::string(GST_OBJECT_NAME(f)) == "videoscale") {
                found = GST_ELEMENT(gst_object_ref(el));
                g_value_reset(&item);
                break;
            }
            g_value_reset(&item);
        }
        g_value_unset(&item);
        gst_iterator_free(it);
        return found;
    }

    std::string url_, uri_;
    OutputSize size_;
    bool file_ = false;
    GstElement* pipeline_ = nullptr;
    GstElement* sink_ = nullptr;
    GstBus* bus_ = nullptr;
    cv::Mat pending_;
    mutable std::mutex mu_;
    std::string error_, decoder_;
    int w_ = 0, h_ = 0, src_w_ = 0, src_h_ = 0;
    bool ok_ = true;
};

// ═════════════════════════════════════════════════════════════════════════════
// RTSP cameras: a shared vision::RtspCapture (one connection + one GPU decoder per stream, reconnects
// by itself), fitted here to the chosen resolution. The GPU already scales wide streams down to the
// target width, so the CPU usually only converts the picture.
// ═════════════════════════════════════════════════════════════════════════════
std::string codec_label(const std::string& c) {
    if (c == "H.264") return "H264";
    if (c == "H.265") return "HEVC";
    if (c.empty() || c == "Auto") return "VIDEO";
    return core::upper(c);
}

class CaptureSource : public FrameSource {
public:
    CaptureSource(std::string url, OutputSize size) : url_(std::move(url)), size_(size) {}
    ~CaptureSource() override { close(); }

    bool open(std::string& err, double timeout_s) {
        const auto& cfg = core::config();
        vision::CaptureConfig cc;
        // cam_id stays empty: the capture names itself by host + path (it may serve several slots)
        cc.url = url_;
        cc.profile = streams::is_sub_url(url_) ? "sub" : "main";
        if (cc.profile == "sub") cc.main_url = streams::urls(url_).main;
        cc.transport = cfg.rtsp_transport;
        cc.latency_ms = cfg.rtsp_latency_ms;
        cc.aspect = cfg.substream_aspect;
        cc.hw_decode = cfg.hw_decode;
        cc.gpu_max_width = size_.exact() ? size_.width : size_.max_width;
        cc.smooth_ms = cfg.live_smooth_ms;
        try {   // the codec the camera sent last time: its pipeline is tried first
            if (auto known = models::stream_info(mask_url(url_))) cc.codec_hint = known->codec;
        } catch (...) {
        }
        cap_ = vision::acquire_capture(cc);
        cap_->start();
        started_ = true;
        const double deadline = mono() + timeout_s;
        while (mono() < deadline) {
            vision::FramePacket pkt;
            if (cap_->wait_next(0, pkt, 0.2)) return true;   // a frame (possibly from a capture already running)
            // a definite answer (wrong password, unknown host) ends the attempt at once; anything else
            // (404 from a camera at its viewer limit, a reset) gets the capture's quick second try
            auto inf = cap_->info();
            const std::string e = core::lower(inf.last_error);
            const bool definite = core::contains(e, "unauthorized") || core::contains(e, "401") || core::contains(e, "resolve");
            if (!inf.last_error.empty() && inf.fail_count >= (definite ? 1 : 2)) {
                err = explain(inf.last_error);
                close();
                return false;
            }
        }
        auto inf = cap_->info();
        err = !inf.last_error.empty() ? explain(inf.last_error)
                                      : "No response from the camera within " + std::to_string(static_cast<int>(timeout_s)) +
                                            " s — check the IP address and that the camera is on.";
        close();
        return false;
    }

    bool next(cv::Mat& out, int timeout_ms) override {
        if (!cap_) return false;
        vision::FramePacket pkt;
        if (!cap_->wait_next(seq_, pkt, timeout_ms / 1000.0)) return false;
        seq_ = pkt.seq;
        out = fit(pkt.bgr);
        std::lock_guard lk(mu_);
        w_ = out.cols;
        h_ = out.rows;
        return true;
    }

    bool ok() const override { return cap_ != nullptr; }
    bool self_healing() const override { return true; }
    std::string error() const override {
        if (!cap_) return "";
        auto inf = cap_->info();
        return inf.last_error.empty() ? "" : explain(inf.last_error);
    }
    std::string info() const override {
        if (!cap_) return "";
        auto inf = cap_->info();
        std::lock_guard lk(mu_);
        const int sw = inf.native_width ? inf.native_width : inf.width, sh = inf.native_width ? inf.native_height : inf.height;
        std::string s = codec_label(inf.codec);
        if (sw) s += " " + std::to_string(sw) + "×" + std::to_string(sh);
        if (w_ && (w_ != sw || h_ != sh)) s += " → " + std::to_string(w_) + "×" + std::to_string(h_);
        if (inf.gpu) s += " · GPU";
        return s;
    }
    cv::Size source_size() const override {
        if (!cap_) return {};
        auto inf = cap_->info();
        return inf.native_width ? cv::Size(inf.native_width, inf.native_height) : cv::Size(inf.width, inf.height);
    }
    void close() override {
        if (cap_ && started_) cap_->stop();   // counted: a capture other cameras still read keeps running
        started_ = false;
        cap_.reset();
    }

private:
    // the chosen resolution: exact W×H letterboxed (never stretched), or ≤ max width on "Auto"
    cv::Mat fit(const cv::Mat& f) const {
        if (f.empty()) return f;
        if (size_.exact()) {
            if (f.cols == size_.width && f.rows == size_.height) return f;
            const double s = std::min(static_cast<double>(size_.width) / f.cols, static_cast<double>(size_.height) / f.rows);
            const int w = std::max(1, static_cast<int>(std::lround(f.cols * s))), h = std::max(1, static_cast<int>(std::lround(f.rows * s)));
            cv::Mat scaled, out;
            cv::resize(f, scaled, cv::Size(w, h), 0, 0, s < 1 ? cv::INTER_AREA : cv::INTER_LINEAR);
            const int left = (size_.width - w) / 2, top = (size_.height - h) / 2;
            cv::copyMakeBorder(scaled, out, top, size_.height - h - top, left, size_.width - w - left, cv::BORDER_CONSTANT,
                               cv::Scalar(0, 0, 0));
            return out;
        }
        if (f.cols <= size_.max_width) return f;   // shared, read-only: never drawn on
        cv::Mat out;
        cv::resize(f, out, cv::Size(size_.max_width, static_cast<int>(std::lround(f.rows * static_cast<double>(size_.max_width) / f.cols))),
                   0, 0, cv::INTER_AREA);
        return out;
    }

    std::string url_;
    OutputSize size_;
    std::shared_ptr<vision::RtspCapture> cap_;
    bool started_ = false;
    std::uint64_t seq_ = 0;
    mutable std::mutex mu_;
    int w_ = 0, h_ = 0;
};

std::mutex g_factory_mu;
SourceFactory g_factory;
}  // namespace

void set_source_factory(SourceFactory f) {
    std::lock_guard lk(g_factory_mu);
    g_factory = std::move(f);
}

std::unique_ptr<FrameSource> open_source(const std::string& url, const OutputSize& size, std::string& error) {
    {
        std::lock_guard lk(g_factory_mu);
        if (g_factory) return g_factory(url, size, error);
    }
    if (is_rtsp(url)) {
        auto s = std::make_unique<CaptureSource>(url, size);
        if (!s->open(error, 30.0)) return nullptr;
        return s;
    }
    auto s = std::make_unique<GstSource>(url, size);
    if (!s->open(error, is_network(url) ? 25.0 : 10.0)) return nullptr;
    return s;
}

json test_url(const std::string& url, const OutputSize& size, int timeout_s) {
    json result = {{"ok", false}, {"msg", "No answer within " + std::to_string(timeout_s) + " s."}};
    auto done = std::make_shared<std::atomic<bool>>(false);
    auto res = std::make_shared<json>(result);
    auto mu = std::make_shared<std::mutex>();
    auto cv = std::make_shared<std::condition_variable>();
    std::thread([url, size, done, res, mu, cv] {
        std::string err;
        auto src = open_source(url, size, err);
        json r;
        if (!src) {
            r = {{"ok", false}, {"msg", err.empty() ? "Could not open the stream." : err}};
        } else {
            cv::Mat f;
            bool got = false;
            for (int i = 0; i < 50 && !got && src->ok(); ++i) got = src->next(f, 100) || !f.empty();
            if (got || src->ok()) {
                std::string info = src->info();
                cv::Size native = src->source_size();
                if (native.width <= 0 && !f.empty()) native = f.size();
                auto words = core::split_ws(info);
                r = {{"ok", true}, {"msg", "Connected — receiving video (" + info + ")."}, {"width", native.width},
                     {"height", native.height}, {"codec", words.empty() ? "" : words[0]}};
            } else r = {{"ok", false}, {"msg", src->error().empty() ? "Camera answered but sent no video. Check the stream path." : src->error()}};
            src->close();
        }
        std::lock_guard lk(*mu);
        *res = r;
        done->store(true);
        cv->notify_all();
    }).detach();
    std::unique_lock lk(*mu);
    cv->wait_for(lk, std::chrono::seconds(timeout_s), [&] { return done->load(); });
    return *res;
}

// ═════════════════════════════════════════════════════════════════════════════
// Session
// ═════════════════════════════════════════════════════════════════════════════
struct Overlay {
    cv::Rect box;
    cv::Scalar color;
    std::string text;
};

struct Session::Impl {
    Options opt;
    // grabber
    std::mutex frame_mu;
    cv::Mat frame;
    int64_t frame_id = 0;
    double frame_at = 0;
    std::atomic<bool> running{true};
    std::string grab_state = "connecting";   // connecting / live / reconnecting / error / stopped
    std::string grab_error, info;
    bool ever_connected = false;
    int reconnects = 0;
    std::unique_ptr<FrameSource> src;
    std::mutex src_mu;
    bool force_reconnect = false;
    // recognition
    std::shared_ptr<face::Gallery> gallery;
    int64_t gallery_ver = -1;
    bool gallery_loaded = false;
    std::optional<Epoch> epoch;
    std::string error;
    std::deque<json> events;
    struct Sightings {                        // per student: recent sightings → confirmed events
        std::deque<double> hits;
        double last = 0;
        int visit = 0;
        double cool = 0;
    };
    std::map<int64_t, Sightings> seen;
    std::set<std::tuple<int64_t, std::string, int>> fired;
    std::map<int64_t, std::string> last_kind;
    std::set<int64_t> pending_rearm;          // filled by other threads, applied by the recognition thread
    // face tracking (recognition thread only): every face keeps its track, the identity lives on the track
    struct Identity {
        int64_t user_id = 0;                  // 0 = not recognised (yet)
        double score = 0;                     // similarity of `feat` to that student
        std::vector<float> feat;              // the track's embeddings aggregated (unit length)
        int n_emb = 0;
        int mismatches = 0;                   // re-checks in a row that looked like someone else
        double next_embed = 0;                // when this track wants ArcFace again
        bool gap = false;                     // hidden since its last check: re-check before it counts again
    };
    std::unique_ptr<vision::ByteTracker> tracker;
    std::map<int, Identity> ids;              // by track id
    std::vector<Overlay> overlays;
    int faces_in_view = 0, tracks_in_view = 0, identified = 0;
    uint64_t embeds = 0;
    std::deque<double> ticks;
    // preview
    std::mutex jpeg_mu;
    std::shared_ptr<const std::string> jpeg;
    int64_t jpeg_src_id = -1, jpeg_seq = 0;
    double jpeg_at = 0;
    // threads
    std::mutex state_mu;
    std::condition_variable done_cv;
    int threads_alive = 0;
    std::atomic<int>* saved = nullptr;
};

namespace {
void set_grab(Session::Impl& d, const std::string& state, const std::string& err) {
    std::lock_guard lk(d.state_mu);
    d.grab_state = state;
    d.grab_error = err;
}

void grabber_loop(std::shared_ptr<Session::Impl> d) {
    double delay = 2;
    while (d->running) {
        std::string err;
        auto src = open_source(d->opt.url, {d->opt.max_width, d->opt.width, d->opt.height}, err);
        if (!d->running) {
            if (src) src->close();
            break;
        }
        if (!src) {
            if (!d->ever_connected) {   // wrong URL / camera off: report it, don't loop
                set_grab(*d, "error", err);
                d->running = false;
                break;
            }
            set_grab(*d, "reconnecting", err);
            for (double t = 0; t < delay && d->running; t += 0.1) std::this_thread::sleep_for(std::chrono::milliseconds(100));
            delay = std::min(delay * 2, 30.0);
            continue;
        }
        {
            std::lock_guard lk(d->state_mu);
            d->info = src->info();
            d->grab_state = "live";
            d->grab_error.clear();
            d->ever_connected = true;
        }
        if (d->opt.on_source) {
            cv::Size native = src->source_size();
            if (native.width > 0) try {
                    d->opt.on_source(native.width, native.height, src->info());
                } catch (const std::exception& e) {
                    std::cerr << "[camera " << d->opt.key << "] " << e.what() << std::endl;
                }
        }
        delay = 2;
        {
            std::lock_guard lk(d->src_mu);
            d->force_reconnect = false;
        }
        double last_frame = mono();
        bool stale = false;
        while (d->running) {
            {
                std::lock_guard lk(d->src_mu);
                if (d->force_reconnect) break;
            }
            cv::Mat f;
            if (src->next(f, 200)) {
                last_frame = mono();
                if (stale) {   // a self-healing source is back
                    stale = false;
                    set_grab(*d, "live", "");
                }
                bool exact = d->opt.width > 0 && d->opt.height > 0;
                if (!exact && f.cols > d->opt.max_width) {   // safety net when the scaler could not apply
                    int h = static_cast<int>(std::round(f.rows * static_cast<double>(d->opt.max_width) / f.cols));
                    cv::resize(f, f, cv::Size(d->opt.max_width, h), 0, 0, cv::INTER_AREA);
                }
                {
                    std::lock_guard lk(d->frame_mu);
                    d->frame = f;
                    d->frame_at = mono();
                    ++d->frame_id;
                }
                std::string info = src->info();
                std::lock_guard lk2(d->state_mu);   // never hold frame_mu and state_mu together
                d->info = info;
                continue;
            }
            if (!src->ok()) break;
            if (src->self_healing()) {   // the capture reconnects by itself: report it, keep waiting
                if (!stale && mono() - last_frame > kStaleSeconds) {
                    stale = true;
                    ++d->reconnects;
                    std::string e = src->error();
                    set_grab(*d, "reconnecting", e.empty() ? "Stream interrupted — reconnecting…" : e);
                } else if (stale) {
                    std::string e = src->error();
                    if (!e.empty()) set_grab(*d, "reconnecting", e);
                }
                continue;
            }
            if (mono() - last_frame > kStallSeconds) break;   // watchdog: stream froze without an error
        }
        std::string last = src->error();
        src->close();
        if (d->running) {
            ++d->reconnects;
            set_grab(*d, "reconnecting", last.empty() ? "Stream interrupted — reconnecting…" : last);
            std::this_thread::sleep_for(std::chrono::seconds(1));
        }
    }
    std::lock_guard lk(d->state_mu);
    if (d->grab_state != "error") d->grab_state = "stopped";
}

std::string first_word(const std::string& s) {
    auto parts = core::split_ws(s);
    return parts.empty() ? "" : parts[0];
}

void sighting(Session::Impl& d, const face::Entry& hit, double sim, double now) {
    auto& tr = d.seen[hit.user_id];
    if (d.opt.rearm_seconds > 0 && tr.last > 0 && now - tr.last > d.opt.rearm_seconds) tr.visit += 1;   // left and came back
    tr.last = now;
    tr.hits.push_back(now);
    while (tr.hits.size() > 12) tr.hits.pop_front();
    int recent = 0;
    for (double t : tr.hits) recent += (now - t <= kConfirmWindow);
    if (recent < kConfirmHits || now < tr.cool) return;
    std::string epoch_key = d.epoch ? d.epoch->first.iso() + "|" + d.epoch->second : "";
    auto key = std::make_tuple(hit.user_id, epoch_key, tr.visit);
    if (d.fired.count(key)) return;
    d.fired.insert(key);
    DetEvent det;
    det.user_id = hit.user_id;
    det.student_id = hit.student_id;
    det.name = hit.name;
    det.meal_id = hit.meal_id;
    det.confidence = std::round(sim * 1000.0) / 1000.0;
    det.at = core::real_now();
    det.epoch = d.epoch;
    EventResult out{"Recognised", "ok", false};
    try {
        if (d.opt.on_event) out = d.opt.on_event(det);
    } catch (const std::exception& e) {
        d.fired.erase(key);   // retry after a short pause (e.g. database busy)
        tr.cool = now + 5;
        out = {std::string("Not saved: ") + e.what(), "bad", false};
        std::cerr << "[camera " << d.opt.key << "] " << e.what() << std::endl;
    }
    d.last_kind[hit.user_id] = out.kind;
    if (out.saved) ++*d.saved;
    json ev = {{"user_id", det.user_id}, {"student_id", det.student_id}, {"name", det.name}, {"meal_id", det.meal_id},
               {"confidence", det.confidence}, {"time", core::strftime(det.at, "%H:%M:%S")}, {"result", out.result},
               {"kind", out.kind}, {"saved", out.saved}};
    std::lock_guard lk(d.state_mu);
    d.events.push_front(ev);
    while (d.events.size() > 80) d.events.pop_back();
}

// Running mean of the first embeddings, then an exponential moving average (recent views count more),
// kept at unit length so it can be matched like a single embedding.
void blend(Session::Impl::Identity& id, const std::vector<float>& e) {
    if (id.feat.size() != e.size()) {
        id.feat = e;
        id.n_emb = 1;
        return;
    }
    const float w = id.n_emb < 10 ? 1.0f / static_cast<float>(id.n_emb + 1) : 0.1f;
    double norm = 0.0;
    for (size_t k = 0; k < e.size(); ++k) {
        id.feat[k] = (1.0f - w) * id.feat[k] + w * e[k];
        norm += static_cast<double>(id.feat[k]) * id.feat[k];
    }
    const float inv = norm > 0.0 ? static_cast<float>(1.0 / std::sqrt(norm)) : 0.0f;
    for (float& v : id.feat) v *= inv;
    id.n_emb += 1;
}

// A new embedding of track `tid`: confirm its student, or find out who it is.
void identify(Session::Impl& d, int tid, const std::vector<float>& emb, double now, bool small_face) {
    const auto& g = *d.gallery;
    const double thr = d.opt.threshold;
    const double reverify = core::config().track_reverify_s;
    auto& id = d.ids[tid];
    if (id.user_id) {
        // re-check: is the face on this track still that student?
        const int idx = g.index_of(id.user_id);
        if (idx >= 0 && g.similarity(idx, emb) >= thr - kVerifySlack) {
            id.mismatches = 0;
            id.gap = false;
            blend(id, emb);
            id.score = g.similarity(idx, id.feat);
            id.next_embed = now + reverify;
            return;
        }
        auto r = g.rank(emb);
        if (idx >= 0 && (r.index < 0 || r.index == idx || r.best < thr || ++id.mismatches < 2)) {
            // a poor view (turned, blurred), or the first doubt: look again soon, keep the name
            id.next_embed = now + (id.mismatches ? 0.0 : reverify / 2.0);
            return;
        }
        id = Session::Impl::Identity();   // clearly someone else twice in a row (tracks swapped in a crowd): start over
    }
    // not recognised yet: aggregate the track's views and match the aggregate
    blend(id, emb);
    auto r = g.rank(id.feat);
    const double margin = small_face ? face::kSmallFaceMargin : face::kMargin;
    const bool sure = r.index >= 0 && r.best >= thr && r.best - r.second >= margin && (id.n_emb >= 2 || r.best >= thr + kStrongMargin);
    if (!sure) {
        id.next_embed = now + (id.n_emb < 3 ? 0.0 : kRetryUnknownS);
        return;
    }
    const int64_t uid = g.entry(r.index).user_id;
    // one face per student per camera: the better match keeps the name, the other looks again
    for (auto& [other_tid, other] : d.ids) {
        if (other_tid == tid || other.user_id != uid) continue;
        if (other.score >= r.best) {
            id.next_embed = now + kRetryUnknownS;
            return;
        }
        other = Session::Impl::Identity();
    }
    id.user_id = uid;
    id.score = r.best;
    id.mismatches = 0;
    id.gap = false;
    id.next_embed = now + reverify;
}

void process(Session::Impl& d, const cv::Mat& img) {
    {
        std::lock_guard lk(d.state_mu);
        for (int64_t uid : d.pending_rearm) {   // passing the other gate camera starts a new passage
            auto it = d.seen.find(uid);
            if (it != d.seen.end()) {
                it->second.visit += 1;
                it->second.hits.clear();
            }
        }
        d.pending_rearm.clear();
    }
    auto eng = face::engine();
    if (!eng) {   // shown as a warning in the status (engine failed to load)
        std::lock_guard lk(d.state_mu);
        d.overlays.clear();
        d.faces_in_view = 0;
        return;
    }
    const auto& cfg = core::config();
    const float high = static_cast<float>(cfg.det_score_threshold);
    const float low = static_cast<float>(std::min(cfg.det_score_threshold, cfg.det_low_threshold));
    if (!d.tracker) {
        vision::TrackerParams tp;
        tp.high_thresh = tp.new_track_thresh = high;
        tp.low_thresh = low;
        tp.lost_keep_s = cfg.track_lost_s;
        d.tracker = std::make_unique<vision::ByteTracker>(tp);
    }

    // 1) detection on the NPU — the weak faces too: they keep a turned or blurred face on its track
    std::vector<vision::Face> faces = eng->detect(img, low, d.opt.det_size);
    const double now = mono();
    std::vector<vision::TrackDet> tds;
    tds.reserve(faces.size());
    int n_faces = 0;
    for (const auto& f : faces) {
        tds.push_back({f.tlbr, f.score});
        n_faces += f.score >= high;
    }
    // 2) ByteTrack: identities live on tracks and end with them
    const std::vector<vision::TrackOut> tracks = d.tracker->update(tds, now);
    {
        std::map<int, Session::Impl::Identity> alive;
        for (const auto& t : tracks) {
            auto it = d.ids.find(t.id);
            if (it == d.ids.end()) continue;
            if (t.det < 0 && it->second.user_id && now - t.last_seen > kGapS) it->second.gap = true;   // hidden: re-check first
            alive.emplace(t.id, std::move(it->second));
        }
        d.ids.swap(alive);
    }
    // 3) ArcFace only where it is needed: confirmed tracks seen clearly now that are not recognised yet
    //    (first), were hidden since their last check, or are due for their periodic re-check
    struct Pick {
        size_t ti;
        bool known;
        double due;
    };
    std::vector<Pick> picks;
    if (d.gallery && d.gallery->size() > 0) {
        for (size_t i = 0; i < tracks.size(); ++i) {
            const auto& t = tracks[i];
            if (t.det < 0 || !t.activated) continue;
            const auto& f = faces[static_cast<size_t>(t.det)];
            if (f.score < high || f.width() < face::kMinFacePx) continue;
            auto& id = d.ids[t.id];
            if (id.gap) id.next_embed = std::min(id.next_embed, now);
            if (now >= id.next_embed) picks.push_back({i, id.user_id != 0 && !id.gap, id.next_embed});
        }
    }
    std::sort(picks.begin(), picks.end(), [](const Pick& a, const Pick& b) { return a.known != b.known ? !a.known : a.due < b.due; });
    const size_t budget = static_cast<size_t>(std::max(1, cfg.max_embed_per_frame));
    if (picks.size() > budget) picks.resize(budget);
    std::vector<vision::Face> batch;
    batch.reserve(picks.size());
    for (const auto& p : picks) batch.push_back(faces[static_cast<size_t>(tracks[p.ti].det)]);
    if (!batch.empty()) {
        eng->embed(img, batch);
        for (size_t k = 0; k < batch.size(); ++k) {
            if (batch[k].embedding.size() != 512) continue;
            identify(d, tracks[picks[k].ti].id, batch[k].embedding, now, batch[k].width() < face::kSmallFacePx);
        }
    }
    // 4) sightings of the recognised faces seen in this frame, and the live boxes
    std::vector<Overlay> ov;
    int n_tracks = 0, n_known = 0;
    for (const auto& t : tracks) {
        auto it = d.ids.find(t.id);
        const Session::Impl::Identity* id = it == d.ids.end() ? nullptr : &it->second;
        // the name is shown while the face is briefly hidden; it only counts again once re-checked
        const int idx = id && id->user_id && d.gallery ? d.gallery->index_of(id->user_id) : -1;
        const bool verified = idx >= 0 && !id->gap;
        const bool seen = t.det >= 0;
        if (!t.lost) {
            ++n_tracks;
            n_known += verified;
        }
        if (seen && verified) sighting(d, d.gallery->entry(idx), id->score, now);
        if (!seen && !(t.activated && idx >= 0 && now - t.last_seen <= kLostDrawS)) continue;
        cv::Rect box(static_cast<int>(t.tlbr[0]), static_cast<int>(t.tlbr[1]), static_cast<int>(t.tlbr[2] - t.tlbr[0]),
                     static_cast<int>(t.tlbr[3] - t.tlbr[1]));
        Overlay o{box, cv::Scalar(60, 60, 200), "Unknown"};
        if (idx >= 0) {
            const auto& hit = d.gallery->entry(idx);
            std::string kind = d.last_kind.count(hit.user_id) ? d.last_kind[hit.user_id] : "";
            o.color = kind == "bad" ? cv::Scalar(40, 40, 230) : cv::Scalar(0, 200, 0);
            o.text = hit.meal_id + " " + first_word(hit.name) + " " + core::fixed(id->score, 2) + (kind == "bad" ? " NO MEAL" : "");
        } else if (seen && faces[static_cast<size_t>(t.det)].width() < face::kMinFacePx) {
            o = {box, cv::Scalar(0, 190, 255), "too far"};
        }
        ov.push_back(o);
    }
    std::lock_guard lk(d.state_mu);
    d.overlays = std::move(ov);
    d.faces_in_view = n_faces;
    d.tracks_in_view = n_tracks;
    d.identified = n_known;
    d.embeds += batch.size();
}

void recognition_loop(std::shared_ptr<Session::Impl> d) {
    try {
        d->gallery_ver = face::gallery_version();
        auto g = d->opt.gallery_fn ? d->opt.gallery_fn() : std::make_shared<face::Gallery>();
        {
            std::lock_guard lk(d->state_mu);
            d->gallery = g;
            d->gallery_loaded = true;
        }
        int64_t last_id = 0;
        int failures = 0;
        vision::LogThrottle err_log(10.0);
        double last_ver_check = mono(), epoch_at = 0;
        const double stats_every = core::config().camera_stats_log_s;
        double stats_at = mono();
        uint64_t stats_frames = 0, stats_embeds = 0;
        double min_dt = 1.0 / std::max(1, core::config().camera_max_fps);
        while (d->running) {
            {
                std::lock_guard lk(d->state_mu);
                if (d->grab_state == "error") {
                    d->error = d->grab_error;
                    break;
                }
            }
            double now = mono();
            if (now - last_ver_check > 10) {
                last_ver_check = now;
                if (face::gallery_version() != d->gallery_ver) {
                    d->gallery_ver = face::gallery_version();
                    auto ng = d->opt.gallery_fn ? d->opt.gallery_fn() : std::make_shared<face::Gallery>();
                    std::lock_guard lk(d->state_mu);
                    d->gallery = ng;
                }
            }
            if (d->opt.epoch_fn && now - epoch_at > 5) {
                epoch_at = now;
                try {
                    auto e = d->opt.epoch_fn();
                    std::lock_guard lk(d->state_mu);
                    d->epoch = e;
                } catch (const std::exception& e) {
                    std::cerr << "[camera " << d->opt.key << "] epoch error: " << e.what() << std::endl;
                }
            }
            cv::Mat frame;
            int64_t fid;
            {
                std::lock_guard lk(d->frame_mu);
                frame = d->frame;
                fid = d->frame_id;
            }
            if (frame.empty() || fid == last_id) {
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
                continue;
            }
            last_id = fid;
            double t0 = mono();
            try {
                process(*d, frame);
                failures = 0;
            } catch (const std::exception& ex) {   // one bad frame (NPU busy, odd image) must not end the camera
                if (++failures >= 50) throw;
                if (err_log.allow()) std::cerr << "[camera " << d->opt.key << "] recognition: " << ex.what() << std::endl;
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
            {
                std::lock_guard lk(d->state_mu);
                d->ticks.push_back(mono());
                while (d->ticks.size() > 20) d->ticks.pop_front();
            }
            if (stats_frames++ == 0) stats_at = t0;   // a window starts with its first frame (not at a slow connect)
            if (stats_every > 0 && mono() - stats_at >= stats_every) {   // one line per camera for log-based monitoring
                std::string info, state = "live";
                int faces, tracks, known;
                uint64_t embeds;
                {
                    std::lock_guard lk(d->state_mu);
                    info = d->info;
                    faces = d->faces_in_view;
                    tracks = d->tracks_in_view;
                    known = d->identified;
                    embeds = d->embeds;
                    if (d->grab_state != "live") state = d->grab_state;
                }
                const double span = mono() - stats_at;
                std::cerr << "[camera " << d->opt.key << "] " << state << " · " << info << " · recognition "
                          << core::fixed(stats_frames / span, 1) << " fps · faces " << faces << " · tracks " << tracks
                          << " (" << known << " known) · ArcFace " << core::fixed((embeds - stats_embeds) / span, 1)
                          << "/s · saved " << d->saved->load() << std::endl;
                stats_at = mono();
                stats_frames = 0;
                stats_embeds = embeds;
            }
            double dt = mono() - t0;
            if (dt < min_dt) std::this_thread::sleep_for(std::chrono::duration<double>(min_dt - dt));
        }
    } catch (const std::exception& ex) {
        std::lock_guard lk(d->state_mu);
        d->error = std::string("Runtime error: ") + ex.what();
        std::cerr << "[camera " << d->opt.key << "] " << ex.what() << std::endl;
    }
    d->running = false;
}

cv::Mat placeholder(const std::vector<std::string>& lines, cv::Scalar color) {
    cv::Mat img(360, 640, CV_8UC3, cv::Scalar(18, 18, 18));
    int y = std::max(90, 170 - static_cast<int>(lines.size()) * 14);
    for (size_t i = 0; i < lines.size(); ++i) {
        cv::putText(img, lines[i], cv::Point(28, y), cv::FONT_HERSHEY_SIMPLEX, i == 0 ? 0.8 : 0.5,
                    i == 0 ? color : cv::Scalar(175, 175, 175), i == 0 ? 2 : 1, cv::LINE_AA);
        y += i == 0 ? 36 : 24;
    }
    return img;
}

std::vector<std::string> wrap(const std::string& text, size_t width = 60) {
    std::vector<std::string> lines;
    std::string cur;
    for (auto& w : core::split_ws(text)) {
        if (cur.size() + w.size() + 1 > width) {
            lines.push_back(cur);
            cur = w;
        } else {
            cur = core::trim(cur + " " + w);
        }
    }
    if (!cur.empty()) lines.push_back(cur);
    return lines;
}

std::string encode(const cv::Mat& img, int quality) {
    std::vector<uchar> buf;
    cv::imencode(".jpg", img, buf, {cv::IMWRITE_JPEG_QUALITY, quality});
    return std::string(buf.begin(), buf.end());
}
}  // namespace

Session::Session(Options o) : opt_(std::move(o)), d_(std::make_unique<Impl>()), started_at_(core::real_now()) {
    d_->opt = opt_;
    d_->saved = &saved_;
}

Session::~Session() {
    d_->running = false;
    join(5);
}

void Session::begin() {
    // threads keep the shared state alive; `Impl` is owned by the session but threads only touch it
    // while the session object exists (stop() + join() before destruction).
    auto self = shared_from_this();
    if (!opt_.config_error.empty()) {   // misconfigured slot: report it, never open the camera
        std::lock_guard lk(d_->state_mu);
        d_->grab_state = "error";
        d_->grab_error = d_->error = opt_.config_error;
        d_->running = false;
        return;
    }
    {
        std::lock_guard lk(d_->state_mu);
        d_->threads_alive = 2;
    }
    auto finish = [this] {
        std::lock_guard lk(d_->state_mu);
        --d_->threads_alive;
        d_->done_cv.notify_all();
    };
    std::shared_ptr<Impl> d(self, d_.get());
    std::thread([d, finish] {
        grabber_loop(d);
        finish();
    }).detach();
    std::thread([d, finish] {
        recognition_loop(d);
        finish();
    }).detach();
}

void Session::stop() { d_->running = false; }

void Session::join(double timeout_s) {
    std::unique_lock lk(d_->state_mu);
    d_->done_cv.wait_for(lk, std::chrono::duration<double>(timeout_s), [&] { return d_->threads_alive == 0; });
}

bool Session::alive() const {
    std::lock_guard lk(d_->state_mu);
    return d_->running && d_->threads_alive > 0;
}

std::string Session::error() const {
    std::lock_guard lk(d_->state_mu);
    return d_->error;
}

std::string Session::grab_error() const {
    std::lock_guard lk(d_->state_mu);
    return d_->grab_error;
}

std::string Session::state() const {
    std::lock_guard lk(d_->state_mu);
    if (!d_->error.empty() || d_->grab_state == "error") return "error";
    if (!d_->running) return "stopped";
    if (d_->grab_state == "connecting") return "connecting";
    if (!d_->gallery_loaded) return "loading";
    if (d_->grab_state == "reconnecting") return "reconnecting";
    return "live";
}

void Session::rearm_student(int64_t uid) {
    std::lock_guard lk(d_->state_mu);   // applied by the recognition thread before its next pass
    d_->pending_rearm.insert(uid);
}

std::pair<std::shared_ptr<const std::string>, int64_t> Session::jpeg() {
    cv::Mat frame;
    int64_t fid;
    {
        std::lock_guard lk(d_->frame_mu);
        frame = d_->frame;
        fid = d_->frame_id;
    }
    std::lock_guard jl(d_->jpeg_mu);
    double now = mono();
    if (!frame.empty() && fid != d_->jpeg_src_id && now - d_->jpeg_at >= kPreviewMinInterval) {
        cv::Mat img = frame.clone();
        std::vector<Overlay> ov;
        std::optional<Epoch> epoch;
        {
            std::lock_guard lk(d_->state_mu);
            ov = d_->overlays;
            epoch = d_->epoch;
        }
        // labels sized for the frame so they stay readable when the feed is shown small
        double fs = std::max(0.6, img.cols / 1000.0);
        int th = std::max(1, static_cast<int>(std::round(fs * 1.6)));
        int lw = std::max(2, img.cols / 480);
        for (auto& o : ov) {
            cv::rectangle(img, o.box, o.color, lw);
            int base = 0;
            cv::Size ts = cv::getTextSize(o.text, cv::FONT_HERSHEY_SIMPLEX, fs * 0.7, th, &base);
            int pad = static_cast<int>(6 * fs);
            int top = std::max(o.box.y - ts.height - 2 * pad, 0);
            cv::rectangle(img, cv::Point(o.box.x, top), cv::Point(o.box.x + ts.width + 2 * pad, top + ts.height + 2 * pad), o.color, -1);
            cv::putText(img, o.text, cv::Point(o.box.x + pad, top + ts.height + pad), cv::FONT_HERSHEY_SIMPLEX, fs * 0.7,
                        cv::Scalar(255, 255, 255), th, cv::LINE_AA);
        }
        std::string head = opt_.label + " | " + core::strftime(core::real_now(), "%H:%M:%S");
        if (opt_.epoch_label) head += " | " + opt_.epoch_label(epoch);
        int base = 0;
        cv::Size ts = cv::getTextSize(head, cv::FONT_HERSHEY_SIMPLEX, fs * 0.8, th, &base);
        int pad = static_cast<int>(8 * fs);
        cv::rectangle(img, cv::Point(0, 0), cv::Point(ts.width + 2 * pad, ts.height + 2 * pad), cv::Scalar(20, 20, 20), -1);
        cv::putText(img, head, cv::Point(pad, ts.height + pad), cv::FONT_HERSHEY_SIMPLEX, fs * 0.8, cv::Scalar(80, 230, 255), th, cv::LINE_AA);
        d_->jpeg = std::make_shared<const std::string>(encode(img, kPreviewQuality));
        d_->jpeg_src_id = fid;
        d_->jpeg_at = now;
        ++d_->jpeg_seq;
    }
    return {d_->jpeg, d_->jpeg_seq};
}

json Session::status() const {
    std::string st = state();
    json frame_age = nullptr;
    {
        std::lock_guard fl(d_->frame_mu);
        if (d_->frame_at > 0) frame_age = std::round((mono() - d_->frame_at) * 10.0) / 10.0;
    }
    bool engine_failed = false;
    std::string engine_error, device;
    if (st == "live") {
        engine_failed = !face::load();
        auto es = face::engine_status();
        engine_error = es.error;
        device = es.gpu;
    }
    std::lock_guard lk(d_->state_mu);
    std::string warn;
    if (engine_failed)
        warn = "Face engine failed to load: " + (engine_error.empty() ? std::string("unknown error") : engine_error);
    else if (st == "live" && d_->gallery && d_->gallery->size() == 0)
        warn = "No student face photos found for this hall — nobody can be recognised yet.";
    double fps = 0;
    if (d_->ticks.size() > 2 && d_->ticks.back() > d_->ticks.front())
        fps = std::round((static_cast<double>(d_->ticks.size()) - 1) / (d_->ticks.back() - d_->ticks.front()) * 10.0) / 10.0;
    std::string err = !d_->error.empty() ? d_->error : ((st == "error" || st == "reconnecting") ? d_->grab_error : "");
    json dets = json::array();
    for (size_t i = 0; i < d_->events.size() && i < 50; ++i) dets.push_back(d_->events[i]);
    return {{"running", d_->running.load()},
            {"state", st},
            {"connecting", st == "connecting" || st == "loading"},
            {"error", err.empty() ? json(nullptr) : json(err)},
            {"warning", warn.empty() ? json(nullptr) : json(warn)},
            {"source", mask_url(opt_.url)},
            {"info", d_->info},
            {"gallery", d_->gallery ? static_cast<int64_t>(d_->gallery->size()) : 0},
            {"fps", fps},
            {"faces", d_->faces_in_view},
            {"tracks", d_->tracks_in_view},
            {"identified", d_->identified},
            {"embeddings", d_->embeds},
            {"engine", device.empty() ? json(nullptr) : json(device)},
            {"saved", saved_.load()},
            {"auto", opt_.auto_start},
            {"reconnects", d_->reconnects},
            {"started_at", core::strftime(started_at_, "%I:%M %p")},
            {"frame_age", frame_age},
            {"detections", dets}};
}

// ═════════════════════════════════════════════════════════════════════════════
// registry
// ═════════════════════════════════════════════════════════════════════════════
namespace {
std::mutex g_mu;
std::map<std::string, std::shared_ptr<Session>> g_sessions;
std::deque<std::shared_ptr<Session>> g_retired;   // stopped sessions whose threads may still be finishing
}  // namespace

std::shared_ptr<Session> get(const std::string& key) {
    std::lock_guard lk(g_mu);
    auto it = g_sessions.find(key);
    return it == g_sessions.end() ? nullptr : it->second;
}

std::map<std::string, std::shared_ptr<Session>> sessions() {
    std::lock_guard lk(g_mu);
    return g_sessions;
}

std::vector<std::string> running_keys() {
    std::vector<std::string> out;
    for (auto& [k, s] : sessions())
        if (s->alive()) out.push_back(k);
    return out;
}

std::pair<std::shared_ptr<Session>, bool> start(Options opts) {
    std::shared_ptr<Session> s;
    {
        std::lock_guard lk(g_mu);
        auto it = g_sessions.find(opts.key);
        if (it != g_sessions.end()) {
            if (it->second->alive()) return {it->second, false};
            it->second->stop();
            g_retired.push_back(it->second);
            while (g_retired.size() > 50) g_retired.pop_front();
        }
        s = std::make_shared<Session>(opts);
        g_sessions[opts.key] = s;
    }
    s->begin();
    return {s, true};
}

std::shared_ptr<Session> stop(const std::string& key, double wait_s) {
    std::shared_ptr<Session> s;
    {
        std::lock_guard lk(g_mu);
        auto it = g_sessions.find(key);
        if (it == g_sessions.end()) return nullptr;
        s = it->second;
        g_sessions.erase(it);
        g_retired.push_back(s);
        while (g_retired.size() > 50) g_retired.pop_front();
    }
    s->stop();
    s->join(wait_s);   // let the current recognition pass finish
    return s;
}

void stop_all() {
    std::vector<std::shared_ptr<Session>> all;
    {
        std::lock_guard lk(g_mu);
        for (auto& [_, s] : g_sessions) all.push_back(s);
        for (auto& s : g_retired) all.push_back(s);
        g_sessions.clear();
    }
    for (auto& s : all) s->stop();
    for (auto& s : all) s->join(5);
}

void rearm(const std::string& key, int64_t uid) {
    if (auto s = get(key)) s->rearm_student(uid);
}

http::StreamFn mjpeg(const std::string& key) {
    return [key](const std::function<bool(const char*, size_t)>& write) {
        auto part = [&](const std::string& jpg) {
            std::string head = "--frame\r\nContent-Type: image/jpeg\r\nContent-Length: " + std::to_string(jpg.size()) + "\r\n\r\n";
            return write(head.data(), head.size()) && write(jpg.data(), jpg.size()) && write("\r\n", 2);
        };
        int64_t last_seq = -1;
        double last_sent = 0;
        while (true) {
            auto s = get(key);
            if (!s) break;
            std::string st = s->state();
            if (st != "live") {
                std::vector<std::string> msg;
                if (st == "error") {
                    msg = {"CAMERA ERROR"};
                    auto e = s->error().empty() ? s->grab_error() : s->error();
                    for (auto& l : wrap(e)) msg.push_back(l);
                } else if (st == "stopped") msg = {"Camera stopped"};
                else if (st == "connecting") msg = {"Connecting to camera...", core::u8_take(s->source(), 70)};
                else if (st == "loading") msg = {"Loading student faces...", "first start can take a minute"};
                else {
                    msg = {"Reconnecting..."};
                    for (auto& l : wrap(s->grab_error())) msg.push_back(l);
                }
                if (!part(encode(placeholder(msg, st == "error" ? cv::Scalar(60, 60, 230) : cv::Scalar(0, 200, 230)), 90))) break;
                if (st == "error" || st == "stopped") {
                    std::this_thread::sleep_for(std::chrono::milliseconds(1500));
                    if (!s->alive()) break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(500));
                last_seq = -1;
                continue;
            }
            auto [jpg, seq] = s->jpeg();
            if (jpg && (seq != last_seq || mono() - last_sent > 2)) {
                if (!part(*jpg)) break;
                last_seq = seq;
                last_sent = mono();
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
        }
    };
}

}  // namespace camera
