#include "services/students.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <regex>

#include "core/config.hpp"
#include "core/strings.hpp"
#include "services/constants.hpp"
#include "services/images.hpp"

namespace students {

namespace fs = std::filesystem;
using models::StudentProfile;
using models::User;

namespace {
std::string ext_of(const std::string& filename) {
    auto dot = filename.rfind('.');
    return dot == std::string::npos ? "" : filename.substr(dot + 1);
}

// Python: [int(t) if t.isdigit() else t.lower() for t in re.split(r'(\d+)', s)]
bool natural_less(const std::string& a, const std::string& b) {
    auto tokens = [](const std::string& s) {
        std::vector<std::pair<bool, std::string>> out;   // (is_number, text)
        size_t i = 0;
        std::string cur;
        bool num = false;
        out.push_back({false, ""});
        while (i < s.size()) {
            bool d = s[i] >= '0' && s[i] <= '9';
            if (out.back().first != d) out.push_back({d, ""});
            out.back().second += s[i++];
        }
        (void)cur;
        (void)num;
        if (out.back().first) out.push_back({false, ""});
        for (auto& t : out)
            if (!t.first) t.second = core::lower(t.second);
        return out;
    };
    auto ta = tokens(a), tb = tokens(b);
    for (size_t i = 0; i < ta.size() && i < tb.size(); ++i) {
        if (ta[i].first && tb[i].first) {
            long double x = std::stold(ta[i].second), y = std::stold(tb[i].second);
            if (x != y) return x < y;
        } else if (ta[i].second != tb[i].second) {
            return ta[i].second < tb[i].second;
        }
    }
    return ta.size() < tb.size();
}

std::string user_name(int64_t user_id) {
    auto u = models::user_by_id(user_id);
    return u ? u->full_name : "";
}
}  // namespace

std::string safe_folder_name(const std::string& student_id, const std::string& name) {
    std::string in = core::trim(name), out;
    bool in_run = false;
    for (unsigned char c : in) {
        bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
        if (ok) {
            out += static_cast<char>(c);
            in_run = false;
        } else if (!in_run) {
            out += '_';
            in_run = true;
        }
    }
    size_t a = out.find_first_not_of('_');
    if (a == std::string::npos) out.clear();
    else out = out.substr(a, out.find_last_not_of('_') - a + 1);
    return student_id + "_" + out;
}

bool ext_ok(const std::string& filename) {
    if (filename.find('.') == std::string::npos) return false;
    std::string ext = core::lower(ext_of(filename));
    return std::find(consts::kAllowedImg.begin(), consts::kAllowedImg.end(), ext) != consts::kAllowedImg.end();
}

std::string next_meal_id(const std::string& hall) {
    std::string prefix = consts::hall(hall)->prefix;
    int64_t best = 1000;
    db::each("SELECT meal_id FROM student_profiles WHERE meal_id LIKE ?", {prefix + "%"}, [&](const db::Row& r) {
        std::string rest = r.s(0).substr(std::min(prefix.size(), r.s(0).size()));
        if (core::is_digits(rest) && rest.size() < 18) best = std::max<int64_t>(best, std::stoll(rest));
    });
    return prefix + std::to_string(best + 1);
}

bool meal_id_taken(const std::string& meal_id, std::optional<int64_t> exclude) {
    if (exclude)
        return db::scalar_int("SELECT COUNT(*) FROM student_profiles WHERE upper(meal_id) = upper(?) AND id != ?", {meal_id, *exclude}) > 0;
    return db::scalar_int("SELECT COUNT(*) FROM student_profiles WHERE upper(meal_id) = upper(?)", {meal_id}) > 0;
}

std::string face_dir(StudentProfile& p, bool create) {
    if (!p.face_folder || p.face_folder->empty()) p.face_folder = safe_folder_name(p.student_id, user_name(p.user_id));
    std::string path = core::config().faces_dir + "/" + *p.face_folder;
    if (create) fs::create_directories(path);
    return path;
}

std::string face_dir(const StudentProfile& p) {
    std::string folder = (p.face_folder && !p.face_folder->empty()) ? *p.face_folder : safe_folder_name(p.student_id, user_name(p.user_id));
    return core::config().faces_dir + "/" + folder;
}

std::vector<std::string> list_face_photos(const StudentProfile& p) {
    std::string folder = face_dir(p);
    std::vector<std::string> out;
    std::error_code ec;
    if (!fs::is_directory(folder, ec)) return out;
    for (auto& e : fs::directory_iterator(folder, ec)) {
        if (!e.is_regular_file()) continue;
        std::string name = e.path().filename().string();
        std::string ext = ext_of(name);   // glob('*.jpg') is case-sensitive
        if (std::find(consts::kAllowedImg.begin(), consts::kAllowedImg.end(), ext) != consts::kAllowedImg.end() && name.size() > ext.size() + 1)
            out.push_back(name);
    }
    std::sort(out.begin(), out.end(), natural_less);
    return out;
}

int save_face_photos(StudentProfile& p, const std::vector<const http::UploadedFile*>& files) {
    std::string folder = face_dir(p, true);
    int idx = 0;
    static const std::regex img_re(R"(^img(\d+)\.)");
    for (auto& f : list_face_photos(p)) {
        std::smatch m;
        if (std::regex_search(f, m, img_re)) idx = std::max(idx, std::stoi(m[1].str()));
    }
    int saved = 0;
    for (auto* f : files) {
        if (!f || f->filename.empty() || !ext_ok(f->filename)) continue;
        ++idx;
        std::string path = folder + "/img" + std::to_string(idx) + "." + core::lower(ext_of(f->filename));
        std::ofstream out(path, std::ios::binary);
        out.write(f->content.data(), static_cast<std::streamsize>(f->content.size()));
        ++saved;
    }
    p.face_count = static_cast<int64_t>(list_face_photos(p).size());
    return saved;
}

void delete_face_photo(StudentProfile& p, const std::string& filename) {
    std::string path = face_dir(p) + "/" + fs::path(filename).filename().string();
    std::error_code ec;
    if (fs::is_regular_file(path, ec)) fs::remove(path, ec);
    p.face_count = static_cast<int64_t>(list_face_photos(p).size());
}

void delete_face_folder(const StudentProfile& p) {
    std::error_code ec;
    std::string folder = face_dir(p);
    if (fs::is_directory(folder, ec)) fs::remove_all(folder, ec);
}

void rename_face_folder(StudentProfile& p, const std::string& new_name) {
    std::string old_path = face_dir(p);
    std::string new_folder = safe_folder_name(p.student_id, new_name);
    if (p.face_folder && new_folder == *p.face_folder) return;
    std::string new_path = core::config().faces_dir + "/" + new_folder;
    std::error_code ec;
    if (fs::is_directory(old_path, ec) && !fs::exists(new_path, ec)) fs::rename(old_path, new_path, ec);
    p.face_folder = new_folder;
}

bool save_avatar(User& u, const http::UploadedFile* f) {
    if (!f || f->filename.empty() || !ext_ok(f->filename)) return false;
    auto img = images::decode(f->content);
    if (!img) return false;
    cv::Mat sq = images::fit_square(*img, 512);
    fs::create_directories(core::config().avatars_dir);
    std::string name = "u" + std::to_string(u.id) + "_" + core::random_hex(4) + ".jpg";
    if (!images::write_jpeg(sq, core::config().avatars_dir + "/" + name, 88)) return false;
    remove_avatar(u);
    u.avatar = name;
    return true;
}

void remove_avatar(User& u) {
    if (u.avatar && !u.avatar->empty()) {
        std::error_code ec;
        std::string p = core::config().avatars_dir + "/" + fs::path(*u.avatar).filename().string();
        if (fs::is_regular_file(p, ec)) fs::remove(p, ec);
    }
    u.avatar.reset();
}

std::pair<std::string, std::string> photo_source(const User& u) {
    std::error_code ec;
    if (u.avatar && !u.avatar->empty() && fs::is_regular_file(core::config().avatars_dir + "/" + *u.avatar, ec))
        return {"avatar", *u.avatar};
    if (auto p = models::profile_by_user(u.id)) {
        auto photos = list_face_photos(*p);
        if (!photos.empty()) return {"face", photos.front()};
    }
    return {"", ""};
}

std::pair<std::optional<StudentProfile>, std::string> create_student(const http::MultiDict& form, const std::string& hall,
                                                                     const User& actor) {
    std::string sid = core::trim(form.get("student_id"));
    std::string name = core::trim(form.get("full_name"));
    if (sid.empty() || name.empty() || !consts::is_hall(hall)) return {std::nullopt, "Student ID, full name and hall are required."};
    if (db::scalar_int("SELECT COUNT(*) FROM student_profiles WHERE student_id = ?", {sid}) ||
        db::scalar_int("SELECT COUNT(*) FROM users WHERE username = ?", {sid}))
        return {std::nullopt, "Student ID " + sid + " already exists."};
    std::string meal_id = core::upper(core::trim(form.get("meal_id")));
    if (meal_id.empty()) meal_id = next_meal_id(hall);
    if (meal_id_taken(meal_id)) return {std::nullopt, "Meal ID " + meal_id + " is already used."};
    auto opt = [&](const char* k) -> models::OptStr {
        std::string v = core::trim(form.get(k));
        if (v.empty()) return std::nullopt;
        return v;
    };
    db::Transaction tx;
    User u;
    u.username = sid;
    u.full_name = name;
    u.role = "student";
    u.hall = hall;
    u.email = opt("email");
    u.phone = opt("phone");
    u.must_change_password = true;
    std::string pw = form.get("password");
    u.set_password(pw.empty() ? sid : pw);
    models::insert(u);
    StudentProfile p;
    p.user_id = u.id;
    p.student_id = sid;
    p.meal_id = meal_id;
    p.hall = hall;
    p.room_no = core::trim(form.get("room_no"));
    p.faculty = core::trim(form.get("faculty"));
    p.department = core::trim(form.get("department"));
    p.batch = core::trim(form.get("batch"));
    p.blood_group = opt("blood_group");
    p.guardian_name = opt("guardian_name");
    p.guardian_phone = opt("guardian_phone");
    p.home_address = opt("home_address");
    p.created_by = actor.username;
    p.face_folder = safe_folder_name(sid, name);
    models::insert(p);
    face_dir(p, true);
    tx.commit();
    return {p, ""};
}

}  // namespace students
