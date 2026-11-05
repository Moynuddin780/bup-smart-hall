// Key/value settings stored as JSON text (settings table).
#pragma once
#include <optional>
#include <string>

#include <json.hpp>

namespace settings {

std::optional<nlohmann::json> get(const std::string& key);
void put(const std::string& key, const nlohmann::json& value);
void remove(const std::string& key);
int get_int(const std::string& key, int fallback);

}  // namespace settings
