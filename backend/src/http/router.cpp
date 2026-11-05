#include "http/router.hpp"

#include <algorithm>
#include <stdexcept>
#include <tuple>

#include "core/strings.hpp"

namespace http {

namespace {
std::vector<std::string> split_path(const std::string& p) {
    // "/a/b/" → ["a", "b", ""]
    std::vector<std::string> out = core::split(p, "/");
    if (!out.empty() && out.front().empty()) out.erase(out.begin());
    return out;
}

bool match_segs(const std::vector<Rule::Seg>& segs, const std::vector<std::string>& parts, std::map<std::string, std::string>& args) {
    size_t pi = 0;
    for (size_t si = 0; si < segs.size(); ++si) {
        const auto& s = segs[si];
        if (s.param && s.conv == "path") {
            if (si != segs.size() - 1) return false;     // path converter only at the end in our rules
            if (pi >= parts.size()) return false;
            std::string rest;
            for (size_t k = pi; k < parts.size(); ++k) rest += (k > pi ? "/" : "") + parts[k];
            if (rest.empty()) return false;
            args[s.text] = rest;
            return true;
        }
        if (pi >= parts.size()) return false;
        const std::string& part = parts[pi++];
        if (!s.param) {
            if (part != s.text) return false;
        } else if (s.conv == "int") {
            if (!core::is_digits(part) || part.size() > 18) return false;
            args[s.text] = std::to_string(std::stoll(part));
        } else {
            if (part.empty()) return false;
            args[s.text] = part;
        }
    }
    return pi == parts.size();
}

const char* kPathSafe = "!$&'()*+,/:;=@";
const char* kQuerySafe = "!$'()*,/:;?@";
const char* kAnchorSafe = "!#$&'()*+,/:;=?@";
}  // namespace

const Rule& Router::add(const std::string& endpoint, const std::string& pattern, std::vector<std::string> methods) {
    Rule r;
    r.endpoint = endpoint;
    r.pattern = pattern;
    r.methods = std::move(methods);
    r.index = static_cast<int>(rules_.size());
    for (auto& part : split_path(pattern)) {
        Rule::Seg s;
        if (part.size() > 2 && part.front() == '<' && part.back() == '>') {
            std::string inner = part.substr(1, part.size() - 2);
            auto colon = inner.find(':');
            s.param = true;
            if (colon == std::string::npos) s.text = inner;
            else {
                s.conv = inner.substr(0, colon);
                s.text = inner.substr(colon + 1);
            }
        } else {
            s.text = part;
        }
        r.segs.push_back(s);
    }
    rules_.push_back(r);
    by_endpoint_[endpoint].push_back(rules_.size() - 1);
    return rules_.back();
}

RouteMatch Router::match(const std::string& method, const std::string& path) const {
    RouteMatch m;
    auto parts = split_path(path);
    bool path_matched = false;
    // Werkzeug tries the most specific rule first: more literal segments, then fewer / narrower converters
    auto weight = [](const Rule& r) {
        int literal = 0, params = 0, path_conv = 0, str_conv = 0;
        for (auto& s : r.segs) {
            if (!s.param) ++literal;
            else {
                ++params;
                if (s.conv == "path") ++path_conv;
                else if (s.conv != "int") ++str_conv;
            }
        }
        return std::make_tuple(-path_conv, literal, -str_conv, -params);
    };
    const Rule* best = nullptr;
    std::map<std::string, std::string> best_args;
    for (const auto& r : rules_) {
        std::map<std::string, std::string> args;
        if (!match_segs(r.segs, parts, args)) continue;
        path_matched = true;
        bool ok = std::find(r.methods.begin(), r.methods.end(), method) != r.methods.end() ||
                  (method == "HEAD" && std::find(r.methods.begin(), r.methods.end(), "GET") != r.methods.end());
        if (!ok) continue;
        if (!best || weight(r) > weight(*best)) {
            best = &r;
            best_args = std::move(args);
        }
    }
    if (best) {
        m.rule = best;
        m.args = std::move(best_args);
        return m;
    }
    if (path_matched) {
        m.method_not_allowed = true;
        return m;
    }
    // strict slashes: "/students" → 308 "/students/"
    if (!path.empty() && path.back() != '/') {
        auto slashed = split_path(path + "/");
        for (const auto& r : rules_) {
            std::map<std::string, std::string> args;
            if (match_segs(r.segs, slashed, args)) {
                m.redirect_to = path + "/";
                return m;
            }
        }
    }
    return m;
}

bool Router::has(const std::string& endpoint) const { return by_endpoint_.count(endpoint) > 0; }

std::string Router::build(const std::string& endpoint, const UrlValues& values, const std::string& anchor) const {
    auto it = by_endpoint_.find(endpoint);
    if (it == by_endpoint_.end()) throw std::runtime_error("Could not build url for endpoint '" + endpoint + "'");
    for (size_t idx : it->second) {
        const Rule& r = rules_[idx];
        bool ok = true;
        std::string path;
        std::vector<std::string> used;
        for (const auto& s : r.segs) {
            path += "/";
            if (!s.param) {
                path += s.text;
                continue;
            }
            auto v = std::find_if(values.begin(), values.end(), [&](auto& kv) { return kv.first == s.text; });
            if (v == values.end()) {
                ok = false;
                break;
            }
            path += core::url_quote(v->second, kPathSafe);
            used.push_back(s.text);
        }
        if (!ok) continue;
        if (path.empty()) path = "/";
        std::string query;
        for (auto& [k, v] : values) {
            if (std::find(used.begin(), used.end(), k) != used.end()) continue;
            query += (query.empty() ? "" : "&") + core::url_quote_plus(k, kQuerySafe) + "=" + core::url_quote_plus(v, kQuerySafe);
        }
        if (!query.empty()) path += "?" + query;
        if (!anchor.empty()) path += "#" + core::url_quote(anchor, kAnchorSafe);
        return path;
    }
    throw std::runtime_error("Could not build url for endpoint '" + endpoint + "': missing values");
}

}  // namespace http
