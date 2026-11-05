// Notice-board queries shared with the student dashboard.
#pragma once
#include <vector>

#include "models/models.hpp"

namespace routes::board {

std::vector<models::Announcement> upcoming_events(const models::User& user, int limit = 4);
std::vector<models::Announcement> latest(const models::User& user, int limit = 3);

}  // namespace routes::board
