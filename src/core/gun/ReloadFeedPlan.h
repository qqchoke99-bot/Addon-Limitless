#pragma once

#include <algorithm>
#include <optional>
#include "gun/ShootRules.h"
#include "pack/PackItems.h"

namespace tacz::gun {
// Description of the currently held gun at the reload feed boundary. A native
// adapter must validate the actual player/world/slot and item revision as well as
// these values, then commit reserve and item changes together; GunId alone is not
// a sufficient identity for a stack.
struct ReloadFeedRequest {
    pack::ItemIdentity identity;
    GunAmmo before;
    int capacity = 0;
    Bolt bolt = Bolt::OpenBolt;
    pack::FeedType feed = pack::FeedType::Magazine;
    bool empty = false;
    bool infinite = false;
};
struct ReloadFeedPlan {
    GunAmmo after;
    int reserveConsumed = 0;
};

// Pure default TACZ reload calculation. No engine memory or inventory is modified.
// Scripted reloads, creative-mode policy, stack filtering and atomic writes belong
// to the authoritative adapter, not this calculation.
inline std::optional<ReloadFeedPlan> planReloadFeed(ReloadFeedRequest const& request, int reserve) {
    if (request.capacity < 0 || request.before.magazine < 0 ||
        request.before.magazine > request.capacity || reserve < 0 ||
        (request.feed != pack::FeedType::Magazine && request.feed != pack::FeedType::Fuel) ||
        (request.bolt != Bolt::OpenBolt && request.bolt != Bolt::ClosedBolt &&
         request.bolt != Bolt::ManualAction) ||
        request.empty != (request.before.magazine == 0 &&
                          !(request.before.barrel && request.bolt != Bolt::OpenBolt))) return std::nullopt;
    auto plan = ReloadFeedPlan{request.before, 0};
    int const needed = request.capacity - request.before.magazine;
    int filled = 0;
    if (request.feed == pack::FeedType::Magazine) {
        filled = request.infinite ? needed : std::min(needed, reserve);
        plan.reserveConsumed = request.infinite ? 0 : filled;
    } else if (request.feed == pack::FeedType::Fuel && needed > 0) {
        if (request.infinite || reserve > 0) {
            filled = needed;
            plan.reserveConsumed = request.infinite ? 0 : 1;
        }
    }
    plan.after.magazine += filled;
    if (request.empty && request.bolt != Bolt::OpenBolt && plan.after.magazine > 0) {
        --plan.after.magazine;
        plan.after.barrel = true;
    }
    return plan;
}
} // namespace tacz::gun
