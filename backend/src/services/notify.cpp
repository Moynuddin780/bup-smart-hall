#include "services/notify.hpp"

#include <set>

#include "core/strings.hpp"
#include "models/models.hpp"

namespace notify {

int send(const std::vector<int64_t>& user_ids, const std::string& title, const std::string& message, const std::string& type,
         std::optional<std::string> link, std::optional<int64_t> sender_id) {
    std::set<int64_t> ids(user_ids.begin(), user_ids.end());
    int n = 0;
    db::Transaction tx;
    for (int64_t uid : ids) {
        if (sender_id && uid == *sender_id) continue;
        models::Notification x;
        x.user_id = uid;
        x.sender_id = sender_id;
        x.title = core::u8_take(title, 200);
        x.message = message;
        x.type = type;
        x.link = link;
        models::insert(x);
        ++n;
    }
    tx.commit();
    return n;
}

}  // namespace notify
