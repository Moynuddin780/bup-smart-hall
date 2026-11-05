// Werkzeug-style URL rules: "/students/<int:pid>/edit", "/media/face/<int:id>/<path:filename>".
#pragma once
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace http {

struct Rule {
    struct Seg {
        bool param = false;
        std::string text;        // literal text or parameter name
        std::string conv;        // "", "int", "path"
    };
    std::string endpoint;
    std::string pattern;
    std::vector<std::string> methods;
    std::vector<Seg> segs;
    int index = 0;               // position in the router (handler lookup)
};

struct RouteMatch {
    const Rule* rule = nullptr;
    std::map<std::string, std::string> args;
    std::string redirect_to;     // strict-slash redirect target
    bool method_not_allowed = false;
};

using UrlValues = std::vector<std::pair<std::string, std::string>>;   // ordered, like Python kwargs

class Router {
public:
    const Rule& add(const std::string& endpoint, const std::string& pattern, std::vector<std::string> methods);
    RouteMatch match(const std::string& method, const std::string& path) const;
    // url_for: unknown/unused values go to the query string; throws if a rule parameter is missing.
    std::string build(const std::string& endpoint, const UrlValues& values, const std::string& anchor = "") const;
    bool has(const std::string& endpoint) const;

private:
    std::vector<Rule> rules_;
    std::map<std::string, std::vector<size_t>> by_endpoint_;
};

}  // namespace http
