#pragma once

#include <optional>
#include "gun/InventoryAmmoRules.h"
#include "pack/PackItems.h"

namespace tacz::gun {
// The adapter must also validate world, player, slot and stack revision; identity
// alone is not enough. firstRound is false for scheduled burst follow-ups.
struct InventoryShotRequest {
    pack::ItemIdentity identity;
    GunAmmo before;
    Bolt bolt = Bolt::OpenBolt;
    bool firstRound = true;
};
struct InventoryShotPlan {
    ShotCheck check = ShotCheck::NoAmmo;
    GunAmmo after;
    int reserveConsumed = 0;
};

// Pure finite-reserve plan, no writes. Mirrors prepareInventoryShot on the initial
// trigger, then reduceInventoryAmmoOnce on every round. Non-Ok plans do not mutate
// inventory or the gun. Creative and script overrides are intentionally not modeled.
inline std::optional<InventoryShotPlan> planInventoryShot(InventoryShotRequest const& request, int reserve) {
    if (reserve < 0 || request.before.magazine < 0 ||
        (request.bolt != Bolt::OpenBolt && request.bolt != Bolt::ClosedBolt &&
         request.bolt != Bolt::ManualAction)) return std::nullopt;
    auto ammo = request.before;
    int available = reserve;
    auto consume = [&](int n) {
        int const taken = std::min(n, available);
        available -= taken;
        return taken;
    };
    auto check = request.firstRound
        ? prepareInventoryShot(request.bolt, ammo, available > 0, consume)
        : ShotCheck::Ok;
    if (check != ShotCheck::Ok) return InventoryShotPlan{check, request.before, 0};
    if (!reduceInventoryAmmoOnce(request.bolt, ammo, available > 0, consume))
        return InventoryShotPlan{ShotCheck::NoAmmo, request.before, 0};
    return InventoryShotPlan{ShotCheck::Ok, ammo, reserve - available};
}
} // namespace tacz::gun
