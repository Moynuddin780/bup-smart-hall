// URL routes, one file per area (the Flask blueprints of the old app).
#pragma once
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

#include "app/app.hpp"
#include "app/objects.hpp"
#include "db/sqlite.hpp"

namespace routes {

void register_all(app::App& a);

void register_auth(app::App& a);
void register_main(app::App& a);
void register_students(app::App& a);
void register_gate(app::App& a);
void register_cameras(app::App& a);
void register_meals(app::App& a);
void register_kitchen(app::App& a);
void register_routine(app::App& a);
void register_service(app::App& a);
void register_student(app::App& a);
void register_staff(app::App& a);
void register_notices(app::App& a);
void register_settings(app::App& a);
void register_api(app::App& a);
void register_complaints(app::App& a);
void register_board(app::App& a);
void register_billing(app::App& a);
void register_testing(app::App& a);   // only with SMARTHALL_TESTING=1

// ── helpers shared by the route files ────────────────────────────────────────
using app::Ctx;
using app::Value;
using app::Vars;
using http::Response;
using json = nlohmann::json;

inline const std::vector<std::string> kReaders{"superadmin", "admin", "provost", "registrar"};
inline const std::vector<std::string> kWriters{"superadmin", "admin"};
inline const std::vector<std::string> GET{"GET"};
inline const std::vector<std::string> POST{"POST"};
inline const std::vector<std::string> GET_POST{"GET", "POST"};

// template variables: ctx({{"hall", Value(h)}, {"rows", rows}})
Vars ctx(std::initializer_list<std::pair<std::string, Value>> items = {});
bool contains(const std::vector<std::string>& v, const std::string& x);
Value opt_value(const std::optional<std::string>& s);
// CSV with Python csv.writer quoting (\r\n line ends); bom = Excel-friendly UTF-8
std::string csv_row(const std::vector<std::string>& cells);
Response csv_response(const std::string& body, const std::string& filename);
std::string fmt_num(double v);   // Python str(float) for JSON-less places
Value form_dict(const http::Request& r);              // request.form as a dict of first values
Value int_list(const std::vector<int64_t>& v);
db::Params str_params(const std::vector<std::string>& v);
std::string in_list(size_t n);                         // "(?,?,?)"
int64_t view_int(Ctx& c, const char* name);            // <int:name> view arg
Value engine_value();                                  // face engine status dict for templates
int64_t page_arg(Ctx& c);                              // request.args.get('page', 1, type=int)

}  // namespace routes
