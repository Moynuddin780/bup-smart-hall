// HTTP transport (cpp-httplib): converts requests, runs App::dispatch, writes responses.
#include <httplib.h>
#include <sys/stat.h>

#include <csignal>
#include <iostream>

#include "app/app.hpp"
#include "core/config.hpp"
#include "core/strings.hpp"

namespace app {

namespace {
httplib::Server* g_server = nullptr;

http::Request convert(const httplib::Request& h) {
    http::Request r;
    r.method = h.method;
    r.path = h.path;
    auto q = h.target.find('?');
    r.query_string = q == std::string::npos ? "" : h.target.substr(q + 1);
    for (auto& [k, v] : core::parse_qsl(r.query_string)) r.args.add(k, v);
    for (auto& [k, v] : h.headers) r.headers[core::lower(k)] = v;
    std::string ct = r.header("content-type");
    r.mimetype = core::lower(core::trim(ct.substr(0, ct.find(';'))));
    r.body = h.body;
    if (r.mimetype == "application/x-www-form-urlencoded")
        for (auto& [k, v] : core::parse_qsl(h.body)) r.form.add(k, v);
    if (h.is_multipart_form_data()) {
        for (auto& [name, part] : h.files) {
            if (part.filename.empty() && part.content_type.empty()) r.form.add(name, part.content);
            else r.files.push_back({name, part.filename, part.content_type, part.content});
        }
    }
    for (auto& part : core::split(r.header("cookie"), ";")) {
        auto eq = part.find('=');
        if (eq == std::string::npos) continue;
        r.cookies[core::trim(part.substr(0, eq))] = core::trim(part.substr(eq + 1));
    }
    std::string fwd = r.header("x-forwarded-for");
    r.remote_addr = fwd.empty() ? h.remote_addr : core::trim(fwd.substr(0, fwd.find(',')));
    r.secure = core::lower(r.header("x-forwarded-proto")) == "https";
    return r;
}

void write(const httplib::Request& hreq, httplib::Response& out, http::Response& res) {
    out.status = res.status;
    for (auto& [k, v] : res.headers) out.headers.emplace(k, v);
    if (res.stream) {
        auto fn = res.stream;
        out.set_chunked_content_provider(res.content_type, [fn](size_t, httplib::DataSink& sink) {
            fn([&sink](const char* d, size_t n) { return sink.is_writable() && sink.write(d, n); });
            sink.done();
            return true;
        });
        return;
    }
    if (!res.file_path.empty()) {
        struct stat sb{};
        if (stat(res.file_path.c_str(), &sb) != 0) {
            out.status = 404;
            out.set_content("Not Found", "text/plain");
            return;
        }
        std::string lm = http::http_date(sb.st_mtime);
        out.set_header("Last-Modified", lm);
        if (hreq.get_header_value("If-Modified-Since") == lm) {
            out.status = 304;
            return;
        }
        out.set_file_content(res.file_path, res.content_type);
        return;
    }
    out.set_content(std::move(res.body), res.content_type);
}
}  // namespace

int App::serve() {
    const auto& cfg = core::config();
    httplib::Server svr;
    g_server = &svr;
    int threads = cfg.threads;
    svr.new_task_queue = [threads] { return new httplib::ThreadPool(static_cast<size_t>(threads)); };
    svr.set_payload_max_length(cfg.max_content_length);
    svr.set_read_timeout(30, 0);
    svr.set_write_timeout(30, 0);
    svr.set_keep_alive_max_count(100);
    auto handler = [this](const httplib::Request& hreq, httplib::Response& hres) {
        http::Request req = convert(hreq);
        http::Response res = dispatch(req);
        write(hreq, hres, res);
    };
    svr.Get(".*", handler);
    svr.Post(".*", handler);
    svr.Put(".*", handler);
    svr.Delete(".*", handler);
    svr.Patch(".*", handler);
    svr.set_error_handler([](const httplib::Request&, httplib::Response& hres) {
        if (hres.status == 413)   // body over MAX_CONTENT_LENGTH, rejected before routing
            hres.set_content("Upload too large — files must be under 32 MB in total.\n", "text/plain; charset=utf-8");
    });
    svr.set_exception_handler([](const httplib::Request& req, httplib::Response& res, std::exception_ptr ep) {
        try {
            std::rethrow_exception(ep);
        } catch (const std::exception& e) {
            std::cerr << "[http] " << req.method << " " << req.path << ": " << e.what() << std::endl;
        } catch (...) {
        }
        res.status = 500;
        res.set_content("Internal Server Error\n", "text/plain");
    });
    std::signal(SIGTERM, [](int) {
        if (g_server) g_server->stop();
    });
    std::signal(SIGINT, [](int) {
        if (g_server) g_server->stop();
    });
    std::signal(SIGPIPE, SIG_IGN);
    std::cout << "  Open        : http://localhost:" << cfg.port << std::endl;
    std::cout << std::string(60, '=') << std::endl;
    if (!svr.listen(cfg.host, cfg.port)) {
        std::cerr << "Could not listen on " << cfg.host << ":" << cfg.port << std::endl;
        return 1;
    }
    g_server = nullptr;
    return 0;
}

}  // namespace app
