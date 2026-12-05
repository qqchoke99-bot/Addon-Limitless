#pragma once

#include <optional>
#include <string>

#include "pack/GunData.h"
#include "pack/ResourceId.h"
#include "gun/AttachmentRules.h"
#include "gun/HeatRules.h"
#include "gun/InstalledAttachments.h"
#include "nbt/AdminGunEdit.h"

class ItemStack;
class ItemStackBase;
class Player;
class CompoundTag;
class Actor;

// Gun state stored on the item, read and written with TACZ's NBT keys and encodings
// (api/item/nbt/GunItemDataAccessor): GunFireMode is the Java enum name, HasBulletInBarrel a byte.
namespace tacz::nbt {

struct GunItemState {
    pack::ResourceId              gunId;
    std::optional<pack::FireMode> fireMode; // nullopt = TACZ FireMode.UNKNOWN
    int                           ammo   = 0;
    bool                          barrel = false;
    std::optional<pack::ResourceId> displayId;
    std::optional<gun::HeatState> heat; // HeatAmount float + OverHeated byte; absent on old/non-heat items
    std::optional<int>             dummyAmmo; // presence selects virtual reserve, including zero
    std::optional<int>             maxDummyAmmo;
    gun::InstalledAttachments      attachments{};
    int                           attachmentRevision=0;
    int                           scopeZoomNumber=0;
};

// "AUTO" / "SEMI" / "BURST" / "UNKNOWN".
std::string                   fireModeName(std::optional<pack::FireMode> mode);
std::optional<pack::FireMode> parseFireModeName(std::string const& name);

// The gun state of an item, or nullopt if it has no valid GunId.
std::optional<GunItemState> readGun(ItemStackBase const& item);
int magazineLevel(GunItemState const& state,pack::GunData const& data);
int maxAmmoCount(GunItemState const& state,pack::GunData const& data);
float adsTime(GunItemState const& state,pack::GunData const& data);

// Read-only primitive/type view of item user data; also used by the animation VM.
nlohmann::json readNbt(CompoundTag const* tag, std::vector<std::string> const& path, std::string const& key, int mode);

// Writes the state into the player's selected slot and syncs the inventory to the client.
// Returns false if the slot is empty.
bool writeSelectedGun(Player& player, GunItemState const& state, char const* reason = "selected-commit");
bool writeInventoryGun(Player& player, int slot, GunItemState const& state, char const* reason = "inventory-commit");
bool writeOffhandGun(Player& player, GunItemState const& state, char const* reason = "offhand-commit");

// Admin commands: edit only the named IntTag on a living target's main hand.
// Player writes reuse writeSelectedGun's balanced slot/packet/baseline path;
// other mobs use their native carried-item setter and equipment synchronization.
bool editMainHandGun(Actor& target, admin::Field field, std::int64_t value);

// Admin command: writes ByteTag "AttachmentLock" (1/0) on a living target's main-hand gun,
// preserving all unrelated tags and using the same player/mob synchronization path.
bool setMainHandAttachmentLock(Actor& target, bool locked);

// Scope V-key multi-zoom toggle: increments AttachmentSCOPE/tag/ZoomNumber (or root fallback
// for built-in multi-zoom scopes) and commits/syncs the selected gun stack.
bool cycleSelectedScopeZoom(Player& player, int& outZoomNumber);

// Mutates only the two heat tags of a detached stack; native slot setters own
// transaction balancing and synchronization, exactly as writeSelectedGun does.
void writeGunHeat(ItemStack& item, gun::HeatState const& heat);
void writeInventoryGunHeat(Player& player, int slot, gun::HeatState const& heat);

// TACZ AbstractGunItem.fillItemCategory: first fire mode, full magazine, round chambered.
GunItemState freshGun(pack::ResourceId const& gunId, pack::GunData const& data);

} // namespace tacz::nbt
