// Test hooks — registered only when SMARTHALL_TESTING=1 (never in production).
//   POST /__test__/clock          {"now": "2026-10-10T13:15:00"} | {"now": null}
//   POST /__test__/camera-source  {"script": [{"image": "/path.jpg" | null, "repeat": 15}, …]} | {"error": "…"} | {}
//   GET  /__test__/camera-source  what the last camera opened: {"url", "max_width", "width", "height"}
//   POST /__test__/gate-rearm     {"seconds": 2}
//   POST /__test__/supervise      run one supervisor pass
//   GET  /__test__/billing?hall=&month=   billing.compute as JSON
#include <chrono>
#include <mutex>
#include <thread>

#include <opencv2/imgproc.hpp>

#include "routes/routes.hpp"
#include "services/billing.hpp"
#include "services/camera.hpp"
#include "services/images.hpp"
#include "services/pipelines.hpp"

namespace routes {

using namespace app;

namespace {
// replays the scripted frames (960 px wide), scaled like GStreamer would scale the camera
class FakeSource : public camera::FrameSource {
public:
    FakeSource(std::vector<cv::Mat> frames, const camera::OutputSize& size) : frames_(std::move(frames)) {
        if (frames_.empty()) return;
        native_ = frames_[0].size();
        if (size.exact())
            for (auto& f : frames_) cv::resize(f, f, cv::Size(size.width, size.height), 0, 0, cv::INTER_AREA);
        out_ = frames_[0].size();
    }
    bool next(cv::Mat& out, int) override {
        std::this_thread::sleep_for(std::chrono::milliseconds(40));
        if (!open_ || frames_.empty()) return false;
        out = frames_[i_++ % frames_.size()];
        return true;
    }
    bool ok() const override { return open_; }
    std::string error() const override { return ""; }
    std::string info() const override {
        std::string s = "TEST " + std::to_string(native_.width) + "×" + std::to_string(native_.height);
        return out_ == native_ ? s : s + " → " + std::to_string(out_.width) + "×" + std::to_string(out_.height);
    }
    cv::Size source_size() const override { return native_; }
    void close() override { open_ = false; }

private:
    std::vector<cv::Mat> frames_;
    cv::Size native_, out_;
    size_t i_ = 0;
    bool open_ = true;
};

std::map<std::string, pipelines::Backoff> g_sup_state;
std::mutex g_opened_mu;
json g_opened = nullptr;

void opened(const std::string& url, const camera::OutputSize& size) {
    std::lock_guard lk(g_opened_mu);
    g_opened = {{"url", url}, {"max_width", size.max_width}, {"width", size.width}, {"height", size.height}};
}
}  // namespace

void register_testing(App& a) {
    a.route("testing.clock", "/__test__/clock", POST, nullptr, [](Ctx& c) {
        auto j = c.req.get_json().value_or(json::object());
        if (j.contains("now") && j["now"].is_string()) core::set_fake_now(core::DateTime::parse(j["now"].get<std::string>()));
        else core::set_fake_now(std::nullopt);
        return Response::json({{"ok", true}, {"now", core::now().iso()}});
    }, true);

    a.route("testing.camera_source", "/__test__/camera-source", GET_POST, nullptr, [](Ctx& c) {
        if (c.req.method == "GET") {
            std::lock_guard lk(g_opened_mu);
            return Response::json(g_opened);
        }
        auto j = c.req.get_json().value_or(json::object());
        if (j.contains("error") && j["error"].is_string()) {
            std::string msg = j["error"].get<std::string>();
            camera::set_source_factory([msg](const std::string& url, const camera::OutputSize& size,
                                             std::string& err) -> std::unique_ptr<camera::FrameSource> {
                opened(url, size);
                err = msg;
                return nullptr;
            });
        } else if (j.contains("script") && j["script"].is_array()) {
            std::vector<cv::Mat> frames;
            for (auto& step : j["script"]) {
                cv::Mat f;
                if (step.contains("image") && step["image"].is_string()) {
                    auto img = images::read(step["image"].get<std::string>());
                    if (!img) return Response::json({{"ok", false}, {"msg", "cannot read image"}}, 400);
                    cv::resize(*img, f, cv::Size(960, static_cast<int>(img->rows * 960.0 / img->cols)));
                } else {
                    f = cv::Mat(540, 960, CV_8UC3, cv::Scalar(90, 90, 90));
                }
                int n = step.value("repeat", 1);
                for (int i = 0; i < n; ++i) frames.push_back(f);
            }
            camera::set_source_factory([frames](const std::string& url, const camera::OutputSize& size,
                                                std::string&) -> std::unique_ptr<camera::FrameSource> {
                opened(url, size);
                return std::make_unique<FakeSource>(frames, size);   // resizing gives each source its own pixels
            });
        } else {
            camera::set_source_factory(nullptr);
        }
        return Response::json({{"ok", true}});
    }, true);

    a.route("testing.gate_rearm", "/__test__/gate-rearm", POST, nullptr, [](Ctx& c) {
        auto j = c.req.get_json().value_or(json::object());
        pipelines::set_gate_rearm_seconds(j.value("seconds", -1));
        return Response::json({{"ok", true}});
    }, true);

    a.route("testing.supervise", "/__test__/supervise", POST, nullptr, [](Ctx&) {
        pipelines::supervise_once(g_sup_state);
        json running = json::object();
        for (auto& [k, s] : camera::sessions()) running[k] = {{"auto", s->auto_start()}, {"alive", s->alive()}};
        return Response::json({{"ok", true}, {"sessions", running}});
    }, true);

    a.route("testing.billing", "/__test__/billing", GET, nullptr, [](Ctx& c) {
        auto data = billing::compute(c.req.args.get("hall", "male"), billing::parse_month(c.req.args.get("month")));
        json rows = json::object();
        for (auto& r : data.rows)
            rows[r.profile.student_id] = {{"meals", r.meals}, {"total", r.total}, {"paid", r.paid}, {"due", r.due}};
        json days = json::array();
        for (auto& d : data.days) {
            json m = json::object();
            for (auto& [k, cell] : d.meals) m[k] = {{"count", cell.count}, {"rate", cell.rate ? json(*cell.rate) : json(nullptr)}};
            days.push_back({{"date", d.date.iso()}, {"meals", m}});
        }
        return Response::json({{"rows", rows}, {"days", days}, {"cost_total", data.summary.cost_total}, {"closed", data.closed}});
    });
}

}  // namespace routes
