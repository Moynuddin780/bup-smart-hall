// Request / response types the routes work with (independent of the socket library).
#pragma once
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <json.hpp>

namespace http {

using json = nlohmann::json;

// Ordered multi-valued mapping (Werkzeug MultiDict).
struct MultiDict {
    std::vector<std::pair<std::string, std::string>> items;

    bool has(std::string_view key) const;
    bool empty() const { return items.empty(); }
    std::string get(std::string_view key, std::string_view fallback = "") const;
    std::optional<std::string> opt(std::string_view key) const;
    std::vector<std::string> getlist(std::string_view key) const;
    // request.args.get(key, type=int): nullopt when missing or not an integer
    std::optional<int64_t> get_int(std::string_view key) const;
    void add(std::string k, std::string v) { items.emplace_back(std::move(k), std::move(v)); }
};

struct UploadedFile {
    std::string field, filename, content_type, content;
};

struct Request {
    std::string method;            // GET / POST
    std::string path;              // decoded path
    std::string query_string;      // raw
    MultiDict args, form;
    std::vector<UploadedFile> files;
    std::string body;
    std::string mimetype;          // lower-case, without parameters
    std::map<std::string, std::string> headers;   // lower-case names
    std::map<std::string, std::string> cookies;
    std::string remote_addr;
    bool secure = false;

    std::string endpoint;
    std::map<std::string, std::string> view_args;

    std::string header(std::string_view name) const;
    std::string full_path() const;                 // Flask request.full_path ("/x?" when no query)
    std::string url() const;                       // path + ("?" + query) when present
    bool is_json() const;
    // request.get_json(silent=True)
    std::optional<json> get_json() const;
    std::string values(std::string_view key, std::string_view fallback = "") const;   // args, then form
    const UploadedFile* file(std::string_view field) const;
    std::vector<const UploadedFile*> file_list(std::string_view field) const;
    std::string referrer() const { return header("referer"); }
};

// A function that writes chunks; return false from `write` when the client has gone.
using StreamFn = std::function<void(const std::function<bool(const char*, size_t)>& write)>;

struct Response {
    int status = 200;
    std::string body;
    std::string content_type = "text/html; charset=utf-8";
    std::vector<std::pair<std::string, std::string>> headers;
    StreamFn stream;               // streamed body (MJPEG)
    std::string file_path;         // send a file from disk

    static Response html(std::string body, int status = 200);
    static Response text(std::string body, std::string content_type = "text/plain; charset=utf-8", int status = 200);
    static Response json(const nlohmann::json& j, int status = 200);
    static Response redirect(const std::string& location, int status = 302);
    static Response file(std::string path, const std::string& download_name = "", bool as_attachment = false,
                         int max_age = 300);
    Response& header(std::string k, std::string v) {
        headers.emplace_back(std::move(k), std::move(v));
        return *this;
    }
};

// Thrown from anywhere in a handler to stop with an HTTP error page (Flask abort()).
struct Abort : std::exception {
    int code;
    explicit Abort(int c) : code(c) {}
    const char* what() const noexcept override { return "abort"; }
};

std::string mime_for(std::string_view path);
std::string http_date(int64_t unix_seconds);

}  // namespace http
