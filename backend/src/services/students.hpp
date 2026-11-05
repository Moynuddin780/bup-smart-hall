// Student records, face-photo folders, avatars and meal IDs.
#pragma once
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "http/http.hpp"
#include "models/models.hpp"

namespace students {

std::string safe_folder_name(const std::string& student_id, const std::string& name);
bool ext_ok(const std::string& filename);
std::string next_meal_id(const std::string& hall);
bool meal_id_taken(const std::string& meal_id, std::optional<int64_t> exclude_profile_id = std::nullopt);

// face photos (data/faces/<StudentID>_<Name>/img*.jpg)
std::string face_dir(models::StudentProfile& p, bool create = false);   // fills p.face_folder when empty
std::string face_dir(const models::StudentProfile& p);
std::vector<std::string> list_face_photos(const models::StudentProfile& p);
int save_face_photos(models::StudentProfile& p, const std::vector<const http::UploadedFile*>& files);
void delete_face_photo(models::StudentProfile& p, const std::string& filename);
void delete_face_folder(const models::StudentProfile& p);
void rename_face_folder(models::StudentProfile& p, const std::string& new_name);

// avatars (data/avatars)
bool save_avatar(models::User& u, const http::UploadedFile* f);          // caller saves the user row
void remove_avatar(models::User& u);
std::pair<std::string, std::string> photo_source(const models::User& u); // ("avatar"|"face"|"", file name)

// create login + profile (+ face folder). Returns (profile, error).
std::pair<std::optional<models::StudentProfile>, std::string> create_student(const http::MultiDict& form, const std::string& hall,
                                                                             const models::User& actor);

}  // namespace students
