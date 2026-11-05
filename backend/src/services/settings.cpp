#include "services/settings.hpp"

#include "db/sqlite.hpp"

namespace settings {

std::optional<nlohmann::json> get(const std::string& key) {
    auto raw = db::scalar_text("SELECT value FROM settings WHERE \"key\" = ?", {key});
    if (!raw) return std::nullopt;
    auto j = nlohmann::json::parse(*raw, nullptr, false);
    if (j.is_discarded() || j.is_null()) return std::nullopt;
    return j;
}

void put(const std::string& key, const nlohmann::json& value) {
    db::exec("INSERT INTO settings (\"key\", value) VALUES (?, ?) ON CONFLICT(\"key\") DO UPDATE SET value = excluded.value",
             {key, value.dump()});
}

void remove(const std::string& key) { db::exec("DELETE FROM settings WHERE \"key\" = ?", {key}); }

int get_int(const std::string& key, int fallback) {
    auto j = get(key);
    if (!j) return fallback;
    if (j->is_number_integer()) return j->get<int>();
    if (j->is_number()) return static_cast<int>(j->get<double>());
    if (j->is_string()) {
        try {
            return std::stoi(j->get<std::string>());
        } catch (...) {
        }
    }
    return fallback;
}

}  // namespace settings
