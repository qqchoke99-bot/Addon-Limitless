#include "nbt/AmmoItem.h"
#include "debug/InventoryWatch.h"

#include <algorithm>
#include <limits>
#include <memory>
#include <string>
#include <type_traits>
#include "ll/api/memory/Hook.h"
#include "ll/api/service/Bedrock.h"

#include "mc/deps/nbt/CompoundTag.h"
#include "mc/deps/nbt/CompoundTagVariant.h"
#include "mc/deps/nbt/StringTag.h"
#include "mc/world/Container.h"
#include "mc/world/actor/player/Inventory.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/item/ItemStack.h"

#include "nbt/AmmoBoxItem.h"
#include "nbt/GunNbt.h"
#include "gun/InventoryAmmoRules.h"
#include "nbt/InventorySync.h"
#include "pack/PackItems.h"
#include "mod/TaczMod.h"
#ifdef TACZ_CLIENT
#include "client/gameplay/ClientShooter.h"
#endif

namespace tacz::nbt {
namespace {
// Match the pure canonicalAmmoTag rule without serializing or dropping NBT types.
std::unique_ptr<CompoundTag> canonicalTag(ItemStackBase const& item) {
    auto tag=item.mUserData ? item.mUserData->clone() : std::make_unique<CompoundTag>();
    if (!tag->contains("TaczAutoName",Tag::String)) return tag;
    auto name=static_cast<std::string const&>((*tag)["TaczAutoName"]);
    if (tag->contains("display",Tag::Compound)) {
        auto& display=(*tag)["display"].get<CompoundTag>();
        if (display.contains("Name",Tag::String) && static_cast<std::string const&>(display["Name"])==name) {
            display.erase("Name");
            if (display.empty()) tag->erase("display");
        }
    }
    tag->erase("TaczAutoName"); return tag;
}
ItemStack canonicalAmmo(ItemStack const& item) {
    ItemStack copy(item); copy.setUserData(canonicalTag(item));
    return copy;
}
int limitFor(ItemStackBase const& item) {
#ifdef TACZ_CLIENT
    if (!client::shooter::worldToken() && !ll::service::getLevel()) return 0;
#else
    if (!ll::service::getLevel()) return 0;
#endif
    auto id=readAmmoId(item); if (!id) return 0;
    auto ammo=TaczMod::getInstance().gunPacks().ammo(*id);
    return ammo ? pack::ammoStackLimit(ammo->index.stackSize) : 0;
}
bool compatible(ItemStack const& a,ItemStack const& b) {
    return a.getTypeName()==b.getTypeName() && a.getAuxValue()==b.getAuxValue() && a.hasSameUserData(b);
}
// Command-only /tacz give plan. Native inventory, prediction and pickup are not
// redirected here; those use the descriptor bridge and vanilla transactions.
pack::AmmoInsertion insertionPlan(Inventory const& inventory,ItemStack const& source,int limit) {
    auto incoming=canonicalAmmo(source);
    std::vector<pack::AmmoSlot> slots;
    for (int slot=0;slot<inventory.getContainerSize();++slot) {
        auto const& target=inventory.getItem(slot);
        if (target.isNull()) slots.push_back({0,false});
        else {
            auto clean=canonicalAmmo(target);
            slots.push_back({target.mCount,compatible(clean,incoming)});
        }
    }
    return pack::planAmmoInsertion(slots,source.mCount,limit);
}
int insertAmmo(Player& player,ItemStack& source,int limit,std::function<bool()> const& valid) {
    auto& inventory=player.getInventory();
    auto incoming=canonicalAmmo(source);
    auto plan=insertionPlan(inventory,source,limit);
    // Merge all compatible stacks first, then use empty slots. Do not replace
    // unrelated NBT/custom names, and do not silently transform legacy base items.
    int inserted=0;
    for (int slot=0;slot<static_cast<int>(plan.additions.size());++slot) {
        int amount=plan.additions[slot]; if (!amount) continue;
        if (valid && !valid()) break;
        auto const& target=inventory.getItem(slot);
        bool empty=target.isNull();
        auto copy=empty ? ItemStack(incoming) : canonicalAmmo(target);
        int old=empty ? 0 : target.mCount;
        { debug::invwatch::ModWriteScope modWrite{"give-ammo",slot,&inventory};
          copy.set(old+amount); inventory.setItemWithForceBalance(slot,copy,true); }
        inserted+=amount; // count completed native effects even if the next validation fails
        sendTrackedInventorySlot(player,slot,old,"give-ammo");
    }
    source.set(int(source.mCount)-inserted); // leave uninserted rounds in the caller stack
    return inserted;
}
static_assert(std::is_same_v<decltype(&ItemStackBase::hasSameUserData),bool (ItemStackBase::*)(ItemStackBase const&) const>);
LL_TYPE_INSTANCE_HOOK(AmmoSameData,ll::memory::HookPriority::Normal,ItemStackBase,&ItemStackBase::hasSameUserData,bool,ItemStackBase const& other) {
    auto marked=[](ItemStackBase const& stack) { return stack.mUserData && stack.mUserData->contains("TaczAutoName",Tag::String); };
    if (!marked(*this) && !marked(other)) return origin(other);
    if (!limitFor(*this) || !limitFor(other)) return origin(other);
    // Narrow migration compatibility ONLY. Removing this would prevent marked
    // old ammo and otherwise identical new ammo from merging. Native item/aux
    // checks and all meaningful NBT (AmmoId/custom names/lore) remain authoritative.
    auto a=canonicalTag(*this),b=canonicalTag(other); return a->equals(*b);
}
bool sameDataHook=false;
}
void enableAmmoInventory() {
    enableInventorySyncDiagnostics();
    sameDataHook=AmmoSameData::hook()==0;
    TaczMod::getInstance().getSelf().getLogger().info("[ammo-stack] nativeInventory=true nativePickup=true legacyAutoNameHook={}",sameDataHook);
}
void disableAmmoInventory() {
    disableInventorySyncDiagnostics();
    if (sameDataHook) AmmoSameData::unhook();
    sameDataHook=false;
}

std::optional<pack::ResourceId> readAmmoId(ItemStackBase const& item) {
    if (item.isNull() || isAmmoBoxItem(item)) return std::nullopt;
    auto const& tag = item.mUserData;
    if (!tag || !tag->contains(AmmoId, Tag::String)) return std::nullopt;
    return pack::ResourceId::parse(static_cast<std::string const&>((*tag)[AmmoId]));
}

int countAmmo(Player const& player, pack::ResourceId const& ammoId) {
    auto& inventory = player.getInventory();
    return gun::countInventoryAmmo(inventory.getContainerSize(), [&](int slot) {
        auto const& item = inventory.getItem(slot);
        if (readAmmoId(item) == ammoId) {
            return int(item.mCount);
        }
        if (auto box = readAmmoBox(item)) {
            if (box->allTypeCreative) {
                return std::numeric_limits<int>::max();
            }
            if (pack::ResourceId::parse(box->ammoId) == ammoId) {
                if (box->creative) {
                    return std::numeric_limits<int>::max();
                }
                return std::max(0, box->ammoCount);
            }
        }
        return 0;
    });
}

int extractAmmo(Player& player, pack::ResourceId const& ammoId, int needed, std::function<bool()> const& valid) {
    if (needed <= 0) return 0;
    auto& inventory = player.getInventory();
    int taken=0;
    for (int slot=0;slot<inventory.getContainerSize() && taken<needed;++slot) {
        if (valid && !valid()) break;
        auto const& item = inventory.getItem(slot);
        if (readAmmoId(item) == ammoId) {
            int amount=std::min(int(item.mCount),needed-taken);
            if (amount<=0) continue;
            int before=item.mCount;
            // External server-authoritative consumption must not remain an ordinary
            // unbalanced inventory action that can coalesce with the next pickup.
            ItemStack remaining(item);
            remaining.remove(amount);
            if (valid && !valid()) break;
            { debug::invwatch::ModWriteScope modWrite{"ammo-extract",slot,&inventory};
              inventory.setItemWithForceBalance(slot,remaining,true); }
            taken+=amount;
            sendTrackedInventorySlot(player,slot,before,"extract");
            continue;
        }
        if (auto box = readAmmoBox(item)) {
            if (box->allTypeCreative || (box->creative && pack::ResourceId::parse(box->ammoId) == ammoId)) {
                taken = needed;
                break;
            }
            if (pack::ResourceId::parse(box->ammoId) == ammoId && box->ammoCount > 0) {
                int amount = std::min(box->ammoCount, needed - taken);
                if (amount <= 0) continue;
                int before = item.mCount;
                box->ammoCount -= amount;
                if (box->ammoCount <= 0) {
                    box->ammoCount = 0;
                    box->ammoId.clear();
                }
                ItemStack updated(item);
                writeAmmoBox(updated, *box);
                if (valid && !valid()) break;
                { debug::invwatch::ModWriteScope modWrite{"ammo-box-extract", slot, &inventory};
                  inventory.setItemWithForceBalance(slot, updated, true); }
                taken += amount;
                sendTrackedInventorySlot(player, slot, before, "extract-box");
            }
        }
    }
    return taken;
}

int giveAmmo(Player& player, pack::ResourceId const& ammoId, int count, std::function<bool()> const& valid) {
    auto const& packs=TaczMod::getInstance().gunPacks();
    auto ammo=packs.ammo(ammoId); if (!ammo || count<=0) return 0;
    int limit=pack::ammoStackLimit(ammo->index.stackSize),given=0,dropped=0;
    for (int chunk:pack::splitAmmo(count,limit)) {
        if (valid && !valid()) break;
        ItemStack stack; stack.reinit("tacz:ammo",chunk,0);
        if (stack.isNull()) break;
        auto tag=std::make_unique<CompoundTag>(); (*tag)[AmmoId]=StringTag{ammoId.toString()};
        stack.setUserData(std::move(tag));
        int inserted=insertAmmo(player,stack,limit,valid); given+=inserted;
        if (!stack.isNull()) {
            if (valid && !valid()) break;
            int remaining=stack.mCount;
            if (!player.drop(stack,false)) break;
            dropped+=remaining;
        }
    }
    TaczMod::getInstance().getSelf().getLogger().info("[ammo-stack] give id={} requested={} inserted={} dropped={} limit={}",ammoId.toString(),count,given,dropped,limit);
    return given+dropped;
}

} // namespace tacz::nbt
