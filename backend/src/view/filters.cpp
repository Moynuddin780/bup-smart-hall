// Jinja2 builtin filters and tests (Flask flavour: tojson is HTML-safe JSON).
#include <algorithm>
#include <cmath>

#include "core/strings.hpp"
#include "view/template.hpp"

namespace view {

namespace {

Value text_result(const Value& input, std::string s) { return input.is_markup() ? Value::safe(std::move(s)) : Value(std::move(s)); }

// attribute=… helper: "a.b" paths, dict keys or attributes (environment.getitem semantics)
Value attr_path(const Value& item, const Value& attribute) {
    if (attribute.is_int()) return get_item(item, attribute);
    Value cur = item;
    for (auto& part : core::split(attribute.to_string(), ".")) {
        Value key = core::is_digits(part) ? Value(static_cast<int64_t>(std::stoll(part))) : Value(part);
        cur = get_item(cur, key);
    }
    return cur;
}

Value sum_values(const Value::List& items) {
    Value total(int64_t(0));
    for (auto& x : items) total = py_add(total, x);
    return total;
}

bool run_test(Environment& env, const std::string& name, const Value& v, const CallArgs& args) {
    const TestFn* t = env.test(name);
    if (!t) throw TemplateError("no test named '" + name + "'");
    return (*t)(v, args);
}

Value::List select_impl(Environment& env, const Value& input, const CallArgs& args, bool by_attr, bool keep) {
    Value::List out;
    size_t first_test_arg = by_attr ? 1 : 0;
    Value attribute = by_attr ? args.get(0, "attribute") : Value();
    std::string test = args.pos.size() > first_test_arg ? args.pos[first_test_arg].to_string() : "";
    CallArgs targs;
    for (size_t i = first_test_arg + 1; i < args.pos.size(); ++i) targs.pos.push_back(args.pos[i]);
    for (auto& item : py_iterate(input)) {
        Value v = by_attr ? attr_path(item, attribute) : item;
        bool ok = test.empty() ? v.truthy() : run_test(env, test, v, targs);
        if (ok == keep) out.push_back(item);
    }
    return out;
}

Value int_of(const Value& v, const Value& dflt) {
    if (v.is_int()) return Value(v.as_int());
    if (v.is_float()) return Value(static_cast<int64_t>(v.as_double()));
    if (v.is_str()) {
        std::string s = core::trim(v.str());
        try {
            size_t used = 0;
            long long i = std::stoll(s, &used);
            if (used == s.size()) return Value(static_cast<int64_t>(i));
        } catch (...) {
        }
        try {
            size_t used = 0;
            double d = std::stod(s, &used);
            if (used == s.size()) return Value(static_cast<int64_t>(d));
        } catch (...) {
        }
    }
    return dflt;
}

std::string htmlsafe_json(const Value& v) {
    std::string j = to_json(v, true);
    std::string out;
    for (char c : j) {
        switch (c) {
            case '<': out += "\\u003c"; break;
            case '>': out += "\\u003e"; break;
            case '&': out += "\\u0026"; break;
            case '\'': out += "\\u0027"; break;
            default: out += c;
        }
    }
    return out;
}

}  // namespace

void register_builtin_filters(Environment& env) {
    env.add_filter("length", [](Environment&, const Value& v, const CallArgs&) { return Value(py_len(v)); });
    env.add_filter("count", [](Environment&, const Value& v, const CallArgs&) { return Value(py_len(v)); });
    env.add_filter("list", [](Environment&, const Value& v, const CallArgs&) { return Value(py_iterate(v)); });
    env.add_filter("string", [](Environment&, const Value& v, const CallArgs&) { return v.is_markup() ? v : Value(v.to_string()); });
    env.add_filter("safe", [](Environment&, const Value& v, const CallArgs&) { return v.is_markup() ? v : Value::safe(v.to_string()); });
    auto esc = [](Environment&, const Value& v, const CallArgs&) { return v.is_markup() ? v : Value::safe(core::html_escape(v.to_string())); };
    env.add_filter("e", esc);
    env.add_filter("escape", esc);
    env.add_filter("lower", [](Environment&, const Value& v, const CallArgs&) { return text_result(v, core::lower(v.to_string())); });
    env.add_filter("upper", [](Environment&, const Value& v, const CallArgs&) { return text_result(v, core::upper(v.to_string())); });
    env.add_filter("title", [](Environment&, const Value& v, const CallArgs&) { return text_result(v, core::title(v.to_string())); });
    env.add_filter("capitalize", [](Environment&, const Value& v, const CallArgs&) {
        std::string s = core::lower(v.to_string());
        if (!s.empty() && s[0] >= 'a' && s[0] <= 'z') s[0] = static_cast<char>(s[0] - 32);
        return text_result(v, s);
    });
    env.add_filter("trim", [](Environment&, const Value& v, const CallArgs&) { return text_result(v, core::trim(v.to_string())); });
    env.add_filter("replace", [](Environment&, const Value& v, const CallArgs& a) {
        Value oldv = a.get(0, "old"), newv = a.get(1, "new");
        if (v.is_markup()) {
            return Value::safe(core::replace_all(v.str(), escape_value(oldv), escape_value(newv)));
        }
        return Value(core::replace_all(v.to_string(), oldv.to_string(), newv.to_string()));
    });
    auto dflt = [](Environment&, const Value& v, const CallArgs& a) {
        bool boolean = a.get(1, "boolean", Value(false)).truthy();
        if (v.is_undefined() || (boolean && !v.truthy())) return a.get(0, "default_value", Value(""));
        return v;
    };
    env.add_filter("default", dflt);
    env.add_filter("d", dflt);
    env.add_filter("int", [](Environment&, const Value& v, const CallArgs& a) { return int_of(v, a.get(0, "default", Value(int64_t(0)))); });
    env.add_filter("float", [](Environment&, const Value& v, const CallArgs& a) {
        if (v.is_number()) return Value(v.as_double());
        try {
            return Value(std::stod(v.to_string()));
        } catch (...) {
            return a.get(0, "default", Value(0.0));
        }
    });
    env.add_filter("abs", [](Environment&, const Value& v, const CallArgs&) {
        return v.is_int() ? Value(std::llabs(v.as_int())) : Value(std::fabs(v.as_double()));
    });
    env.add_filter("round", [](Environment&, const Value& v, const CallArgs& a) {
        int prec = static_cast<int>(a.get(0, "precision", Value(0)).as_int());
        std::string method = a.get(1, "method", Value("common")).to_string();
        double x = v.as_double();
        double p = std::pow(10.0, prec);
        if (method == "ceil") return Value(std::ceil(x * p) / p);
        if (method == "floor") return Value(std::floor(x * p) / p);
        return Value(core::py_round(x, prec));
    });
    env.add_filter("format", [](Environment&, const Value& v, const CallArgs& a) {
        std::vector<core::FmtArg> args;
        for (auto& x : a.pos) {
            core::FmtArg f;
            if (x.is_int() && !x.is_bool()) { f.kind = core::FmtArg::Int; f.i = x.as_int(); }
            else if (x.is_float()) { f.kind = core::FmtArg::Float; f.f = x.as_double(); }
            else { f.kind = core::FmtArg::Str; f.s = v.is_markup() ? escape_value(x) : x.to_string(); }
            args.push_back(f);
        }
        try {
            return text_result(v, core::percent_format(v.to_string(), args));
        } catch (const std::exception& e) {
            throw TemplateError(e.what());
        }
    });
    env.add_filter("join", [](Environment&, const Value& v, const CallArgs& a) {
        std::string sep = a.get(0, "d", Value("")).to_string();
        Value attribute = a.get(1, "attribute", Value::none());
        Value::List items = py_iterate(v);
        bool any_markup = false;
        for (auto& x : items) any_markup |= x.is_markup();
        std::string out;
        for (size_t i = 0; i < items.size(); ++i) {
            if (i) out += sep;
            Value x = attribute.is_null() ? items[i] : attr_path(items[i], attribute);
            out += any_markup ? escape_value(x) : x.to_string();
        }
        return any_markup ? Value::safe(out) : Value(out);
    });
    env.add_filter("first", [](Environment&, const Value& v, const CallArgs&) {
        Value::List items = py_iterate(v);
        return items.empty() ? Value() : items.front();
    });
    env.add_filter("last", [](Environment&, const Value& v, const CallArgs&) {
        Value::List items = py_iterate(v);
        return items.empty() ? Value() : items.back();
    });
    env.add_filter("reverse", [](Environment&, const Value& v, const CallArgs&) {
        if (v.is_str()) {
            Value::List chars = py_iterate(v);
            std::string out;
            for (auto it = chars.rbegin(); it != chars.rend(); ++it) out += it->str();
            return Value(out);
        }
        Value::List items = py_iterate(v);
        std::reverse(items.begin(), items.end());
        return Value(std::move(items));
    });
    env.add_filter("sort", [](Environment&, const Value& v, const CallArgs& a) {
        bool rev = a.get(0, "reverse", Value(false)).truthy();
        bool cs = a.get(1, "case_sensitive", Value(false)).truthy();
        Value attribute = a.get(2, "attribute", Value::none());
        Value::List items = py_iterate(v);
        auto key = [&](const Value& x) {
            Value k = attribute.is_null() ? x : attr_path(x, attribute);
            if (!cs && k.is_str()) k = Value(core::lower(k.str()));
            return k;
        };
        std::stable_sort(items.begin(), items.end(), [&](const Value& x, const Value& y) {
            return rev ? py_lt(key(y), key(x)) : py_lt(key(x), key(y));
        });
        return Value(std::move(items));
    });
    auto minmax = [](bool want_max) {
        return [want_max](Environment&, const Value& v, const CallArgs& a) {
            Value attribute = a.get(1, "attribute", Value::none());
            Value::List items = py_iterate(v);
            if (items.empty()) return Value();
            auto key = [&](const Value& x) {
                Value k = attribute.is_null() ? x : attr_path(x, attribute);
                if (k.is_str()) k = Value(core::lower(k.str()));
                return k;
            };
            Value best = items[0];
            for (size_t i = 1; i < items.size(); ++i) {
                bool better = want_max ? py_lt(key(best), key(items[i])) : py_lt(key(items[i]), key(best));
                if (better) best = items[i];
            }
            return best;
        };
    };
    env.add_filter("min", minmax(false));
    env.add_filter("max", minmax(true));
    env.add_filter("sum", [](Environment&, const Value& v, const CallArgs& a) {
        Value attribute = a.get(0, "attribute", Value::none());
        Value start = a.get(1, "start", Value(int64_t(0)));
        Value total = start;
        for (auto& x : py_iterate(v)) total = py_add(total, attribute.is_null() ? x : attr_path(x, attribute));
        return total;
    });
    env.add_filter("map", [](Environment& e, const Value& v, const CallArgs& a) {
        Value::List out;
        if (const Value* attribute = a.find(99, "attribute")) {
            Value dflt = a.get(99, "default");
            for (auto& x : py_iterate(v)) {
                Value r = attr_path(x, *attribute);
                out.push_back(r.is_undefined() && !dflt.is_undefined() ? dflt : r);
            }
            return Value(std::move(out));
        }
        if (a.pos.empty()) return Value(py_iterate(v));
        std::string fname = a.pos[0].to_string();
        CallArgs rest;
        rest.pos.assign(a.pos.begin() + 1, a.pos.end());
        rest.kw = a.kw;
        for (auto& x : py_iterate(v)) out.push_back(e.apply_filter(fname, x, rest));
        return Value(std::move(out));
    });
    env.add_filter("select", [](Environment& e, const Value& v, const CallArgs& a) { return Value(select_impl(e, v, a, false, true)); });
    env.add_filter("reject", [](Environment& e, const Value& v, const CallArgs& a) { return Value(select_impl(e, v, a, false, false)); });
    env.add_filter("selectattr", [](Environment& e, const Value& v, const CallArgs& a) { return Value(select_impl(e, v, a, true, true)); });
    env.add_filter("rejectattr", [](Environment& e, const Value& v, const CallArgs& a) { return Value(select_impl(e, v, a, true, false)); });
    env.add_filter("unique", [](Environment&, const Value& v, const CallArgs&) {
        Value::List out;
        for (auto& x : py_iterate(v)) {
            bool seen = false;
            for (auto& y : out) seen |= py_eq(x, y);
            if (!seen) out.push_back(x);
        }
        return Value(std::move(out));
    });
    env.add_filter("tojson", [](Environment&, const Value& v, const CallArgs&) { return Value::safe(htmlsafe_json(v)); });
    env.add_filter("items", [](Environment&, const Value& v, const CallArgs&) {
        Value::List out;
        if (v.is_dict())
            for (auto& [k, x] : v.dict()->entries) out.push_back(Value::tuple({k, x}));
        return Value(std::move(out));
    });
    env.add_filter("truncate", [](Environment&, const Value& v, const CallArgs& a) {
        std::string s = v.to_string();
        int64_t length = a.get(0, "length", Value(255)).as_int();
        bool killwords = a.get(1, "killwords", Value(false)).truthy();
        std::string end = a.get(2, "end", Value("...")).to_string();
        int64_t leeway = a.get(3, "leeway", Value(5)).as_int();
        if (static_cast<int64_t>(core::u8_len(s)) <= length + leeway) return Value(s);
        std::string cut = core::u8_take(s, static_cast<size_t>(std::max<int64_t>(0, length - static_cast<int64_t>(core::u8_len(end)))));
        if (!killwords) {
            auto sp = cut.rfind(' ');
            if (sp != std::string::npos) cut = cut.substr(0, sp);
        }
        return Value(cut + end);
    });
    env.add_filter("urlencode", [](Environment&, const Value& v, const CallArgs&) {
        if (v.is_dict()) {
            std::string out;
            for (auto& [k, x] : v.dict()->entries) {
                if (!out.empty()) out += "&";
                out += core::url_quote(k.to_string(), "") + "=" + core::url_quote(x.to_string(), "");
            }
            return Value(out);
        }
        return Value(core::url_quote(v.to_string(), "/"));
    });
    env.add_filter("wordcount", [](Environment&, const Value& v, const CallArgs&) {
        return Value(static_cast<int64_t>(core::split_ws(v.to_string()).size()));
    });

    // ── tests ──
    env.add_test("defined", [](const Value& v, const CallArgs&) { return !v.is_undefined(); });
    env.add_test("undefined", [](const Value& v, const CallArgs&) { return v.is_undefined(); });
    env.add_test("none", [](const Value& v, const CallArgs&) { return v.is_none(); });
    env.add_test("boolean", [](const Value& v, const CallArgs&) { return v.is_bool(); });
    env.add_test("true", [](const Value& v, const CallArgs&) { return v.is_bool() && v.as_bool(); });
    env.add_test("false", [](const Value& v, const CallArgs&) { return v.is_bool() && !v.as_bool(); });
    env.add_test("number", [](const Value& v, const CallArgs&) { return v.is_number(); });
    env.add_test("integer", [](const Value& v, const CallArgs&) { return v.is_int() && !v.is_bool(); });
    env.add_test("float", [](const Value& v, const CallArgs&) { return v.is_float(); });
    env.add_test("string", [](const Value& v, const CallArgs&) { return v.is_str(); });
    env.add_test("mapping", [](const Value& v, const CallArgs&) { return v.is_dict(); });
    env.add_test("sequence", [](const Value& v, const CallArgs&) { return v.is_sequence() || v.is_str() || v.is_dict(); });
    env.add_test("iterable", [](const Value& v, const CallArgs&) {
        return v.is_sequence() || v.is_str() || v.is_dict() || (v.is_object() && v.obj()->iterable());
    });
    env.add_test("callable", [](const Value& v, const CallArgs&) { return v.is_callable(); });
    env.add_test("even", [](const Value& v, const CallArgs&) { return v.as_int() % 2 == 0; });
    env.add_test("odd", [](const Value& v, const CallArgs&) { return v.as_int() % 2 != 0; });
    env.add_test("divisibleby", [](const Value& v, const CallArgs& a) { return v.as_int() % a.get(0, "num").as_int() == 0; });
    env.add_test("lower", [](const Value& v, const CallArgs&) { return v.is_str() && core::lower(v.str()) == v.str(); });
    env.add_test("upper", [](const Value& v, const CallArgs&) { return v.is_str() && core::upper(v.str()) == v.str(); });
    env.add_test("escaped", [](const Value& v, const CallArgs&) { return v.is_markup(); });
    env.add_test("in", [](const Value& v, const CallArgs& a) { return py_in(v, a.get(0, "seq")); });
    env.add_test("sameas", [](const Value& v, const CallArgs& a) {
        Value o = a.get(0, "other");
        return v.type() == o.type() && py_eq(v, o);
    });
    auto cmp = [&env](const char* name, std::function<bool(const Value&, const Value&)> f) {
        env.add_test(name, [f](const Value& v, const CallArgs& a) { return f(v, a.get(0, "other")); });
    };
    auto eq = [](const Value& x, const Value& y) { return py_eq(x, y); };
    auto ne = [](const Value& x, const Value& y) { return !py_eq(x, y); };
    auto lt = [](const Value& x, const Value& y) { return py_lt(x, y); };
    auto gt = [](const Value& x, const Value& y) { return py_lt(y, x); };
    auto le = [](const Value& x, const Value& y) { return py_lt(x, y) || py_eq(x, y); };
    auto ge = [](const Value& x, const Value& y) { return py_lt(y, x) || py_eq(x, y); };
    for (auto n : {"eq", "equalto", "=="}) cmp(n, eq);
    for (auto n : {"ne", "!="}) cmp(n, ne);
    for (auto n : {"lt", "lessthan", "<"}) cmp(n, lt);
    for (auto n : {"gt", "greaterthan", ">"}) cmp(n, gt);
    for (auto n : {"le", "<="}) cmp(n, le);
    for (auto n : {"ge", ">="}) cmp(n, ge);
}

}  // namespace view
