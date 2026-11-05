#include "services/streams.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <functional>
#include <map>
#include <regex>

#include "core/strings.hpp"

namespace streams {

namespace {
// where the path starts (after scheme://user:pass@host:port); 0 for a file path
size_t path_start(const std::string& url) {
    auto s = url.find("://");
    if (s == std::string::npos) return 0;
    auto p = url.find_first_of("/?#", s + 3);
    return p == std::string::npos ? url.size() : p;
}

// keep the capitalisation the camera used ("Main" / "main")
std::string like(std::string word, const std::string& sample) {
    if (!sample.empty() && std::isupper(static_cast<unsigned char>(sample[0])))
        word[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(word[0])));
    return word;
}

using Pair = std::pair<std::string, std::string>;   // (main text, sub text) for the matched part
struct Rule {
    std::regex re;
    std::function<Pair(const std::smatch&)> swap;
};

const std::vector<Rule>& rules() {
    static const auto icase = std::regex::ECMAScript | std::regex::icase;
    static const std::vector<Rule> r = {
        // Hikvision: channel N, stream 01 = main, 02 = sub (101/102, 201/202 …)
        {std::regex(R"((/streaming/channels/\d*?)0[1-9](?=$|[^0-9]))", icase), [](const std::smatch& m) -> Pair {
             return {m[1].str() + "01", m[1].str() + "02"};
         }},
        // Dahua / Imou / Amcrest
        {std::regex(R"(([?&]subtype=)\d+)", icase), [](const std::smatch& m) -> Pair { return {m[1].str() + "0", m[1].str() + "1"}; }},
        // Uniview and others
        {std::regex(R"((/media/video)[12](?=$|[^0-9]))", icase), [](const std::smatch& m) -> Pair {
             return {m[1].str() + "1", m[1].str() + "2"};
         }},
        {std::regex(R"((/c\d+/s)[0-2](?=$|[/?#]))", icase), [](const std::smatch& m) -> Pair { return {m[1].str() + "0", m[1].str() + "1"}; }},
        // XMeye: …&stream=0.sdp
        {std::regex(R"(([?&;]stream=)[01](?=$|[^0-9]))", icase), [](const std::smatch& m) -> Pair {
             return {m[1].str() + "0", m[1].str() + "1"};
         }},
        // Foscam: videoMain / videoSub
        {std::regex(R"((video)(main|sub)(?=$|[/?&#.]))", icase), [](const std::smatch& m) -> Pair {
             return {m[1].str() + like("main", m[2].str()), m[1].str() + like("sub", m[2].str())};
         }},
        // …/main …/sub, Reolink …_main …_sub, old Hikvision /h264/ch1/main/av_stream
        {std::regex(R"(([/_=])(main|sub)(stream)?(?=$|[/?&_.#]))", icase), [](const std::smatch& m) -> Pair {
             return {m[1].str() + like("main", m[2].str()) + m[3].str(), m[1].str() + like("sub", m[2].str()) + m[3].str()};
         }},
        // …/live/ch00_0, …/av0_0
        {std::regex(R"(((?:ch|av)\d+_)[01](?=$|[^0-9]))", icase), [](const std::smatch& m) -> Pair {
             return {m[1].str() + "0", m[1].str() + "1"};
         }},
        // …/stream0 ↔ stream1 ; …/stream1 ↔ stream2
        {std::regex(R"((stream)([0-2])(?=$|[^0-9]))", icase), [](const std::smatch& m) -> Pair {
             return m[2].str() == "0" ? Pair{m[1].str() + "0", m[1].str() + "1"} : Pair{m[1].str() + "1", m[1].str() + "2"};
         }},
        // rtsp://ip:554/11 ↔ /12
        {std::regex(R"(^(/\d)[12]$)", icase), [](const std::smatch& m) -> Pair { return {m[1].str() + "1", m[1].str() + "2"}; }},
    };
    return r;
}

// derived (main, sub) URLs, or nullopt when the pattern is unknown
std::optional<Pair> derive(const std::string& url) {
    if (url.empty()) return std::nullopt;
    size_t ps = path_start(url);
    if (ps == 0 && url.find("://") == std::string::npos) return std::nullopt;   // video file / device
    const std::string head = url.substr(0, ps), tail = url.substr(ps);
    for (auto& r : rules()) {
        std::smatch m;
        if (std::regex_search(tail, m, r.re)) {
            auto [a, b] = r.swap(m);
            std::string pre = head + m.prefix().str(), post = m.suffix().str();
            return Pair{pre + a + post, pre + b + post};
        }
    }
    if (core::lower(tail).find("/cam/realmonitor") != std::string::npos)   // Dahua without subtype = main
        return Pair{url, url + (tail.find('?') == std::string::npos ? "?" : "&") + "subtype=1"};
    return std::nullopt;
}

const std::map<int, std::string> kWide = {{2160, "4K"}, {1440, "1440p"}, {1080, "1080p"}, {900, "900p"},
                                          {720, "720p"},  {540, "540p"},   {480, "480p"},   {360, "360p"}};
const std::map<int, std::string> kFour3 = {{1536, "QXGA"}, {1200, "UXGA"}, {960, "960p"}, {768, "XGA"},
                                           {600, "SVGA"},  {480, "VGA"},   {288, "CIF"},  {240, "QVGA"}};
}  // namespace

Urls urls(const std::string& url) {
    auto d = derive(url);
    if (!d) return {url, ""};
    if (url == d->second && d->first != d->second) return {d->first, d->second};   // the sub-stream URL was typed
    return {url, d->second};   // the typed URL stays the main stream (e.g. Hikvision …/103)
}

bool is_sub_url(const std::string& url) {
    auto d = derive(url);
    return d && url == d->second && d->first != d->second;
}

std::optional<std::pair<int, int>> parse_resolution(const std::string& s) {
    std::string t = core::lower(core::trim(s));
    for (auto p = t.find("×"); p != std::string::npos; p = t.find("×")) t.replace(p, std::string("×").size(), "x");
    static const std::regex re(R"(^(\d{2,5})x(\d{2,5})$)");
    std::smatch m;
    if (!std::regex_match(t, m, re)) return std::nullopt;
    int w = std::stoi(m[1].str()), h = std::stoi(m[2].str());
    if (w < 16 || h < 16 || w > 8192 || h > 8192) return std::nullopt;
    return std::make_pair(w, h);
}

std::string format(int w, int h) { return std::to_string(w) + "x" + std::to_string(h); }

std::vector<Choice> choices(int w, int h) {
    std::vector<Choice> out;
    if (w <= 0 || h <= 0) return out;
    const int lng = std::max(w, h), shrt = std::min(w, h);
    const double ar = static_cast<double>(lng) / shrt;
    const bool wide = std::abs(ar - 16.0 / 9.0) < 0.04, four3 = std::abs(ar - 4.0 / 3.0) < 0.03;
    auto even = [](double v) { return std::max(2, static_cast<int>(std::lround(v / 2.0)) * 2); };
    auto label = [&](int cw, int ch, bool native) {
        std::string l = std::to_string(cw) + "×" + std::to_string(ch);
        const auto& names = wide ? kWide : kFour3;
        auto it = names.find(std::min(cw, ch));
        if ((wide || four3) && it != names.end()) l += " · " + it->second;
        return native ? l + " (camera native)" : l;
    };
    out.push_back({w, h, label(w, h, true)});
    std::vector<double> targets;   // short side of each smaller size
    if (wide) targets = {2160, 1440, 1080, 900, 720, 540, 480, 360};
    else if (four3) targets = {1536, 1200, 960, 768, 600, 480, 240};
    else for (double f : {3.0 / 4, 2.0 / 3, 1.0 / 2, 1.0 / 3, 1.0 / 4}) targets.push_back(shrt * f);
    for (double t : targets) {
        if (out.size() >= 8) break;
        if (t >= shrt - 1) continue;
        double k = t / shrt;
        int cw = even(w * k), ch = even(h * k);
        if (std::max(cw, ch) < 320) continue;
        bool dup = std::any_of(out.begin(), out.end(), [&](const Choice& c) { return c.w == cw && c.h == ch; });
        if (!dup) out.push_back({cw, ch, label(cw, ch, false)});
    }
    return out;
}

}  // namespace streams
