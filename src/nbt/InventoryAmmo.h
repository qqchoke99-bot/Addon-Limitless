#pragma once

#include "nbt/AmmoItem.h"
#include "nbt/GunItem.h"
#include "gun/InventoryAmmoRules.h"

namespace tacz::nbt {

// Shared server/client view. Client reads only its native synced inventory.
inline int gunReserve(Player const& player, GunItemState const& item, pack::GunData const& data, bool needCheck) {
    return gun::reserveAmmoCount(needCheck, item.dummyAmmo,
        needCheck && !item.dummyAmmo && data.ammoId ? countAmmo(player, *data.ammoId) : 0);
}

// Caller commits changed gun NBT through writeSelectedGun. Physical ammo uses
// the existing force-balanced extraction and tracked single-slot packet path.
inline int extractGunReserve(Player& player, GunItemState& item, pack::GunData const& data, int needed, bool needCheck,
    std::function<bool()> const& valid = {}) {
    if (needed <= 0 || (valid && !valid())) return 0;
    if (data.reload.type == pack::FeedType::Inventory && !needCheck) return needed;
    if (item.dummyAmmo) return gun::extractDummyAmmo(*item.dummyAmmo, needed, item.maxDummyAmmo);
    return data.ammoId ? extractAmmo(player, *data.ammoId, needed, valid) : 0;
}

} // namespace tacz::nbt
