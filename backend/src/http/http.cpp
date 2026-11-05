#include "http/http.hpp"

#include <ctime>

#include "core/strings.hpp"

namespace http {

bool MultiDict::has(std::string_view key) const {
    for (auto& [k, _] : items)
        if (k == key) return true;
    return false;
}

std::string MultiDict::get(std::string_view key, std::string_view fallback) const {
    for (auto& [k, v] : items)
        if (k == key) return v;
    return std::string(fallback);
}

std::optional<std::string> MultiDict::opt(std::string_view key) const {
    for (auto& [k, v] : items)
        if (k == key) return v;
    return std::nullopt;
}

std::vector<std::string> MultiDict::getlist(std::string_view key) const {
    std::vector<std::string> out;
    for (auto& [k, v] : items)
        if (k == key) out.push_back(v);
    return out;
}

std::optional<int64_t> MultiDict::get_int(std::string_view key) const {
    auto v = opt(key);
    if (!v) return std::nullopt;
    std::string s = core::trim(*v);
    if (s.empty()) return std::nullopt;
    size_t i = (s[0] == '-' || s[0] == '+') ? 1 : 0;
    if (i >= s.size() || !core::is_digits(s.substr(i)) || s.size() > 18) return std::nullopt;
    return std::stoll(s);
}

std::string Request::header(std::string_view name) const {
    auto it = headers.find(core::lower(name));
    return it == headers.end() ? "" : it->second;
}

std::string Request::full_path() const { return path + "?" + query_string; }
std::string Request::url() const { return query_string.empty() ? path : path + "?" + query_string; }

bool Request::is_json() const {
    return mimetype == "application/json" || (core::starts_with(mimetype, "application/") && core::ends_with(mimetype, "+json"));
}

std::optional<json> Request::get_json() const {
    if (!is_json()) return std::nullopt;
    auto j = json::parse(body, nullptr, false);
    if (j.is_discarded()) return std::nullopt;
    return j;
}

std::string Request::values(std::string_view key, std::string_view fallback) const {
    if (auto v = args.opt(key)) return *v;
    if (auto v = form.opt(key)) return *v;
    return std::string(fallback);
}

const UploadedFile* Request::file(std::string_view field) const {
    for (auto& f : files)
        if (f.field == field) return &f;
    return nullptr;
}

std::vector<const UploadedFile*> Request::file_list(std::string_view field) const {
    std::vector<const UploadedFile*> out;
    for (auto& f : files)
        if (f.field == field) out.push_back(&f);
    return out;
}

Response Response::html(std::string body, int status) {
    Response r;
    r.status = status;
    r.body = std::move(body);
    return r;
}

Response Response::text(std::string body, std::string content_type, int status) {
    Response r;
    r.status = status;
    r.body = std::move(body);
    r.content_type = std::move(content_type);
    return r;
}

Response Response::json(const nlohmann::json& j, int status) {
    Response r;
    r.status = status;
    r.body = j.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace) + "\n";
    r.content_type = "application/json";
    return r;
}

Response Response::redirect(const std::string& location, int status) {
    Response r;
    r.status = status;
    r.headers.emplace_back("Location", location);
    std::string esc = core::html_escape(location);
    r.body = "<!doctype html>\n<html lang=en>\n<title>Redirecting...</title>\n<h1>Redirecting...</h1>\n"
             "<p>You should be redirected automatically to the target URL: <a href=\"" + esc + "\">" + esc +
             "</a>. If not, click the link.\n";
    return r;
}

Response Response::file(std::string path, const std::string& download_name, bool as_attachment, int max_age) {
    Response r;
    r.file_path = std::move(path);
    r.content_type = mime_for(download_name.empty() ? r.file_path : download_name);
    if (max_age >= 0) r.headers.emplace_back("Cache-Control", "private, max-age=" + std::to_string(max_age));
    if (!download_name.empty() || as_attachment) {
        std::string name = download_name.empty() ? r.file_path.substr(r.file_path.find_last_of('/') + 1) : download_name;
        bool ascii = true;
        for (unsigned char c : name) ascii &= c < 0x80 && c != '"' && c != '\\';
        std::string disp = as_attachment ? "attachment" : "inline";
        if (ascii) disp += "; filename=" + name;
        else disp += "; filename*=UTF-8''" + core::url_quote(name, "");
        r.headers.emplace_back("Content-Disposition", disp);
    }
    return r;
}

std::string mime_for(std::string_view path) {
    std::string ext = core::lower(path.substr(path.find_last_of('.') == std::string_view::npos ? path.size() : path.find_last_of('.') + 1));
    if (ext == "html" || ext == "htm") return "text/html; charset=utf-8";
    if (ext == "css") return "text/css; charset=utf-8";
    if (ext == "js") return "text/javascript; charset=utf-8";
    if (ext == "json") return "application/json";
    if (ext == "png") return "image/png";
    if (ext == "jpg" || ext == "jpeg") return "image/jpeg";
    if (ext == "webp") return "image/webp";
    if (ext == "bmp") return "image/bmp";
    if (ext == "gif") return "image/gif";
    if (ext == "svg") return "image/svg+xml";
    if (ext == "ico") return "image/vnd.microsoft.icon";
    if (ext == "pdf") return "application/pdf";
    if (ext == "csv") return "text/csv; charset=utf-8";
    if (ext == "txt") return "text/plain; charset=utf-8";
    if (ext == "woff2") return "font/woff2";
    if (ext == "woff") return "font/woff";
    return "application/octet-stream";
}

std::string http_date(int64_t unix_seconds) {
    time_t t = static_cast<time_t>(unix_seconds);
    tm g{};
    gmtime_r(&t, &g);
    static const char* days[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    static const char* mons[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    char buf[64];
    std::snprintf(buf, sizeof buf, "%s, %02d %s %04d %02d:%02d:%02d GMT", days[g.tm_wday], g.tm_mday, mons[g.tm_mon],
                  g.tm_year + 1900, g.tm_hour, g.tm_min, g.tm_sec);
    return buf;
}

}  // namespace http
