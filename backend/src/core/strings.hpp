// String helpers with Python semantics (strip, split, lower, repr of floats, %-formatting, URL quoting).
#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace core {

std::string trim(std::string_view s);                       // str.strip()
std::string lower(std::string_view s);                      // ASCII lower
std::string upper(std::string_view s);
std::string title(std::string_view s);                      // str.title()
std::vector<std::string> split_ws(std::string_view s);      // str.split()
std::vector<std::string> split(std::string_view s, std::string_view sep, int maxsplit = -1);
std::string join(const std::vector<std::string>& parts, std::string_view sep);
std::string replace_all(std::string s, std::string_view from, std::string_view to);
bool starts_with(std::string_view s, std::string_view p);
bool ends_with(std::string_view s, std::string_view p);
bool contains(std::string_view s, std::string_view p);
bool icontains(std::string_view hay, std::string_view needle);   // SQL ILIKE '%needle%' for ASCII
bool is_digits(std::string_view s);

// UTF-8 aware length / slicing (Python len() and s[a:b] on str)
size_t u8_len(std::string_view s);
std::string u8_slice(std::string_view s, int64_t start, int64_t stop);   // already-normalised indices
std::string u8_take(std::string_view s, size_t n);                       // s[:n]
std::string u8_last(std::string_view s, size_t n);                       // s[-n:]

std::string html_escape(std::string_view s);                // markupsafe.escape

// Python repr()/str() of a float, e.g. 0.45 → "0.45", 2.0 → "2.0", 1e-05
std::string py_float(double v);
// Python format specs used by the app
std::string fixed(double v, int places);                    // f"{v:.Nf}"
std::string thousands(double v, int places);                // f"{v:,.Nf}"
// Python's round() (banker's rounding to N places on the binary value)
double py_round(double v, int places = 0);

// printf-style "%" formatting as Python does it ('%02d' % 3, '%.2f' % x, '%g', '%s')
struct FmtArg {
    enum Kind { Int, Float, Str } kind = Str;
    int64_t i = 0;
    double f = 0;
    std::string s;
};
std::string percent_format(std::string_view fmt, const std::vector<FmtArg>& args);

// URL encoding (urllib.parse)
std::string url_quote(std::string_view s, std::string_view safe = "/");
std::string url_quote_plus(std::string_view s, std::string_view safe = "");
std::string url_unquote(std::string_view s);
std::string url_unquote_plus(std::string_view s);
std::vector<std::pair<std::string, std::string>> parse_qsl(std::string_view qs);   // keep_blank_values=True

std::string random_hex(size_t nbytes);
std::string random_token(size_t nchars);                    // [A-Za-z0-9]
std::string sha1_hex(std::string_view data);
std::string sha256_hex(std::string_view data);

}  // namespace core
