#include "services/attachments.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>

#include "core/config.hpp"
#include "core/strings.hpp"
#include "services/constants.hpp"
#include "services/images.hpp"

namespace attachments {

namespace fs = std::filesystem;
constexpr int kMaxSide = 1600;

std::string path_of(const std::string& name) { return core::config().attach_dir + "/" + fs::path(name).filename().string(); }

std::optional<std::string> save(const http::UploadedFile* f, const std::string& prefix, bool allow_pdf) {
    if (!f || f->filename.empty()) return std::nullopt;
    auto dot = f->filename.rfind('.');
    std::string ext = dot == std::string::npos ? "" : core::lower(f->filename.substr(dot + 1));
    fs::create_directories(core::config().attach_dir);
    std::string name = prefix + "_" + core::random_hex(6);
    if (std::find(consts::kAllowedImg.begin(), consts::kAllowedImg.end(), ext) != consts::kAllowedImg.end()) {
        auto img = images::decode(f->content);
        if (!img) return std::nullopt;
        if (!images::write_jpeg(images::thumbnail(*img, kMaxSide), path_of(name + ".jpg"), 85)) return std::nullopt;
        return name + ".jpg";
    }
    if (allow_pdf && ext == "pdf") {
        if (f->content.compare(0, 5, "%PDF-") != 0) return std::nullopt;
        std::ofstream out(path_of(name + ".pdf"), std::ios::binary);
        out.write(f->content.data(), static_cast<std::streamsize>(f->content.size()));
        return name + ".pdf";
    }
    return std::nullopt;
}

void remove(const std::optional<std::string>& name) {
    if (!name || name->empty()) return;
    std::error_code ec;
    if (fs::is_regular_file(path_of(*name), ec)) fs::remove(path_of(*name), ec);
}

}  // namespace attachments
