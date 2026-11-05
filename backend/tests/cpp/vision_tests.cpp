// Unit tests of the vision layer that need neither a camera nor the NPU:
// Hungarian assignment, ByteTrack identity keeping, ArcFace alignment maths.
//
//   cmake --build backend/build --target vision_tests && ctest --test-dir backend/build
#include <cmath>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

#include "vision/byte_tracker.hpp"
#include "vision/face_align.hpp"

namespace {
int g_failed = 0, g_run = 0, g_failed_tests = 0;

void check(bool ok, const std::string& what) {
    if (!ok) {
        std::fprintf(stderr, "  FAIL: %s\n", what.c_str());
        ++g_failed;
    }
}

void run(const char* name, const std::function<void()>& fn) {
    ++g_run;
    const int before = g_failed;
    fn();
    g_failed_tests += g_failed != before;
    std::printf("%s %s\n", g_failed == before ? "ok  " : "FAIL", name);
}

vision::TrackDet box(float x, float y, float w, float h, float score = 0.9f) { return {{x, y, x + w, y + h}, score}; }

const vision::TrackOut* find(const std::vector<vision::TrackOut>& v, int det) {
    for (const auto& t : v)
        if (t.det == det) return &t;
    return nullptr;
}
}  // namespace

int main() {
    run("linear_assignment picks the cheapest pairs", [] {
        auto m = vision::linear_assignment({{0.1f, 0.9f}, {0.8f, 0.2f}}, 0.5f);
        check(m.size() == 2 && m[0] == 0 && m[1] == 1, "diagonal assignment");
    });
    run("linear_assignment respects the cost limit", [] {
        auto m = vision::linear_assignment({{0.9f}}, 0.5f);
        check(m.size() == 1 && m[0] == -1, "a pair over the limit is never made");
        auto e = vision::linear_assignment({}, 0.5f);
        check(e.empty(), "empty problem");
    });
    run("linear_assignment with more columns than rows", [] {
        auto m = vision::linear_assignment({{0.7f, 0.1f, 0.4f}}, 0.8f);
        check(m.size() == 1 && m[0] == 1, "best column chosen");
    });

    run("ByteTrack keeps one id for a moving face", [] {
        vision::ByteTracker bt;
        int id = -1;
        for (int i = 0; i < 20; ++i) {
            auto out = bt.update({box(100.0f + 4 * i, 100, 80, 100)}, i * 0.1);
            const auto* t = find(out, 0);
            check(t != nullptr, "face matched in frame " + std::to_string(i));
            if (!t) return;
            if (i == 0) id = t->id;
            check(t->id == id, "same id in frame " + std::to_string(i));
        }
    });
    run("ByteTrack gives a briefly hidden face its old track back", [] {
        vision::TrackerParams p;
        p.lost_keep_s = 2.0;
        vision::ByteTracker bt(p);
        int id = -1;
        for (int i = 0; i < 5; ++i) id = find(bt.update({box(200, 200, 80, 100)}, i * 0.1), 0)->id;
        for (int i = 5; i < 10; ++i) bt.update({}, i * 0.1);   // hidden for 0.5 s
        auto out = bt.update({box(204, 200, 80, 100)}, 1.0);
        const auto* t = find(out, 0);
        check(t && t->id == id, "re-found with its old id");
    });
    run("ByteTrack forgets a track after lost_keep_s", [] {
        vision::TrackerParams p;
        p.lost_keep_s = 0.5;
        vision::ByteTracker bt(p);
        int id = -1;
        for (int i = 0; i < 5; ++i) id = find(bt.update({box(200, 200, 80, 100)}, i * 0.1), 0)->id;
        for (int i = 5; i < 20; ++i) bt.update({}, i * 0.1);   // hidden for 1.5 s
        bt.update({box(200, 200, 80, 100)}, 2.0);
        auto out = bt.update({box(200, 200, 80, 100)}, 2.1);
        const auto* t = find(out, 0);
        check(t && t->id != id, "a new track after the old one expired");
    });
    run("ByteTrack: weak detections extend tracks but never start one", [] {
        vision::ByteTracker bt;
        int id = find(bt.update({box(50, 50, 60, 80)}, 0.0), 0)->id;
        auto out = bt.update({box(52, 50, 60, 80, 0.35f)}, 0.1);   // turned face, low score
        const auto* t = find(out, 0);
        check(t && t->id == id, "low-score detection kept the track");
        vision::ByteTracker fresh;
        fresh.update({}, 0.0);
        auto none = fresh.update({box(300, 300, 60, 80, 0.35f)}, 0.1);
        check(none.empty(), "no track from a weak detection alone");
    });
    run("ByteTrack keeps two faces apart", [] {
        vision::ByteTracker bt;
        int a = -1, b = -1;
        for (int i = 0; i < 10; ++i) {
            auto out = bt.update({box(100.0f + 3 * i, 100, 80, 100), box(500.0f - 3 * i, 120, 80, 100)}, i * 0.1);
            const auto *ta = find(out, 0), *tb = find(out, 1);
            check(ta && tb, "both matched");
            if (!ta || !tb) return;
            if (i == 0) {
                a = ta->id;
                b = tb->id;
            }
            check(ta->id == a && tb->id == b && a != b, "ids stay with their faces");
        }
    });

    run("align_face: template landmarks give the identity warp", [] {
        const auto& t = vision::arcface_template_112();
        cv::Mat M = vision::umeyama_similarity(t, t);
        check(std::abs(M.at<double>(0, 0) - 1) < 1e-6 && std::abs(M.at<double>(1, 1) - 1) < 1e-6 &&
                  std::abs(M.at<double>(0, 2)) < 1e-6 && std::abs(M.at<double>(1, 2)) < 1e-6,
              "M = [I | 0]");
    });
    run("align_face: recovers a known similarity transform", [] {
        const auto& t = vision::arcface_template_112();
        const double s = 2.5, a = 0.3, tx = 400, ty = 250;
        vision::Landmarks5 src;
        for (size_t i = 0; i < 5; ++i)   // src = similarity^-1(template): a face 2.5x larger, rotated, shifted
            src[i] = cv::Point2f(static_cast<float>(s * (std::cos(a) * t[i].x - std::sin(a) * t[i].y) + tx),
                                 static_cast<float>(s * (std::sin(a) * t[i].x + std::cos(a) * t[i].y) + ty));
        cv::Mat M = vision::umeyama_similarity(src, t);
        double err = 0;
        for (size_t i = 0; i < 5; ++i) {
            const double x = M.at<double>(0, 0) * src[i].x + M.at<double>(0, 1) * src[i].y + M.at<double>(0, 2);
            const double y = M.at<double>(1, 0) * src[i].x + M.at<double>(1, 1) * src[i].y + M.at<double>(1, 2);
            err = std::max(err, std::hypot(x - t[i].x, y - t[i].y));
        }
        check(err < 1e-3, "landmarks land on the template (max error " + std::to_string(err) + " px)");
        cv::Mat img(720, 1280, CV_8UC3, cv::Scalar(10, 20, 30));
        cv::Mat crop = vision::align_face(img, src);
        check(crop.cols == 112 && crop.rows == 112 && crop.type() == CV_8UC3, "112x112 BGR crop");
    });

    std::printf("%d/%d tests passed\n", g_run - g_failed_tests, g_run);
    return g_failed ? 1 : 0;
}
