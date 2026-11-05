// Gate movement logic (HallGuard): who is inside, stats, late-night alerts.
#pragma once
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "models/models.hpp"
#include "view/value.hpp"

namespace movement {

std::map<int64_t, models::MovementLog> last_direction_map(const std::string& hall);
std::vector<models::MovementLog> inside_list(const std::string& hall);
struct HallStats {
    int64_t total = 0, currently_in = 0, today_in = 0, today_out = 0;
    view::Value value() const;
};
HallStats hall_stats(const std::string& hall);
int late_hour();
models::MovementLog add_log(const models::User& user, const std::string& hall, const std::string& direction,
                            std::optional<core::DateTime> at = std::nullopt, std::optional<double> confidence = std::nullopt,
                            const std::string& method = "face", std::optional<std::string> logged_by = std::nullopt);
std::optional<core::TimeDelta> away_duration(int64_t user_id, const std::string& hall);
std::string fmt_delta(const std::optional<core::TimeDelta>& td);
std::vector<models::MovementLog> recent(const std::vector<std::string>& halls, int limit = 20);
view::Value daily_series(const std::string& hall, int days = 7);

}  // namespace movement
