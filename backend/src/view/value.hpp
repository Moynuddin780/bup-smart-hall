// Dynamic value for the template engine, with Python/Jinja semantics
// (truthiness, str(), ==, <, arithmetic, attribute and item access).
#pragma once
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

#include "core/datetime.hpp"

namespace view {

class Value;
struct Dict;
struct Callable;
class Object;

struct TemplateError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct CallArgs {
    std::vector<Value> pos;
    std::vector<std::pair<std::string, Value>> kw;
    // positional index i, else keyword `name`, else nullptr
    const Value* find(size_t i, std::string_view name) const;
    Value get(size_t i, std::string_view name, const Value& fallback) const;
    Value get(size_t i, std::string_view name) const;
};

using NativeFn = std::function<Value(const CallArgs&)>;

class Value {
public:
    struct Undef {};
    struct None {};
    struct Safe {                       // Markup: already HTML-safe text
        std::string s;
    };
    using List = std::vector<Value>;
    using ListP = std::shared_ptr<List>;
    struct Tuple {
        ListP items;
    };
    using DictP = std::shared_ptr<Dict>;
    using FnP = std::shared_ptr<const Callable>;
    using ObjP = std::shared_ptr<const Object>;

    enum class Type { Undefined, None, Bool, Int, Float, Str, Markup, List, Tuple, Dict, Callable, Object,
                      Date, DateTime, Time, TimeDelta };

    Value() : v_(Undef{}) {}
    Value(None) : v_(None{}) {}
    Value(bool b) : v_(b) {}
    Value(int i) : v_(static_cast<int64_t>(i)) {}
    Value(long i) : v_(static_cast<int64_t>(i)) {}
    Value(long long i) : v_(static_cast<int64_t>(i)) {}
    Value(unsigned i) : v_(static_cast<int64_t>(i)) {}
    Value(unsigned long i) : v_(static_cast<int64_t>(i)) {}
    Value(double d) : v_(d) {}
    Value(const char* s) : v_(std::string(s)) {}
    Value(std::string s) : v_(std::move(s)) {}
    Value(std::string_view s) : v_(std::string(s)) {}
    Value(Safe s) : v_(std::move(s)) {}
    Value(List l) : v_(std::make_shared<List>(std::move(l))) {}
    Value(ListP l) : v_(std::move(l)) {}
    Value(Tuple t) : v_(std::move(t)) {}
    Value(DictP d) : v_(std::move(d)) {}
    Value(FnP f) : v_(std::move(f)) {}
    Value(ObjP o) : v_(std::move(o)) {}
    template <typename T, typename = std::enable_if_t<std::is_base_of_v<Object, T>>>
    Value(std::shared_ptr<T> o) : v_(ObjP(std::move(o))) {}
    Value(core::Date d) : v_(d) {}
    Value(core::DateTime d) : v_(d) {}
    Value(core::Time t) : v_(t) {}
    Value(core::TimeDelta t) : v_(t) {}
    template <typename T>
    Value(const std::optional<T>& o) : v_(None{}) {
        if (o) *this = Value(*o);
    }

    static Value none() { return Value(None{}); }
    static Value undefined() { return Value(); }
    static Value safe(std::string s) { return Value(Safe{std::move(s)}); }
    static Value tuple(List items) { return Value(Tuple{std::make_shared<List>(std::move(items))}); }
    static Value list(List items = {}) { return Value(std::move(items)); }
    static Value function(std::string name, NativeFn fn);

    Type type() const { return static_cast<Type>(v_.index()); }
    bool is_undefined() const { return type() == Type::Undefined; }
    bool is_none() const { return type() == Type::None; }
    bool is_null() const { return is_undefined() || is_none(); }
    bool is_bool() const { return type() == Type::Bool; }
    bool is_int() const { return type() == Type::Int || type() == Type::Bool; }
    bool is_float() const { return type() == Type::Float; }
    bool is_number() const { return is_int() || is_float(); }
    bool is_str() const { return type() == Type::Str || type() == Type::Markup; }
    bool is_markup() const { return type() == Type::Markup; }
    bool is_list() const { return type() == Type::List; }
    bool is_tuple() const { return type() == Type::Tuple; }
    bool is_sequence() const { return is_list() || is_tuple(); }
    bool is_dict() const { return type() == Type::Dict; }
    bool is_callable() const { return type() == Type::Callable; }
    bool is_object() const { return type() == Type::Object; }

    bool as_bool() const { return std::get<bool>(v_); }
    int64_t as_int() const;                 // bool/int/float → int (truncates)
    double as_double() const;               // number → double
    const std::string& str() const;         // Str or Markup text
    const List& items() const;              // List or Tuple elements
    List& items_mut();
    const DictP& dict() const { return std::get<DictP>(v_); }
    const FnP& fn() const { return std::get<FnP>(v_); }
    const ObjP& obj() const { return std::get<ObjP>(v_); }
    const core::Date& date() const { return std::get<core::Date>(v_); }
    const core::DateTime& datetime() const { return std::get<core::DateTime>(v_); }
    const core::Time& time() const { return std::get<core::Time>(v_); }
    const core::TimeDelta& timedelta() const { return std::get<core::TimeDelta>(v_); }

    bool truthy() const;
    std::string to_string() const;         // Python str()
    std::string repr() const;               // Python repr()
    std::string type_name() const;

private:
    std::variant<Undef, None, bool, int64_t, double, std::string, Safe, ListP, Tuple, DictP, FnP, ObjP, core::Date,
                 core::DateTime, core::Time, core::TimeDelta>
        v_;
};

// Insertion-ordered dict with Python key equality (1 == 1.0 == True, dates, strings, tuples, objects).
struct Dict {
    std::vector<std::pair<Value, Value>> entries;
    std::unordered_map<std::string, size_t> index;

    Dict() = default;
    Dict(std::initializer_list<std::pair<std::string, Value>> init);
    static Value make(std::initializer_list<std::pair<std::string, Value>> init = {});

    const Value* find(const Value& key) const;
    Value* find(const Value& key);
    const Value* find(std::string_view key) const;
    Value* find(std::string_view key) { return const_cast<Value*>(static_cast<const Dict*>(this)->find(key)); }
    const Value* find(const char* key) const { return find(std::string_view(key)); }
    Value* find(const char* key) { return find(std::string_view(key)); }
    const Value* find(const std::string& key) const { return find(std::string_view(key)); }
    Value* find(const std::string& key) { return find(std::string_view(key)); }
    void set(const Value& key, Value val);
    void set(std::string_view key, Value val) { set(Value(key), std::move(val)); }
    void set(const char* key, Value val) { set(Value(key), std::move(val)); }
    void set(const std::string& key, Value val) { set(Value(key), std::move(val)); }
    Value get(const Value& key, const Value& fallback = Value::none()) const;
    bool erase(const Value& key);
    size_t size() const { return entries.size(); }
};

struct Callable {
    std::string name;
    NativeFn fn;
};

// Host objects (database rows, request, current_user …) exposed to templates.
class Object : public std::enable_shared_from_this<Object> {
public:
    virtual ~Object() = default;
    virtual Value attr(std::string_view name) const = 0;          // undefined() when missing
    virtual Value item(const Value& key) const { return attr(key.is_str() ? key.str() : key.to_string()); }
    virtual std::string type_name() const { return "object"; }
    virtual std::string identity() const;                         // equality & dict keys
    virtual std::string str() const;
    virtual bool truthy() const { return true; }
    virtual bool iterable() const { return false; }
    virtual Value::List iterate() const { return {}; }
};

// key used for Dict hashing and equality of hashable values
std::string key_repr(const Value& v);

// ── operators (Python semantics) ─────────────────────────────────────────────
bool py_eq(const Value& a, const Value& b);
bool py_lt(const Value& a, const Value& b);       // throws TemplateError for unorderable types
Value py_add(const Value& a, const Value& b);
Value py_sub(const Value& a, const Value& b);
Value py_mul(const Value& a, const Value& b);
Value py_div(const Value& a, const Value& b);
Value py_floordiv(const Value& a, const Value& b);
Value py_mod(const Value& a, const Value& b);
Value py_pow(const Value& a, const Value& b);
Value py_neg(const Value& a);
bool py_in(const Value& needle, const Value& hay);
Value::List py_iterate(const Value& v);            // for-loops, list(), etc.
int64_t py_len(const Value& v);

// Jinja attribute / item access with Python builtin methods (str.split, dict.items, date.strftime …)
Value get_attr(const Value& obj, std::string_view name);
Value get_item(const Value& obj, const Value& key);
Value call(const Value& fn, const CallArgs& args);

// JSON in Python's json.dumps style (sort_keys, ensure_ascii, ", " / ": " separators)
std::string to_json(const Value& v, bool sort_keys = true);
Value from_json_text(std::string_view text);       // parse JSON into Values

}  // namespace view
