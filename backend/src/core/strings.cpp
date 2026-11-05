#include "core/strings.hpp"

#include <openssl/evp.h>
#include <openssl/rand.h>

#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>

namespace core {

namespace {
bool is_space(unsigned char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v'; }
}  // namespace

std::string trim(std::string_view s) {
    size_t a = 0, b = s.size();
    while (a < b && is_space(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && is_space(static_cast<unsigned char>(s[b - 1]))) --b;
    return std::string(s.substr(a, b - a));
}

std::string lower(std::string_view s) {
    std::string out(s);
    for (auto& c : out)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return out;
}

std::string upper(std::string_view s) {
    std::string out(s);
    for (auto& c : out)
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    return out;
}

std::string title(std::string_view s) {
    std::string out(s);
    bool prev_alpha = false;
    for (auto& c : out) {
        bool alpha = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
        if (alpha) {
            if (!prev_alpha && c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
            else if (prev_alpha && c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        }
        prev_alpha = alpha || (static_cast<unsigned char>(c) >= 0x80);
    }
    return out;
}

std::vector<std::string> split_ws(std::string_view s) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && is_space(static_cast<unsigned char>(s[i]))) ++i;
        size_t j = i;
        while (j < s.size() && !is_space(static_cast<unsigned char>(s[j]))) ++j;
        if (j > i) out.emplace_back(s.substr(i, j - i));
        i = j;
    }
    return out;
}

std::vector<std::string> split(std::string_view s, std::string_view sep, int maxsplit) {
    std::vector<std::string> out;
    if (sep.empty()) return split_ws(s);
    size_t start = 0;
    while (true) {
        if (maxsplit >= 0 && static_cast<int>(out.size()) >= maxsplit) break;
        size_t p = s.find(sep, start);
        if (p == std::string_view::npos) break;
        out.emplace_back(s.substr(start, p - start));
        start = p + sep.size();
    }
    out.emplace_back(s.substr(start));
    return out;
}

std::string join(const std::vector<std::string>& parts, std::string_view sep) {
    std::string out;
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i) out += sep;
        out += parts[i];
    }
    return out;
}

std::string replace_all(std::string s, std::string_view from, std::string_view to) {
    if (from.empty()) return s;
    size_t pos = 0;
    while ((pos = s.find(from, pos)) != std::string::npos) {
        s.replace(pos, from.size(), to);
        pos += to.size();
    }
    return s;
}

bool starts_with(std::string_view s, std::string_view p) { return s.substr(0, p.size()) == p; }
bool ends_with(std::string_view s, std::string_view p) { return s.size() >= p.size() && s.substr(s.size() - p.size()) == p; }
bool contains(std::string_view s, std::string_view p) { return s.find(p) != std::string_view::npos; }
bool icontains(std::string_view hay, std::string_view needle) { return lower(hay).find(lower(needle)) != std::string::npos; }

bool is_digits(std::string_view s) {
    if (s.empty()) return false;
    for (char c : s)
        if (c < '0' || c > '9') return false;
    return true;
}

// ── UTF-8 ────────────────────────────────────────────────────────────────────
size_t u8_len(std::string_view s) {
    size_t n = 0;
    for (unsigned char c : s)
        if ((c & 0xC0) != 0x80) ++n;
    return n;
}

namespace {
size_t u8_offset(std::string_view s, size_t cp) {
    size_t i = 0, n = 0;
    while (i < s.size()) {
        if ((static_cast<unsigned char>(s[i]) & 0xC0) != 0x80) {
            if (n == cp) return i;
            ++n;
        }
        ++i;
    }
    return s.size();
}
}  // namespace

std::string u8_slice(std::string_view s, int64_t start, int64_t stop) {
    if (stop <= start) return "";
    size_t a = u8_offset(s, static_cast<size_t>(start)), b = u8_offset(s, static_cast<size_t>(stop));
    return std::string(s.substr(a, b - a));
}

std::string u8_take(std::string_view s, size_t n) { return std::string(s.substr(0, u8_offset(s, n))); }

std::string u8_last(std::string_view s, size_t n) {
    size_t len = u8_len(s);
    if (n >= len) return std::string(s);
    return std::string(s.substr(u8_offset(s, len - n)));
}

std::string html_escape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + s.size() / 8);
    for (char c : s) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&#34;"; break;
            case '\'': out += "&#39;"; break;
            default: out += c;
        }
    }
    return out;
}

// ── numbers ──────────────────────────────────────────────────────────────────
std::string py_float(double v) {
    if (std::isnan(v)) return "nan";
    if (std::isinf(v)) return v > 0 ? "inf" : "-inf";
    if (v == 0) return std::signbit(v) ? "-0.0" : "0.0";
    char buf[64];
    auto res = std::to_chars(buf, buf + sizeof buf, v, std::chars_format::scientific);
    std::string sci(buf, res.ptr);
    bool neg = sci[0] == '-';
    if (neg) sci.erase(0, 1);
    auto epos = sci.find('e');
    std::string mant = sci.substr(0, epos);
    int exp10 = std::stoi(sci.substr(epos + 1));
    std::string digits;
    for (char c : mant)
        if (c != '.') digits += c;
    int decpt = exp10 + 1;
    std::string out;
    if (decpt <= -4 || decpt > 16) {
        out = digits.substr(0, 1);
        if (digits.size() > 1) out += "." + digits.substr(1);
        int e = decpt - 1;
        char eb[16];
        std::snprintf(eb, sizeof eb, "e%c%02d", e < 0 ? '-' : '+', e < 0 ? -e : e);
        out += eb;
    } else if (decpt <= 0) {
        out = "0." + std::string(static_cast<size_t>(-decpt), '0') + digits;
    } else if (decpt >= static_cast<int>(digits.size())) {
        out = digits + std::string(static_cast<size_t>(decpt) - digits.size(), '0') + ".0";
    } else {
        out = digits.substr(0, static_cast<size_t>(decpt)) + "." + digits.substr(static_cast<size_t>(decpt));
    }
    return neg ? "-" + out : out;
}

std::string fixed(double v, int places) {
    char buf[512];
    std::snprintf(buf, sizeof buf, "%.*f", places, v);
    return buf;
}

std::string thousands(double v, int places) {
    std::string s = fixed(v, places);
    bool neg = !s.empty() && s[0] == '-';
    if (neg) s.erase(0, 1);
    auto dot = s.find('.');
    std::string ip = s.substr(0, dot), fp = dot == std::string::npos ? "" : s.substr(dot);
    std::string grouped;
    int cnt = 0;
    for (auto it = ip.rbegin(); it != ip.rend(); ++it) {
        if (cnt && cnt % 3 == 0) grouped.insert(grouped.begin(), ',');
        grouped.insert(grouped.begin(), *it);
        ++cnt;
    }
    return (neg ? "-" : "") + grouped + fp;
}

double py_round(double v, int places) {
    if (!std::isfinite(v)) return v;
    if (places < 0) {
        double p = std::pow(10.0, -places);
        return std::nearbyint(v / p) * p;
    }
    char buf[512];
    std::snprintf(buf, sizeof buf, "%.*f", places, v);
    return std::strtod(buf, nullptr);
}

std::string percent_format(std::string_view fmt, const std::vector<FmtArg>& args) {
    std::string out;
    size_t ai = 0;
    for (size_t i = 0; i < fmt.size(); ++i) {
        if (fmt[i] != '%') {
            out += fmt[i];
            continue;
        }
        if (i + 1 < fmt.size() && fmt[i + 1] == '%') {
            out += '%';
            ++i;
            continue;
        }
        size_t j = i + 1;
        std::string spec = "%";
        while (j < fmt.size() && std::string_view("-+ 0#").find(fmt[j]) != std::string_view::npos) spec += fmt[j++];
        while (j < fmt.size() && fmt[j] >= '0' && fmt[j] <= '9') spec += fmt[j++];
        if (j < fmt.size() && fmt[j] == '.') {
            spec += fmt[j++];
            while (j < fmt.size() && fmt[j] >= '0' && fmt[j] <= '9') spec += fmt[j++];
        }
        if (j >= fmt.size()) throw std::runtime_error("incomplete format");
        char conv = fmt[j];
        if (ai >= args.size()) throw std::runtime_error("not enough arguments for format string");
        const FmtArg& a = args[ai++];
        char buf[512];
        switch (conv) {
            case 'd': case 'i': case 'u': {
                int64_t iv = a.kind == FmtArg::Int ? a.i : a.kind == FmtArg::Float ? static_cast<int64_t>(a.f) : 0;
                if (a.kind == FmtArg::Str) throw std::runtime_error("%d format: a number is required");
                std::snprintf(buf, sizeof buf, (spec + "lld").c_str(), static_cast<long long>(iv));
                out += buf;
                break;
            }
            case 'x': case 'X': case 'o': {
                int64_t iv = a.kind == FmtArg::Int ? a.i : static_cast<int64_t>(a.f);
                std::snprintf(buf, sizeof buf, (spec + "ll" + conv).c_str(), static_cast<long long>(iv));
                out += buf;
                break;
            }
            case 'f': case 'F': case 'e': case 'E': case 'g': case 'G': {
                if (a.kind == FmtArg::Str) throw std::runtime_error("must be real number, not str");
                double fv = a.kind == FmtArg::Int ? static_cast<double>(a.i) : a.f;
                std::snprintf(buf, sizeof buf, (spec + conv).c_str(), fv);
                out += buf;
                break;
            }
            case 's': case 'r': {
                std::string sv = a.kind == FmtArg::Str ? a.s : a.kind == FmtArg::Int ? std::to_string(a.i) : py_float(a.f);
                std::string sspec = spec;
                auto dot = sspec.find('.');
                if (dot != std::string::npos) {
                    size_t prec = static_cast<size_t>(std::atoi(sspec.c_str() + dot + 1));
                    sv = u8_take(sv, prec);
                    sspec = sspec.substr(0, dot);
                }
                int width = 0;
                bool left = sspec.find('-') != std::string::npos;
                for (char c : sspec)
                    if (c >= '0' && c <= '9') width = width * 10 + (c - '0');
                size_t len = u8_len(sv);
                if (static_cast<size_t>(width) > len) {
                    std::string pad(static_cast<size_t>(width) - len, ' ');
                    sv = left ? sv + pad : pad + sv;
                }
                out += sv;
                break;
            }
            default: throw std::runtime_error(std::string("unsupported format character '") + conv + "'");
        }
        i = j;
    }
    if (ai < args.size()) throw std::runtime_error("not all arguments converted during string formatting");
    return out;
}

// ── URLs ─────────────────────────────────────────────────────────────────────
namespace {
bool always_safe(unsigned char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '.' ||
           c == '-' || c == '~';
}
int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
}  // namespace

std::string url_quote(std::string_view s, std::string_view safe) {
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : s) {
        if (always_safe(c) || safe.find(static_cast<char>(c)) != std::string_view::npos) {
            out += static_cast<char>(c);
        } else {
            out += '%';
            out += hex[c >> 4];
            out += hex[c & 15];
        }
    }
    return out;
}

std::string url_quote_plus(std::string_view s, std::string_view safe) {
    std::string withspace = std::string(safe) + " ";
    std::string q = url_quote(s, withspace);
    for (auto& c : q)
        if (c == ' ') c = '+';
    return q;
}

std::string url_unquote(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size()) {
            int h = hexval(s[i + 1]), l = hexval(s[i + 2]);
            if (h >= 0 && l >= 0) {
                out += static_cast<char>(h * 16 + l);
                i += 2;
                continue;
            }
        }
        out += s[i];
    }
    return out;
}

std::string url_unquote_plus(std::string_view s) {
    std::string t(s);
    for (auto& c : t)
        if (c == '+') c = ' ';
    return url_unquote(t);
}

std::vector<std::pair<std::string, std::string>> parse_qsl(std::string_view qs) {
    std::vector<std::pair<std::string, std::string>> out;
    for (auto& part : split(qs, "&")) {
        if (part.empty()) continue;
        auto eq = part.find('=');
        if (eq == std::string::npos)
            out.emplace_back(url_unquote_plus(part), "");
        else
            out.emplace_back(url_unquote_plus(part.substr(0, eq)), url_unquote_plus(part.substr(eq + 1)));
    }
    return out;
}

// ── random / hashing ─────────────────────────────────────────────────────────
std::string random_hex(size_t nbytes) {
    std::string raw(nbytes, '\0');
    if (RAND_bytes(reinterpret_cast<unsigned char*>(raw.data()), static_cast<int>(nbytes)) != 1)
        throw std::runtime_error("RAND_bytes failed");
    static const char* hex = "0123456789abcdef";
    std::string out;
    for (unsigned char c : raw) {
        out += hex[c >> 4];
        out += hex[c & 15];
    }
    return out;
}

std::string random_token(size_t nchars) {
    static const char* chars = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";
    std::string out;
    while (out.size() < nchars) {
        unsigned char b[32];
        RAND_bytes(b, sizeof b);
        for (unsigned char c : b)
            if (c < 248 && out.size() < nchars) out += chars[c % 62];
    }
    return out;
}

namespace {
std::string digest_hex(const EVP_MD* md, std::string_view data) {
    unsigned char out[EVP_MAX_MD_SIZE];
    unsigned int len = 0;
    EVP_Digest(data.data(), data.size(), out, &len, md, nullptr);
    static const char* hex = "0123456789abcdef";
    std::string s;
    for (unsigned i = 0; i < len; ++i) {
        s += hex[out[i] >> 4];
        s += hex[out[i] & 15];
    }
    return s;
}
}  // namespace

std::string sha1_hex(std::string_view data) { return digest_hex(EVP_sha1(), data); }
std::string sha256_hex(std::string_view data) { return digest_hex(EVP_sha256(), data); }

}  // namespace core
