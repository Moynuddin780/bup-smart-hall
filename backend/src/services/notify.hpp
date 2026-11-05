// Inbox notifications (the bell) — complaints, notice board, billing.
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace notify {

// One notification per distinct user (the sender is skipped). Returns how many were created.
int send(const std::vector<int64_t>& user_ids, const std::string& title, const std::string& message,
         const std::string& type = "info", std::optional<std::string> link = std::nullopt,
         std::optional<int64_t> sender_id = std::nullopt);

}  // namespace notify
