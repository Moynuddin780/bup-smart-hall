#include "view/value.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <json.hpp>

#include "core/strings.hpp"

namespace view {

using core::Date;
using core::DateTime;
using core::Time;
using core::TimeDelta;

// ── CallArgs ─────────────────────────────────────────────────────────────────
const Value* CallArgs::find(size_t i, std::string_view name) const {
    if (i < pos.size()) return &pos[i];
    for (auto& [k, v] : kw)
        if (k == name) return &v;
    return nullptr;
}
Value CallArgs::get(size_t i, std::string_view name, const Value& fallback) const {
    const Value* p = find(i, name);
    return p ? *p : fallback;
}
Value CallArgs::get(size_t i, std::string_view name) const { return get(i, name, Value()); }

// ── Value basics ─────────────────────────────────────────────────────────────
Value Value::function(std::string name, NativeFn fn) {
    return Value(FnP(std::make_shared<Callable>(Callable{std::move(name), std::move(fn)})));
}

int64_t Value::as_int() const {
    switch (type()) {
        case Type::Bool: return as_bool() ? 1 : 0;
        case Type::Int: return std::get<int64_t>(v_);
        case Type::Float: return static_cast<int64_t>(std::get<double>(v_));
        default: throw TemplateError("expected a number, got " + type_name());
    }
}

double Value::as_double() const {
    switch (type()) {
        case Type::Bool: return as_bool() ? 1.0 : 0.0;
        case Type::Int: return static_cast<double>(std::get<int64_t>(v_));
        case Type::Float: return std::get<double>(v_);
        default: throw TemplateError("expected a number, got " + type_name());
    }
}

const std::string& Value::str() const {
    if (type() == Type::Str) return std::get<std::string>(v_);
    if (type() == Type::Markup) return std::get<Safe>(v_).s;
    throw TemplateError("expected a string, got " + type_name());
}

const Value::List& Value::items() const {
    if (type() == Type::List) return *std::get<ListP>(v_);
    if (type() == Type::Tuple) return *std::get<Tuple>(v_).items;
    throw TemplateError("expected a list, got " + type_name());
}

Value::List& Value::items_mut() {
    if (type() == Type::List) return *std::get<ListP>(v_);
    if (type() == Type::Tuple) return *std::get<Tuple>(v_).items;
    throw TemplateError("expected a list, got " + type_name());
}

std::string Value::type_name() const {
    switch (type()) {
        case Type::Undefined: return "Undefined";
        case Type::None: return "NoneType";
        case Type::Bool: return "bool";
        case Type::Int: return "int";
        case Type::Float: return "float";
        case Type::Str: return "str";
        case Type::Markup: return "Markup";
        case Type::List: return "list";
        case Type::Tuple: return "tuple";
        case Type::Dict: return "dict";
        case Type::Callable: return "function";
        case Type::Object: return obj()->type_name();
        case Type::Date: return "date";
        case Type::DateTime: return "datetime";
        case Type::Time: return "time";
        case Type::TimeDelta: return "timedelta";
    }
    return "?";
}

bool Value::truthy() const {
    switch (type()) {
        case Type::Undefined: case Type::None: return false;
        case Type::Bool: return as_bool();
        case Type::Int: return std::get<int64_t>(v_) != 0;
        case Type::Float: return std::get<double>(v_) != 0.0;
        case Type::Str: case Type::Markup: return !str().empty();
        case Type::List: case Type::Tuple: return !items().empty();
        case Type::Dict: return dict()->size() > 0;
        case Type::Object: return obj()->truthy();
        case Type::TimeDelta: return timedelta().us != 0;
        case Type::Time: return true;
        default: return true;
    }
}

namespace {
std::string td_str(const TimeDelta& td) {
    int64_t days = td.whole_days();
    int64_t rem = td.us - days * 86'400'000'000LL;
    int64_t secs = rem / 1'000'000, micros = rem % 1'000'000;
    char buf[64];
    std::snprintf(buf, sizeof buf, "%lld:%02lld:%02lld", static_cast<long long>(secs / 3600),
                  static_cast<long long>((secs / 60) % 60), static_cast<long long>(secs % 60));
    std::string out = buf;
    if (micros) {
        std::snprintf(buf, sizeof buf, ".%06lld", static_cast<long long>(micros));
        out += buf;
    }
    if (days) out = std::to_string(days) + (std::llabs(days) == 1 ? " day, " : " days, ") + out;
    return out;
}

std::string str_repr(const std::string& s) {
    bool has_sq = s.find('\'') != std::string::npos, has_dq = s.find('"') != std::string::npos;
    char q = (has_sq && !has_dq) ? '"' : '\'';
    std::string out(1, q);
    for (unsigned char c : s) {
        if (c == static_cast<unsigned char>(q) || c == '\\') {
            out += '\\';
            out += static_cast<char>(c);
        } else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else if (c == '\t') out += "\\t";
        else if (c < 0x20 || c == 0x7f) {
            char b[8];
            std::snprintf(b, sizeof b, "\\x%02x", c);
            out += b;
        } else out += static_cast<char>(c);
    }
    out += q;
    return out;
}
}  // namespace

std::string Value::to_string() const {
    switch (type()) {
        case Type::Undefined: return "";
        case Type::None: return "None";
        case Type::Bool: return as_bool() ? "True" : "False";
        case Type::Int: return std::to_string(std::get<int64_t>(v_));
        case Type::Float: return core::py_float(std::get<double>(v_));
        case Type::Str: case Type::Markup: return str();
        case Type::List: case Type::Tuple: case Type::Dict: return repr();
        case Type::Callable: return "<function " + fn()->name + ">";
        case Type::Object: return obj()->str();
        case Type::Date: return date().iso();
        case Type::DateTime: {
            const auto& dt = datetime();
            std::string s = dt.date.iso() + " " + core::strftime(dt.time, "%H:%M:%S");
            if (dt.time.micro) s += core::strftime(dt.time, ".%f");
            return s;
        }
        case Type::Time: return time().iso();
        case Type::TimeDelta: return td_str(timedelta());
    }
    return "";
}

std::string Value::repr() const {
    switch (type()) {
        case Type::Str: return str_repr(str());
        case Type::Markup: return "Markup(" + str_repr(str()) + ")";
        case Type::List: case Type::Tuple: {
            std::string out = is_list() ? "[" : "(";
            const auto& it = items();
            for (size_t i = 0; i < it.size(); ++i) {
                if (i) out += ", ";
                out += it[i].repr();
            }
            if (is_tuple() && it.size() == 1) out += ",";
            out += is_list() ? "]" : ")";
            return out;
        }
        case Type::Dict: {
            std::string out = "{";
            bool first = true;
            for (auto& [k, v] : dict()->entries) {
                if (!first) out += ", ";
                first = false;
                out += k.repr() + ": " + v.repr();
            }
            return out + "}";
        }
        case Type::Date: return "datetime.date(" + std::to_string(date().year) + ", " + std::to_string(date().month) + ", " + std::to_string(date().day) + ")";
        default: return to_string();
    }
}

// ── Dict ─────────────────────────────────────────────────────────────────────
std::string key_repr(const Value& v) {
    using T = Value::Type;
    switch (v.type()) {
        case T::Undefined: return "U";
        case T::None: return "N";
        case T::Bool: case T::Int: return "n" + std::to_string(v.as_int());
        case T::Float: {
            double d = v.as_double();
            if (std::isfinite(d) && d == std::floor(d) && std::fabs(d) < 9e18) return "n" + std::to_string(static_cast<int64_t>(d));
            return "f" + core::py_float(d);
        }
        case T::Str: case T::Markup: return "s" + v.str();
        case T::Tuple: case T::List: {
            std::string s = "T(";
            for (auto& x : v.items()) s += key_repr(x) + ",";
            return s + ")";
        }
        case T::Date: return "d" + v.date().iso();
        case T::DateTime: return "t" + v.datetime().db();
        case T::Time: return "h" + v.time().iso();
        case T::TimeDelta: return "D" + std::to_string(v.timedelta().us);
        case T::Object: return "o" + v.obj()->identity();
        default: return "?" + v.to_string();
    }
}

Dict::Dict(std::initializer_list<std::pair<std::string, Value>> init) {
    for (auto& [k, v] : init) set(Value(k), v);
}

Value Dict::make(std::initializer_list<std::pair<std::string, Value>> init) { return Value(std::make_shared<Dict>(init)); }

const Value* Dict::find(const Value& key) const {
    auto it = index.find(key_repr(key));
    return it == index.end() ? nullptr : &entries[it->second].second;
}
Value* Dict::find(const Value& key) {
    auto it = index.find(key_repr(key));
    return it == index.end() ? nullptr : &entries[it->second].second;
}
const Value* Dict::find(std::string_view key) const {
    auto it = index.find("s" + std::string(key));
    return it == index.end() ? nullptr : &entries[it->second].second;
}

void Dict::set(const Value& key, Value val) {
    std::string k = key_repr(key);
    auto it = index.find(k);
    if (it != index.end()) entries[it->second].second = std::move(val);
    else {
        index.emplace(std::move(k), entries.size());
        entries.emplace_back(key, std::move(val));
    }
}

Value Dict::get(const Value& key, const Value& fallback) const {
    const Value* p = find(key);
    return p ? *p : fallback;
}

bool Dict::erase(const Value& key) {
    auto it = index.find(key_repr(key));
    if (it == index.end()) return false;
    entries.erase(entries.begin() + static_cast<long>(it->second));
    index.clear();
    for (size_t i = 0; i < entries.size(); ++i) index.emplace(key_repr(entries[i].first), i);
    return true;
}

std::string Object::identity() const {
    char buf[32];
    std::snprintf(buf, sizeof buf, "%p", static_cast<const void*>(this));
    return buf;
}
std::string Object::str() const { return "<" + type_name() + ">"; }

// ── operators ────────────────────────────────────────────────────────────────
bool py_eq(const Value& a, const Value& b) {
    using T = Value::Type;
    if (a.is_number() && b.is_number()) {
        if (a.is_int() && b.is_int()) return a.as_int() == b.as_int();
        return a.as_double() == b.as_double();
    }
    if (a.is_str() && b.is_str()) return a.str() == b.str();
    if (a.type() != b.type()) return false;
    switch (a.type()) {
        case T::Undefined: case T::None: return true;
        case T::List: case T::Tuple: {
            const auto& x = a.items();
            const auto& y = b.items();
            if (x.size() != y.size()) return false;
            for (size_t i = 0; i < x.size(); ++i)
                if (!py_eq(x[i], y[i])) return false;
            return true;
        }
        case T::Dict: {
            const auto& x = *a.dict();
            const auto& y = *b.dict();
            if (x.size() != y.size()) return false;
            for (auto& [k, v] : x.entries) {
                const Value* o = y.find(k);
                if (!o || !py_eq(v, *o)) return false;
            }
            return true;
        }
        case T::Date: return a.date() == b.date();
        case T::DateTime: return a.datetime() == b.datetime();
        case T::Time: return a.time() == b.time();
        case T::TimeDelta: return a.timedelta() == b.timedelta();
        case T::Object: return a.obj()->identity() == b.obj()->identity() && a.obj()->type_name() == b.obj()->type_name();
        case T::Callable: return a.fn() == b.fn();
        default: return false;
    }
}

bool py_lt(const Value& a, const Value& b) {
    using T = Value::Type;
    if (a.is_number() && b.is_number()) {
        if (a.is_int() && b.is_int()) return a.as_int() < b.as_int();
        return a.as_double() < b.as_double();
    }
    if (a.is_str() && b.is_str()) return a.str() < b.str();
    if (a.type() == b.type()) {
        switch (a.type()) {
            case T::Date: return a.date() < b.date();
            case T::DateTime: return a.datetime() < b.datetime();
            case T::Time: return a.time() < b.time();
            case T::TimeDelta: return a.timedelta() < b.timedelta();
            case T::List: case T::Tuple: {
                const auto& x = a.items();
                const auto& y = b.items();
                for (size_t i = 0; i < x.size() && i < y.size(); ++i) {
                    if (py_lt(x[i], y[i])) return true;
                    if (py_lt(y[i], x[i])) return false;
                }
                return x.size() < y.size();
            }
            default: break;
        }
    }
    throw TemplateError("'<' not supported between instances of '" + a.type_name() + "' and '" + b.type_name() + "'");
}

namespace {
[[noreturn]] void bad_op(const char* op, const Value& a, const Value& b) {
    throw TemplateError(std::string("unsupported operand type(s) for ") + op + ": '" + a.type_name() + "' and '" + b.type_name() + "'");
}
int64_t floordiv_i(int64_t a, int64_t b) { return a / b - ((a % b != 0) && ((a < 0) != (b < 0))); }
}  // namespace

Value py_add(const Value& a, const Value& b) {
    using T = Value::Type;
    if (a.is_number() && b.is_number()) {
        if (a.is_int() && b.is_int()) return Value(a.as_int() + b.as_int());
        return Value(a.as_double() + b.as_double());
    }
    if (a.is_str() && b.is_str()) {
        if (a.is_markup() || b.is_markup())
            return Value::safe((a.is_markup() ? a.str() : core::html_escape(a.str())) +
                               (b.is_markup() ? b.str() : core::html_escape(b.str())));
        return Value(a.str() + b.str());
    }
    if (a.is_list() && b.is_list()) {
        Value::List out = a.items();
        out.insert(out.end(), b.items().begin(), b.items().end());
        return Value(std::move(out));
    }
    if (a.is_tuple() && b.is_tuple()) {
        Value::List out = a.items();
        out.insert(out.end(), b.items().begin(), b.items().end());
        return Value::tuple(std::move(out));
    }
    if (b.type() == T::TimeDelta) {
        if (a.type() == T::DateTime) return Value(a.datetime() + b.timedelta());
        if (a.type() == T::Date) return Value(a.date().add_days(b.timedelta().whole_days()));
        if (a.type() == T::TimeDelta) return Value(a.timedelta() + b.timedelta());
    }
    bad_op("+", a, b);
}

Value py_sub(const Value& a, const Value& b) {
    using T = Value::Type;
    if (a.is_number() && b.is_number()) {
        if (a.is_int() && b.is_int()) return Value(a.as_int() - b.as_int());
        return Value(a.as_double() - b.as_double());
    }
    if (a.type() == T::DateTime && b.type() == T::DateTime) return Value(a.datetime() - b.datetime());
    if (a.type() == T::Date && b.type() == T::Date) return Value(a.date() - b.date());
    if (b.type() == T::TimeDelta) {
        if (a.type() == T::DateTime) return Value(a.datetime() - b.timedelta());
        if (a.type() == T::Date) return Value(a.date().add_days(-b.timedelta().whole_days()));
        if (a.type() == T::TimeDelta) return Value(a.timedelta() - b.timedelta());
    }
    bad_op("-", a, b);
}

Value py_mul(const Value& a, const Value& b) {
    if (a.is_number() && b.is_number()) {
        if (a.is_int() && b.is_int()) return Value(a.as_int() * b.as_int());
        return Value(a.as_double() * b.as_double());
    }
    if (a.is_str() && b.is_int()) {
        std::string out;
        for (int64_t i = 0; i < b.as_int(); ++i) out += a.str();
        return Value(out);
    }
    if (a.is_list() && b.is_int()) {
        Value::List out;
        for (int64_t i = 0; i < b.as_int(); ++i) out.insert(out.end(), a.items().begin(), a.items().end());
        return Value(std::move(out));
    }
    bad_op("*", a, b);
}

Value py_div(const Value& a, const Value& b) {
    if (a.is_number() && b.is_number()) {
        if (b.as_double() == 0) throw TemplateError("division by zero");
        return Value(a.as_double() / b.as_double());
    }
    bad_op("/", a, b);
}

Value py_floordiv(const Value& a, const Value& b) {
    if (a.is_number() && b.is_number()) {
        if (b.as_double() == 0) throw TemplateError("integer division or modulo by zero");
        if (a.is_int() && b.is_int()) return Value(floordiv_i(a.as_int(), b.as_int()));
        return Value(std::floor(a.as_double() / b.as_double()));
    }
    bad_op("//", a, b);
}

Value py_mod(const Value& a, const Value& b) {
    if (a.is_number() && b.is_number()) {
        if (b.as_double() == 0) throw TemplateError("integer division or modulo by zero");
        if (a.is_int() && b.is_int()) {
            int64_t x = a.as_int(), y = b.as_int();
            return Value(x - floordiv_i(x, y) * y);
        }
        double x = a.as_double(), y = b.as_double();
        double r = std::fmod(x, y);
        if (r != 0 && ((r < 0) != (y < 0))) r += y;
        return Value(r);
    }
    if (a.is_str()) {   // "%s" % x
        std::vector<core::FmtArg> args;
        auto add = [&](const Value& x) {
            core::FmtArg f;
            if (x.is_int() && !x.is_bool()) { f.kind = core::FmtArg::Int; f.i = x.as_int(); }
            else if (x.is_float()) { f.kind = core::FmtArg::Float; f.f = x.as_double(); }
            else { f.kind = core::FmtArg::Str; f.s = x.to_string(); }
            args.push_back(f);
        };
        if (b.is_tuple()) for (auto& x : b.items()) add(x);
        else add(b);
        try {
            return Value(core::percent_format(a.str(), args));
        } catch (const std::exception& e) {
            throw TemplateError(e.what());
        }
    }
    bad_op("%", a, b);
}

Value py_pow(const Value& a, const Value& b) {
    if (a.is_number() && b.is_number()) {
        if (a.is_int() && b.is_int() && b.as_int() >= 0) {
            int64_t r = 1;
            for (int64_t i = 0; i < b.as_int(); ++i) r *= a.as_int();
            return Value(r);
        }
        return Value(std::pow(a.as_double(), b.as_double()));
    }
    bad_op("**", a, b);
}

Value py_neg(const Value& a) {
    if (a.is_int()) return Value(-a.as_int());
    if (a.is_float()) return Value(-a.as_double());
    if (a.type() == Value::Type::TimeDelta) return Value(-a.timedelta());
    throw TemplateError("bad operand type for unary -: '" + a.type_name() + "'");
}

Value::List py_iterate(const Value& v) {
    using T = Value::Type;
    switch (v.type()) {
        case T::Undefined: return {};
        case T::List: case T::Tuple: return v.items();
        case T::Dict: {
            Value::List out;
            for (auto& [k, _] : v.dict()->entries) out.push_back(k);
            return out;
        }
        case T::Str: case T::Markup: {
            Value::List out;
            const std::string& s = v.str();
            for (size_t i = 0; i < s.size();) {
                size_t j = i + 1;
                while (j < s.size() && (static_cast<unsigned char>(s[j]) & 0xC0) == 0x80) ++j;
                out.emplace_back(s.substr(i, j - i));
                i = j;
            }
            return out;
        }
        case T::Object:
            if (v.obj()->iterable()) return v.obj()->iterate();
            break;
        default: break;
    }
    throw TemplateError("'" + v.type_name() + "' object is not iterable");
}

int64_t py_len(const Value& v) {
    using T = Value::Type;
    switch (v.type()) {
        case T::Str: case T::Markup: return static_cast<int64_t>(core::u8_len(v.str()));
        case T::List: case T::Tuple: return static_cast<int64_t>(v.items().size());
        case T::Dict: return static_cast<int64_t>(v.dict()->size());
        case T::Undefined: return 0;
        case T::Object:
            if (v.obj()->iterable()) return static_cast<int64_t>(v.obj()->iterate().size());
            break;
        default: break;
    }
    throw TemplateError("object of type '" + v.type_name() + "' has no len()");
}

bool py_in(const Value& needle, const Value& hay) {
    using T = Value::Type;
    switch (hay.type()) {
        case T::Str: case T::Markup:
            if (!needle.is_str()) throw TemplateError("'in <string>' requires string as left operand");
            return hay.str().find(needle.str()) != std::string::npos;
        case T::Dict: return hay.dict()->find(needle) != nullptr;
        case T::Undefined: return false;
        default:
            for (auto& x : py_iterate(hay))
                if (py_eq(x, needle)) return true;
            return false;
    }
}

Value call(const Value& fn, const CallArgs& args) {
    if (!fn.is_callable()) {
        if (fn.is_undefined()) throw TemplateError("tried to call an undefined value");
        throw TemplateError("'" + fn.type_name() + "' object is not callable");
    }
    return fn.fn()->fn(args);
}

// ── builtin attributes / methods ─────────────────────────────────────────────
namespace {
Value method(const char* name, NativeFn fn) { return Value::function(name, std::move(fn)); }

Value str_attr(const Value& self, std::string_view name) {
    std::string s = self.str();
    bool safe = self.is_markup();
    auto wrap = [safe](std::string r) { return safe ? Value::safe(std::move(r)) : Value(std::move(r)); };
    if (name == "strip" || name == "lstrip" || name == "rstrip") {
        std::string n(name);
        return method(n.c_str(), [s, n, wrap](const CallArgs& a) {
            std::string chars = a.find(0, "chars") && !a.get(0, "chars").is_null() ? a.get(0, "chars").str() : " \t\n\r\f\v";
            size_t b = 0, e = s.size();
            if (n != "rstrip") while (b < e && chars.find(s[b]) != std::string::npos) ++b;
            if (n != "lstrip") while (e > b && chars.find(s[e - 1]) != std::string::npos) --e;
            return wrap(s.substr(b, e - b));
        });
    }
    if (name == "split") {
        return method("split", [s](const CallArgs& a) {
            Value sep = a.get(0, "sep", Value::none());
            int maxsplit = static_cast<int>(a.get(1, "maxsplit", Value(-1)).as_int());
            Value::List out;
            std::vector<std::string> parts = sep.is_null() ? core::split_ws(s) : core::split(s, sep.str(), maxsplit);
            for (auto& p : parts) out.emplace_back(p);
            return Value(std::move(out));
        });
    }
    if (name == "lower") return method("lower", [s, wrap](const CallArgs&) { return wrap(core::lower(s)); });
    if (name == "upper") return method("upper", [s, wrap](const CallArgs&) { return wrap(core::upper(s)); });
    if (name == "title") return method("title", [s, wrap](const CallArgs&) { return wrap(core::title(s)); });
    if (name == "capitalize")
        return method("capitalize", [s, wrap](const CallArgs&) {
            std::string r = core::lower(s);
            if (!r.empty() && r[0] >= 'a' && r[0] <= 'z') r[0] = static_cast<char>(r[0] - 32);
            return wrap(r);
        });
    if (name == "startswith")
        return method("startswith", [s](const CallArgs& a) { return Value(core::starts_with(s, a.get(0, "prefix").str())); });
    if (name == "endswith")
        return method("endswith", [s](const CallArgs& a) { return Value(core::ends_with(s, a.get(0, "suffix").str())); });
    if (name == "replace")
        return method("replace", [s, wrap](const CallArgs& a) {
            return wrap(core::replace_all(s, a.get(0, "old").str(), a.get(1, "new").str()));
        });
    if (name == "isdigit") return method("isdigit", [s](const CallArgs&) { return Value(core::is_digits(s)); });
    if (name == "join")
        return method("join", [s](const CallArgs& a) {
            std::vector<std::string> parts;
            for (auto& x : py_iterate(a.get(0, "iterable"))) parts.push_back(x.to_string());
            return Value(core::join(parts, s));
        });
    if (name == "count")
        return method("count", [s](const CallArgs& a) {
            std::string sub = a.get(0, "sub").str();
            int64_t n = 0;
            for (size_t p = 0; !sub.empty() && (p = s.find(sub, p)) != std::string::npos; p += sub.size()) ++n;
            return Value(n);
        });
    if (name == "find")
        return method("find", [s](const CallArgs& a) {
            auto p = s.find(a.get(0, "sub").str());
            return Value(p == std::string::npos ? int64_t(-1) : static_cast<int64_t>(core::u8_len(s.substr(0, p))));
        });
    if (name == "zfill")
        return method("zfill", [s](const CallArgs& a) {
            int64_t w = a.get(0, "width").as_int();
            std::string r = s;
            while (static_cast<int64_t>(core::u8_len(r)) < w) r.insert(r.begin(), '0');
            return Value(r);
        });
    return Value();
}

Value dict_attr(const Value& self, std::string_view name) {
    auto d = self.dict();
    if (name == "get")
        return method("get", [d](const CallArgs& a) { return d->get(a.get(0, "key"), a.get(1, "default", Value::none())); });
    if (name == "items")
        return method("items", [d](const CallArgs&) {
            Value::List out;
            for (auto& [k, v] : d->entries) out.push_back(Value::tuple({k, v}));
            return Value(std::move(out));
        });
    if (name == "keys")
        return method("keys", [d](const CallArgs&) {
            Value::List out;
            for (auto& [k, _] : d->entries) out.push_back(k);
            return Value(std::move(out));
        });
    if (name == "values")
        return method("values", [d](const CallArgs&) {
            Value::List out;
            for (auto& [_, v] : d->entries) out.push_back(v);
            return Value(std::move(out));
        });
    if (name == "update")
        return method("update", [d](const CallArgs& a) {
            if (!a.pos.empty() && a.pos[0].is_dict())
                for (auto& [k, v] : a.pos[0].dict()->entries) d->set(k, v);
            for (auto& [k, v] : a.kw) d->set(Value(k), v);
            return Value::none();
        });
    if (name == "to_dict" || name == "copy")
        return method("copy", [d](const CallArgs&) { return Value(std::make_shared<Dict>(*d)); });
    if (name == "pop")
        return method("pop", [d](const CallArgs& a) {
            Value k = a.get(0, "key");
            Value out = d->get(k, a.get(1, "default"));
            d->erase(k);
            return out;
        });
    if (name == "setdefault")
        return method("setdefault", [d](const CallArgs& a) {
            Value k = a.get(0, "key");
            if (const Value* p = d->find(k)) return *p;
            d->set(k, a.get(1, "default", Value::none()));
            return *d->find(k);
        });
    const Value* p = d->find(Value(name));
    return p ? *p : Value();
}

Value list_attr(const Value& self, std::string_view name) {
    if (name == "append" && self.is_list()) {
        Value s = self;
        return method("append", [s](const CallArgs& a) mutable {
            s.items_mut().push_back(a.get(0, "x"));
            return Value::none();
        });
    }
    if (name == "index")
        return method("index", [self](const CallArgs& a) {
            const auto& it = self.items();
            for (size_t i = 0; i < it.size(); ++i)
                if (py_eq(it[i], a.get(0, "x"))) return Value(static_cast<int64_t>(i));
            throw TemplateError("value is not in list");
        });
    if (name == "count")
        return method("count", [self](const CallArgs& a) {
            int64_t n = 0;
            for (auto& x : self.items()) n += py_eq(x, a.get(0, "x"));
            return Value(n);
        });
    return Value();
}

Value date_attr(const Date& d, std::string_view name) {
    if (name == "year") return Value(d.year);
    if (name == "month") return Value(d.month);
    if (name == "day") return Value(d.day);
    if (name == "strftime")
        return method("strftime", [d](const CallArgs& a) { return Value(core::strftime(d, a.get(0, "format").str())); });
    if (name == "isoformat") return method("isoformat", [d](const CallArgs&) { return Value(d.iso()); });
    if (name == "weekday") return method("weekday", [d](const CallArgs&) { return Value(d.weekday()); });
    if (name == "isoweekday") return method("isoweekday", [d](const CallArgs&) { return Value(d.weekday() + 1); });
    if (name == "replace")
        return method("replace", [d](const CallArgs& a) {
            Date r = d;
            if (auto y = a.find(99, "year")) r.year = static_cast<int>(y->as_int());
            if (auto m = a.find(99, "month")) r.month = static_cast<int>(m->as_int());
            if (auto x = a.find(99, "day")) r.day = static_cast<int>(x->as_int());
            if (!Date::valid(r.year, r.month, r.day)) throw TemplateError("day is out of range for month");
            return Value(r);
        });
    return Value();
}

Value datetime_attr(const DateTime& dt, std::string_view name) {
    if (name == "hour") return Value(dt.time.hour);
    if (name == "minute") return Value(dt.time.minute);
    if (name == "second") return Value(dt.time.second);
    if (name == "microsecond") return Value(dt.time.micro);
    if (name == "date") return method("date", [dt](const CallArgs&) { return Value(dt.date); });
    if (name == "time") return method("time", [dt](const CallArgs&) { return Value(dt.time); });
    if (name == "strftime")
        return method("strftime", [dt](const CallArgs& a) { return Value(core::strftime(dt, a.get(0, "format").str())); });
    if (name == "isoformat") return method("isoformat", [dt](const CallArgs&) { return Value(dt.iso()); });
    if (name == "timestamp")
        return method("timestamp", [dt](const CallArgs&) { return Value(static_cast<double>(dt.micros()) / 1e6); });
    return date_attr(dt.date, name);
}

Value time_attr(const Time& t, std::string_view name) {
    if (name == "hour") return Value(t.hour);
    if (name == "minute") return Value(t.minute);
    if (name == "second") return Value(t.second);
    if (name == "strftime")
        return method("strftime", [t](const CallArgs& a) { return Value(core::strftime(t, a.get(0, "format").str())); });
    if (name == "isoformat") return method("isoformat", [t](const CallArgs&) { return Value(t.iso()); });
    return Value();
}

Value td_attr(const TimeDelta& td, std::string_view name) {
    if (name == "total_seconds") return method("total_seconds", [td](const CallArgs&) { return Value(td.total_seconds()); });
    if (name == "days") return Value(td.whole_days());
    if (name == "seconds") return Value((td.us - td.whole_days() * 86'400'000'000LL) / 1'000'000);
    if (name == "microseconds") return Value(td.us % 1'000'000);
    return Value();
}
}  // namespace

Value get_attr(const Value& obj, std::string_view name) {
    using T = Value::Type;
    switch (obj.type()) {
        case T::Str: case T::Markup: return str_attr(obj, name);
        case T::Dict: return dict_attr(obj, name);
        case T::List: case T::Tuple: return list_attr(obj, name);
        case T::Date: return date_attr(obj.date(), name);
        case T::DateTime: return datetime_attr(obj.datetime(), name);
        case T::Time: return time_attr(obj.time(), name);
        case T::TimeDelta: return td_attr(obj.timedelta(), name);
        case T::Object: return obj.obj()->attr(name);
        default: return Value();
    }
}

Value get_item(const Value& obj, const Value& key) {
    using T = Value::Type;
    switch (obj.type()) {
        case T::List: case T::Tuple: {
            if (!key.is_int()) return key.is_str() ? get_attr(obj, key.str()) : Value();
            const auto& it = obj.items();
            int64_t i = key.as_int();
            if (i < 0) i += static_cast<int64_t>(it.size());
            if (i < 0 || i >= static_cast<int64_t>(it.size())) return Value();
            return it[static_cast<size_t>(i)];
        }
        case T::Dict: {
            if (const Value* p = obj.dict()->find(key)) return *p;
            return key.is_str() ? get_attr(obj, key.str()) : Value();
        }
        case T::Str: case T::Markup: {
            if (!key.is_int()) return key.is_str() ? get_attr(obj, key.str()) : Value();
            int64_t n = static_cast<int64_t>(core::u8_len(obj.str()));
            int64_t i = key.as_int();
            if (i < 0) i += n;
            if (i < 0 || i >= n) return Value();
            return Value(core::u8_slice(obj.str(), i, i + 1));
        }
        case T::Object: {
            Value v = obj.obj()->item(key);
            if (v.is_undefined() && key.is_str()) v = obj.obj()->attr(key.str());
            return v;
        }
        default:
            return key.is_str() ? get_attr(obj, key.str()) : Value();
    }
}

// ── JSON ─────────────────────────────────────────────────────────────────────
namespace {
void json_str(std::string& out, const std::string& s) {
    out += '"';
    for (size_t i = 0; i < s.size();) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        if (c < 0x80) {
            switch (c) {
                case '"': out += "\\\""; break;
                case '\\': out += "\\\\"; break;
                case '\n': out += "\\n"; break;
                case '\r': out += "\\r"; break;
                case '\t': out += "\\t"; break;
                case '\b': out += "\\b"; break;
                case '\f': out += "\\f"; break;
                default:
                    if (c < 0x20) {
                        char b[8];
                        std::snprintf(b, sizeof b, "\\u%04x", c);
                        out += b;
                    } else out += static_cast<char>(c);
            }
            ++i;
            continue;
        }
        // decode UTF-8 → code point
        uint32_t cp = 0;
        int len = (c >= 0xF0) ? 4 : (c >= 0xE0) ? 3 : (c >= 0xC0) ? 2 : 1;
        cp = (len == 4) ? (c & 0x07) : (len == 3) ? (c & 0x0F) : (len == 2) ? (c & 0x1F) : c;
        for (int k = 1; k < len && i + static_cast<size_t>(k) < s.size(); ++k)
            cp = (cp << 6) | (static_cast<unsigned char>(s[i + static_cast<size_t>(k)]) & 0x3F);
        i += static_cast<size_t>(len);
        char b[16];
        if (cp >= 0x10000) {
            cp -= 0x10000;
            std::snprintf(b, sizeof b, "\\u%04x\\u%04x", 0xD800 + (cp >> 10), 0xDC00 + (cp & 0x3FF));
        } else {
            std::snprintf(b, sizeof b, "\\u%04x", cp);
        }
        out += b;
    }
    out += '"';
}

void json_val(std::string& out, const Value& v, bool sort_keys) {
    using T = Value::Type;
    switch (v.type()) {
        case T::Undefined: case T::None: out += "null"; break;
        case T::Bool: out += v.as_bool() ? "true" : "false"; break;
        case T::Int: out += std::to_string(v.as_int()); break;
        case T::Float: {
            double d = v.as_double();
            if (std::isnan(d)) out += "NaN";
            else if (std::isinf(d)) out += d > 0 ? "Infinity" : "-Infinity";
            else out += core::py_float(d);
            break;
        }
        case T::Str: case T::Markup: json_str(out, v.str()); break;
        case T::List: case T::Tuple: {
            out += '[';
            bool first = true;
            for (auto& x : v.items()) {
                if (!first) out += ", ";
                first = false;
                json_val(out, x, sort_keys);
            }
            out += ']';
            break;
        }
        case T::Dict: {
            std::vector<std::pair<std::string, const Value*>> kv;
            for (auto& [k, x] : v.dict()->entries) kv.emplace_back(k.is_str() ? k.str() : k.to_string(), &x);
            if (sort_keys) std::stable_sort(kv.begin(), kv.end(), [](auto& a, auto& b) { return a.first < b.first; });
            out += '{';
            bool first = true;
            for (auto& [k, x] : kv) {
                if (!first) out += ", ";
                first = false;
                json_str(out, k);
                out += ": ";
                json_val(out, *x, sort_keys);
            }
            out += '}';
            break;
        }
        case T::Date: json_str(out, core::strftime(v.date(), "%a, %d %b %Y 00:00:00 GMT")); break;
        case T::DateTime: json_str(out, core::strftime(v.datetime(), "%a, %d %b %Y %H:%M:%S GMT")); break;
        default: json_str(out, v.to_string()); break;
    }
}

Value from_nl(const nlohmann::ordered_json& j) {
    switch (j.type()) {
        case nlohmann::ordered_json::value_t::null: return Value::none();
        case nlohmann::ordered_json::value_t::boolean: return Value(j.get<bool>());
        case nlohmann::ordered_json::value_t::number_integer: return Value(j.get<int64_t>());
        case nlohmann::ordered_json::value_t::number_unsigned: return Value(static_cast<int64_t>(j.get<uint64_t>()));
        case nlohmann::ordered_json::value_t::number_float: return Value(j.get<double>());
        case nlohmann::ordered_json::value_t::string: return Value(j.get<std::string>());
        case nlohmann::ordered_json::value_t::array: {
            Value::List out;
            for (auto& x : j) out.push_back(from_nl(x));
            return Value(std::move(out));
        }
        case nlohmann::ordered_json::value_t::object: {
            auto d = std::make_shared<Dict>();
            for (auto it = j.begin(); it != j.end(); ++it) d->set(Value(it.key()), from_nl(it.value()));
            return Value(d);
        }
        default: return Value::none();
    }
}
}  // namespace

std::string to_json(const Value& v, bool sort_keys) {
    std::string out;
    json_val(out, v, sort_keys);
    return out;
}

Value from_json_text(std::string_view text) {
    auto j = nlohmann::ordered_json::parse(text.begin(), text.end(), nullptr, false);
    if (j.is_discarded()) throw TemplateError("invalid JSON");
    return from_nl(j);
}

}  // namespace view
