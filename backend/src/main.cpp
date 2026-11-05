// BUP Smart Hall — gate · dining · residents (C++ backend)
//
//   smarthall                 start the web server (PORT, HOST, DATABASE_PATH … see README)
//   smarthall import-legacy   import a HallGuard folder (default ../HallGuard_3)
//   smarthall warm-faces      load the face engine and build every student's face template
//   smarthall --version
#include <sys/resource.h>

#include <iostream>
#include <string>
#include <thread>

#include "app/app.hpp"
#include "cli/cli.hpp"
#include "core/config.hpp"
#include "models/models.hpp"
#include "services/camera.hpp"
#include "services/face.hpp"
#include "services/pipelines.hpp"
#include "vision/rtsp_capture.hpp"

namespace {
// GStreamer + VA-API + DXRT hold ~100 file descriptors per camera: lift the soft limit (often 1024) to the hard one
void raise_fd_limit() {
    rlimit r{};
    if (getrlimit(RLIMIT_NOFILE, &r) != 0 || r.rlim_cur >= r.rlim_max) return;
    r.rlim_cur = r.rlim_max;
    if (setrlimit(RLIMIT_NOFILE, &r) != 0) return;
    if (r.rlim_max < 8192) std::cerr << "[startup] WARN: open-file limit is only " << r.rlim_max << " — many cameras need more (ulimit -n 65536)" << std::endl;
}
}  // namespace

int main(int argc, char** argv) {
    std::string cmd = argc > 1 ? argv[1] : "serve";
    raise_fd_limit();
    if (cmd == "--version" || cmd == "version") {
        std::cout << "smarthall " << SMARTHALL_VERSION << std::endl;
        return 0;
    }
    try {
        auto& app = app::App::instance();
        app.init();
        if (cmd == "import-legacy") return cli::import_legacy(argc > 2 ? argv[2] : "");
        if (cmd == "warm-faces") {
            int rc = cli::warm_faces();
            face::shutdown();
            return rc;
        }
        if (cmd != "serve") {
            std::cerr << "usage: smarthall [serve | import-legacy [dir] | warm-faces | --version]\n";
            return 2;
        }
        const auto& cfg = core::config();
        // open the face engine now: the first camera must not wait for the NPU to initialise
        // (test servers start dozens of times: they open it on first use)
        if (!cfg.testing) face::load();
        auto st = face::engine_status();
        std::cout << std::string(60, '=') << "\n"
                  << "  BUP Smart Hall " << SMARTHALL_VERSION << " — Gate · Dining · Residents\n"
                  << "  Bangladesh University of Professionals\n"
                  << "  Face engine : " << (st.loaded ? st.gpu : st.available ? st.gpu + " (opens on first use)" : "NOT AVAILABLE — " + st.error) << "\n"
                  << "  Video       : GStreamer " << camera::gst_version()
                  << (cfg.testing ? "" : cfg.hw_decode && vision::gpu_decoding_available() ? " · VA-API GPU decoding" : " · CPU decoding") << "\n"
                  << "  Database    : " << cfg.database_path << std::endl;
        if (cfg.warm_faces_on_start && st.loaded) face::warm_all_async();   // missing templates, in the background
        if (!cfg.testing)   // scrypt checks take ~1 s: in the background
            std::thread([] {
                try {
                    auto weak = models::default_password_accounts();
                    if (!weak.empty()) {
                        std::string list;
                        for (auto& u : weak) list += (list.empty() ? "" : ", ") + u;
                        std::cerr << "[security] WARN: " << weak.size() << " account(s) still use the default password: " << list
                                  << " — change them (Staff / My account)" << std::endl;
                    }
                } catch (const std::exception& e) {
                    std::cerr << "[security] " << e.what() << std::endl;
                }
            }).detach();
        pipelines::start_supervisor();
        int rc = app.serve();
        pipelines::stop_supervisor();
        camera::stop_all();
        face::shutdown();
        return rc;
    } catch (const std::exception& e) {
        std::cerr << "fatal: " << e.what() << std::endl;
        return 1;
    }
}
