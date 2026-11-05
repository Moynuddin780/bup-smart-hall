#include "routes/routes.hpp"

#include <algorithm>

#include "core/config.hpp"
#include "core/strings.hpp"
#include "services/face.hpp"

namespace routes {

void register_all(app::App& a) {
    register_auth(a);
    register_main(a);
    register_students(a);
    register_gate(a);
    register_cameras(a);
    register_meals(a);
    register_kitchen(a);
    register_routine(a);
    register_service(a);
    register_student(a);
    register_staff(a);
    register_notices(a);
    register_settings(a);
    register_api(a);
    register_complaints(a);
    register_board(a);
    register_billing(a);
    if (core::config().testing) register_testing(a);
}

Vars ctx(std::initializer_list<std::pair<std::string, Value>> items) {
    auto d = std::make_shared<view::Dict>();
    for (auto& [k, v] : items) d->set(Value(k), v);
    return d;
}

bool contains(const std::vector<std::string>& v, const std::string& x) { return std::find(v.begin(), v.end(), x) != v.end(); }

Value opt_value(const std::optional<std::string>& s) { return s ? Value(*s) : Value::none(); }

std::string csv_row(const std::vector<std::string>& cells) {
    std::string out;
    for (size_t i = 0; i < cells.size(); ++i) {
        if (i) out += ',';
        const std::string& c = cells[i];
        bool quote = c.find_first_of(",\"\r\n") != std::string::npos;
        if (quote) out += '"' + core::replace_all(c, "\"", "\"\"") + '"';
        else out += c;
    }
    return out + "\r\n";
}

Response csv_response(const std::string& body, const std::string& filename) {
    Response r = Response::text(body, "text/csv; charset=utf-8");
    r.headers.emplace_back("Content-Disposition", "attachment; filename=" + filename);
    return r;
}

std::string fmt_num(double v) { return core::py_float(v); }

Value form_dict(const http::Request& r) {
    auto d = std::make_shared<view::Dict>();
    for (auto& [k, v] : r.form.items)
        if (!d->find(k)) d->set(k, Value(v));
    return Value(d);
}

Value int_list(const std::vector<int64_t>& v) {
    Value::List out;
    for (auto x : v) out.emplace_back(x);
    return Value(std::move(out));
}

db::Params str_params(const std::vector<std::string>& v) {
    db::Params p;
    for (auto& s : v) p.emplace_back(s);
    return p;
}

std::string in_list(size_t n) { return "(" + db::placeholders(n) + ")"; }

int64_t view_int(Ctx& c, const char* name) {
    try {
        return std::stoll(c.req.view_args.at(name));
    } catch (...) {
        c.abort(404);
    }
}

Value engine_value() {
    auto e = face::engine_status();
    return view::Dict::make({{"available", e.available}, {"loaded", e.loaded}, {"gpu", e.gpu},
                             {"backend", e.backend}, {"npu", e.backend == "npu"},
                             {"model", e.model.empty() ? Value::none() : Value(e.model)},
                             {"error", e.error.empty() || e.loaded ? Value::none() : Value(e.error)}});
}

int64_t page_arg(Ctx& c) { return c.req.args.get_int("page").value_or(1); }

}  // namespace routes
