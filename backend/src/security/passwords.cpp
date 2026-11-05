#include "security/passwords.hpp"

#include <openssl/crypto.h>
#include <openssl/evp.h>

#include <stdexcept>
#include <vector>

#include "core/strings.hpp"

namespace security {

namespace {
std::string to_hex(const unsigned char* p, size_t n) {
    static const char* hex = "0123456789abcdef";
    std::string out;
    out.reserve(n * 2);
    for (size_t i = 0; i < n; ++i) {
        out += hex[p[i] >> 4];
        out += hex[p[i] & 15];
    }
    return out;
}

std::string scrypt_hex(const std::string& pw, const std::string& salt, uint64_t n, uint64_t r, uint64_t p) {
    unsigned char out[64];
    uint64_t maxmem = 132 * n * r * p + (1 << 20);
    if (EVP_PBE_scrypt(pw.data(), pw.size(), reinterpret_cast<const unsigned char*>(salt.data()), salt.size(), n, r, p,
                       maxmem, out, sizeof out) != 1)
        throw std::runtime_error("scrypt failed");
    return to_hex(out, sizeof out);
}

bool const_eq(const std::string& a, const std::string& b) {
    return a.size() == b.size() && CRYPTO_memcmp(a.data(), b.data(), a.size()) == 0;
}
}  // namespace

bool is_legacy(const std::string& stored) { return core::starts_with(stored, kLegacyPrefix); }

std::string hash_password(const std::string& password) {
    std::string salt = core::random_token(16);
    return "scrypt:32768:8:1$" + salt + "$" + scrypt_hex(password, salt, 32768, 8, 1);
}

bool check_password(const std::string& stored, const std::string& password) {
    if (is_legacy(stored)) return const_eq(stored.substr(std::string(kLegacyPrefix).size()), core::sha256_hex(password));
    auto parts = core::split(stored, "$");
    if (parts.size() != 3) return false;
    const std::string& method = parts[0];
    const std::string& salt = parts[1];
    const std::string& expected = parts[2];
    auto m = core::split(method, ":");
    try {
        if (m[0] == "scrypt") {
            uint64_t n = m.size() > 1 ? std::stoull(m[1]) : 32768, r = m.size() > 2 ? std::stoull(m[2]) : 8,
                     p = m.size() > 3 ? std::stoull(m[3]) : 1;
            return const_eq(scrypt_hex(password, salt, n, r, p), expected);
        }
        if (m[0] == "pbkdf2") {
            std::string hname = m.size() > 1 ? m[1] : "sha256";
            int iterations = m.size() > 2 ? std::stoi(m[2]) : 600000;
            const EVP_MD* md = EVP_get_digestbyname(hname.c_str());
            if (!md) return false;
            std::vector<unsigned char> out(static_cast<size_t>(EVP_MD_get_size(md)));
            if (PKCS5_PBKDF2_HMAC(password.data(), static_cast<int>(password.size()),
                                  reinterpret_cast<const unsigned char*>(salt.data()), static_cast<int>(salt.size()),
                                  iterations, md, static_cast<int>(out.size()), out.data()) != 1)
                return false;
            return const_eq(to_hex(out.data(), out.size()), expected);
        }
    } catch (...) {
        return false;
    }
    return false;
}

}  // namespace security
