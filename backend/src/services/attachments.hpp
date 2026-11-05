// Uploaded files for complaints and notices (data/attachments). Images are re-encoded as JPEG.
#pragma once
#include <optional>
#include <string>

#include "http/http.hpp"

namespace attachments {

std::string path_of(const std::string& name);
// Store an upload; returns the stored file name, or nullopt if it is not a valid image (or PDF when allowed).
std::optional<std::string> save(const http::UploadedFile* f, const std::string& prefix, bool allow_pdf = false);
void remove(const std::optional<std::string>& name);

}  // namespace attachments
