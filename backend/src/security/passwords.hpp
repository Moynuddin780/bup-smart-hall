// Werkzeug-compatible password hashes: "scrypt:32768:8:1$salt$hex", "pbkdf2:sha256:N$salt$hex",
// and HallGuard's "legacy_sha256:<hex>" (upgraded to scrypt on the first successful sign-in).
#pragma once
#include <string>

namespace security {

inline constexpr const char* kLegacyPrefix = "legacy_sha256:";

std::string hash_password(const std::string& password);
bool check_password(const std::string& stored, const std::string& password);
bool is_legacy(const std::string& stored);

}  // namespace security
