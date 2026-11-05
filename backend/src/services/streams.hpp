// Main / sub stream of an IP camera, and the inference resolutions offered for a stream.
//
//   Hikvision   …/Streaming/Channels/101            ↔ …/102
//   Dahua/Imou  …/cam/realmonitor?channel=1&subtype=0 ↔ …&subtype=1
//   Uniview     …/media/video1  ↔ …/media/video2      …/unicast/c1/s0/live ↔ …/s1/live
//   Reolink     …/h264Preview_01_main ↔ …_sub         Milesight / old Hikvision  …/main ↔ …/sub
//   Generic     …/stream0 ↔ …/stream1,  …/stream1 ↔ …/stream2,  …/11 ↔ …/12,  ch01_0 ↔ ch01_1
//
// Either URL of the pair may be given. An unknown pattern gives sub = "" (the admin types it).
#pragma once
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace streams {

struct Urls {
    std::string main, sub;
};
Urls urls(const std::string& url);
bool is_sub_url(const std::string& url);   // the URL itself is a camera's sub-stream

// "1920x1080" → {1920, 1080}; anything else (incl. "" = auto) → nullopt
std::optional<std::pair<int, int>> parse_resolution(const std::string& s);
std::string format(int w, int h);   // "1920x1080"

// Sizes offered for a stream whose camera sends w×h: the native size first, then common
// smaller sizes with the same aspect ratio (largest first).
struct Choice {
    int w = 0, h = 0;
    std::string label;   // "1280×720 · 720p"
};
std::vector<Choice> choices(int w, int h);

}  // namespace streams
