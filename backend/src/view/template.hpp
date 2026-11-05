// A Jinja2-compatible template engine (the subset Flask templates use):
// {{ }}, {% if/elif/else %}, {% for … in … if … %}{% else %}, loop.*, {% set %}, {% with %},
// {% extends %} + {% block %}, {% include %}, {% import %} / {% from … import … with context %},
// {% macro %}, filters, tests, whitespace control (-), comments, autoescaping.
#pragma once
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "view/value.hpp"

namespace view {

struct Expr;
struct Node;
using ExprP = std::shared_ptr<const Expr>;
using NodeP = std::shared_ptr<const Node>;
using NodeList = std::vector<NodeP>;

struct Template {
    std::string name;
    NodeList body;
    ExprP extends;                                          // first {% extends %} expression
    std::unordered_map<std::string, const Node*> blocks;    // every {% block %} in this template
};
using TemplateP = std::shared_ptr<const Template>;

struct Frame {
    std::unordered_map<std::string, Value> vars;
    std::shared_ptr<Frame> parent;
    const Value* lookup(const std::string& name) const;
};
using FrameP = std::shared_ptr<Frame>;

class Environment;
using FilterFn = std::function<Value(Environment&, const Value& input, const CallArgs& args)>;
using TestFn = std::function<bool(const Value& input, const CallArgs& args)>;

class Environment {
public:
    explicit Environment(std::string template_dir, bool auto_reload = false);

    TemplateP get(const std::string& name);
    TemplateP from_string(const std::string& source, const std::string& name = "<string>");
    std::string render(const std::string& name, const Value::DictP& vars);
    std::string render_template(const TemplateP& tpl, const Value::DictP& vars);

    void add_global(const std::string& name, Value v) { globals_->vars[name] = std::move(v); }
    void add_filter(const std::string& name, FilterFn fn) { filters_[name] = std::move(fn); }
    void add_test(const std::string& name, TestFn fn) { tests_[name] = std::move(fn); }
    const FilterFn* filter(const std::string& name) const;
    const TestFn* test(const std::string& name) const;
    Value apply_filter(const std::string& name, const Value& input, const CallArgs& args);

    const FrameP& globals() const { return globals_; }

private:
    TemplateP load(const std::string& name);
    std::string dir_;
    bool auto_reload_;
    std::mutex mu_;
    struct Cached {
        TemplateP tpl;
        long long mtime = 0;
    };
    std::unordered_map<std::string, Cached> cache_;
    FrameP globals_;
    std::unordered_map<std::string, FilterFn> filters_;
    std::unordered_map<std::string, TestFn> tests_;
};

TemplateP parse_template(const std::string& source, const std::string& name);
void register_builtin_filters(Environment& env);   // filters.cpp

// Markup helpers
inline Value markup(std::string s) { return Value::safe(std::move(s)); }
std::string escape_value(const Value& v);          // str() + HTML escape unless already Markup

}  // namespace view
