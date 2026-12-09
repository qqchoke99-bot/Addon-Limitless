#include "nbt/GunItem.h"
#include "debug/InventoryWatch.h"

#include <limits>
#include <memory>

#include "mc/deps/nbt/ByteTag.h"
#include "mc/deps/nbt/CompoundTag.h"
#include "mc/deps/nbt/CompoundTagVariant.h"
#include "mc/deps/nbt/IntTag.h"
#include "mc/deps/nbt/FloatTag.h"
#include "mc/deps/nbt/StringTag.h"
#include "mc/network/packet/InventorySlotPacket.h"
#include "mc/world/ContainerID.h"
#include "mc/world/actor/ActorCategory.h"
#include "mc/world/actor/Mob.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/actor/player/Inventory.h"
#include "mc/world/item/ItemStack.h"

#include "nbt/GunNbt.h"
#include "nbt/InventorySync.h"
#include "model/InventorySlotSync.h"
#include "gun/ShootRules.h"
#include "pack/AttachmentEffects.h"
#include "mod/TaczMod.h"

namespace tacz::nbt {

namespace {
void writeHeatTags(CompoundTag& tag, gun::HeatState const& heat) {
    tag["HeatAmount"] = FloatTag{gun::storedHeat(heat.amount)};
    tag["OverHeated"] = ByteTag{heat.locked ? 1 : 0};
}

void commitInventoryGunItem(Player& player, int slot, ItemStack const& item, char const* reason) {
    auto& inventory = player.getInventory();
    int before = inventory.getItem(slot).mCount;
    // NBT participates in the native transaction balance key. Keep the existing
    // force-balanced write, immediate single-slot packet and same-slot baseline.
    { debug::invwatch::ModWriteScope modWrite{reason, slot, &inventory};
      model::writeServerInventorySlot(inventory, slot, item); }
    InventorySlotPacket packet{InventorySlotPacketPayload{ContainerID::Inventory, slot, inventory.getItem(slot)}};
    player.sendNetworkPacket(packet);
    recordSentInventorySlot(player, slot, before, "gun-nbt");
}

void commitSelectedGunItem(Player& player, ItemStack const& item, char const* reason) {
    commitInventoryGunItem(player, player.getSelectedItemSlot(), item, reason);
}
}

void writeGunHeat(ItemStack& item, gun::HeatState const& heat) {
    auto tag = item.mUserData ? item.mUserData->clone() : std::make_unique<CompoundTag>();
    writeHeatTags(*tag, heat);
    item.setUserData(std::move(tag));
}

void writeInventoryGunHeat(Player& player, int slot, gun::HeatState const& heat) {
    auto& inventory = player.getInventory();
    ItemStack item(inventory.getItem(slot));
    int before = item.mCount;
    writeGunHeat(item, heat);
    { debug::invwatch::ModWriteScope modWrite{"heat",slot,&inventory};
      model::writeServerInventorySlot(inventory, slot, item); }
    InventorySlotPacket packet{InventorySlotPacketPayload{ContainerID::Inventory, slot, inventory.getItem(slot)}};
    player.sendNetworkPacket(packet);
    recordSentInventorySlot(player, slot, before, "gun-nbt");
}

std::string fireModeName(std::optional<pack::FireMode> mode) {
    if (!mode) return "UNKNOWN";
    switch (*mode) {
    case pack::FireMode::Auto:
        return "AUTO";
    case pack::FireMode::Semi:
        return "SEMI";
    case pack::FireMode::Burst:
        return "BURST";
    }
    return "UNKNOWN";
}

std::optional<pack::FireMode> parseFireModeName(std::string const& name) {
    if (name == "AUTO") return pack::FireMode::Auto;
    if (name == "SEMI") return pack::FireMode::Semi;
    if (name == "BURST") return pack::FireMode::Burst;
    return std::nullopt;
}

std::optional<GunItemState> readGun(ItemStackBase const& item) {
    auto const& tag = item.mUserData;
    if (!tag || !tag->contains(GunId, Tag::String)) return std::nullopt;
    auto id = pack::ResourceId::parse(static_cast<std::string const&>((*tag)[GunId]));
    if (!id) return std::nullopt;
    GunItemState state{*id};
    if (tag->contains(GunDisplayId,Tag::String))
        state.displayId=pack::ResourceId::parse(static_cast<std::string const&>((*tag)[GunDisplayId]));
    if (tag->contains(GunFireMode, Tag::String)) {
        state.fireMode = parseFireModeName(static_cast<std::string const&>((*tag)[GunFireMode]));
    }
    if (tag->contains(GunCurrentAmmoCount, Tag::Int)) state.ammo = static_cast<int>((*tag)[GunCurrentAmmoCount]);
    if (tag->contains(HasBulletInBarrel, Tag::Byte)) state.barrel = static_cast<int>((*tag)[HasBulletInBarrel]) != 0;
    if (tag->contains("HeatAmount", Tag::Float) || tag->contains("OverHeated", Tag::Byte)) {
        state.heat = gun::HeatState{};
        if (tag->contains("HeatAmount", Tag::Float)) state.heat->amount = gun::storedHeat((*tag)["HeatAmount"].get<FloatTag>().data);
        if (tag->contains("OverHeated", Tag::Byte)) state.heat->locked = static_cast<int>((*tag)["OverHeated"]) != 0;
    }
    if (tag->contains("DummyAmmo", Tag::Int)) state.dummyAmmo = std::max(0, static_cast<int>((*tag)["DummyAmmo"]));
    if (tag->contains("MaxDummyAmmo", Tag::Int)) state.maxDummyAmmo = std::max(0, static_cast<int>((*tag)["MaxDummyAmmo"]));
    if (tag->contains("TaczAttachmentRevision",Tag::Int)) state.attachmentRevision=static_cast<int>((*tag)["TaczAttachmentRevision"]);
    auto const zoomNbt = readNbt(tag.get(), {"AttachmentSCOPE", "tag"}, std::string(ZoomNumber), 1);
    if (zoomNbt.is_number_integer()) {
        state.scopeZoomNumber = std::max(0, zoomNbt.get<int>());
    } else if (tag->contains(std::string(BuiltinZoomNumber), Tag::Int)) {
        state.scopeZoomNumber = std::max(0, static_cast<int>((*tag)[std::string(BuiltinZoomNumber)]));
    }
    auto const& packs=TaczMod::getInstance().gunPacks();
    auto entry=packs.gun(state.gunId);
    if (entry) state.attachments=gun::readInstalledAttachments(&entry->data.allowAttachmentTypes,
        [&](auto const& path,auto const& key,int mode) { return readNbt(tag.get(),path,key,mode); });
    return state;
}

int magazineLevel(GunItemState const& state,pack::GunData const& data) {
    return pack::attachmentMagLevel(TaczMod::getInstance().gunPacks(),data,state.attachments);
}
int maxAmmoCount(GunItemState const& state,pack::GunData const& data) {
    return gun::attachmentCapacity(data,magazineLevel(state,data));
}
float adsTime(GunItemState const& state,pack::GunData const& data) {
    return static_cast<float>(pack::attachmentProperty(TaczMod::getInstance().gunPacks(),data,state.attachments,
        data.aimTime,"ads","ads_addend"));
}

nlohmann::json readNbt(CompoundTag const* tag, std::vector<std::string> const& path, std::string const& key, int mode) {
    if (path.size() > 64) return {};
    for (auto const& p : path) {
        if (!tag || !tag->contains(p, Tag::Compound)) return {};
        tag = &(*tag)[p].get<CompoundTag>();
    }
    if (!tag || !tag->contains(key)) return {};
    auto const& value = (*tag)[key];
    if (mode == 0) return static_cast<int>(value.index());
    switch (static_cast<Tag::Type>(value.index())) {
    case Tag::Byte: return static_cast<schar>(value.get<ByteTag>().data);
    case Tag::Short: return value.get<ShortTag>().data;
    case Tag::Int: return value.get<IntTag>().data;
    case Tag::Int64: return value.get<Int64Tag>().data;
    case Tag::Float: return value.get<FloatTag>().data;
    case Tag::Double: return value.get<DoubleTag>().data;
    case Tag::String: return static_cast<std::string const&>(value.get<StringTag>());
    default: return {};
    }
}

bool populateGunStack(ItemStack& item, GunItemState const& state) {
    if (item.isNull()) return false;
    auto tag = item.mUserData ? item.mUserData->clone() : std::make_unique<CompoundTag>();
    (*tag)[GunId]               = StringTag{state.gunId.toString()};
    (*tag)[GunFireMode]         = StringTag{fireModeName(state.fireMode)};
    (*tag)[GunCurrentAmmoCount] = IntTag{state.ammo};
    (*tag)[HasBulletInBarrel]   = ByteTag{state.barrel ? 1 : 0};
    if (state.heat) {
        writeHeatTags(*tag, *state.heat);
    }
    if (state.dummyAmmo) (*tag)["DummyAmmo"] = IntTag{std::max(0, *state.dummyAmmo)};
    item.setUserData(std::move(tag));
    return true;
}

bool writeInventoryGun(Player& player, int slot, GunItemState const& state, char const* reason) {
    ItemStack item(player.getInventory().getItem(slot));
    if (!populateGunStack(item, state)) return false;
    commitInventoryGunItem(player, slot, item, reason);
    return true;
}

bool writeOffhandGun(Player& player, GunItemState const& state, char const* reason) {
    (void)reason;
    ItemStack item(player.getOffhandSlot());
    if (!populateGunStack(item, state)) return false;
    item.serverInitNetId();
    player.setOffhandSlot(item);
    InventorySlotPacket packet{InventorySlotPacketPayload{ContainerID::Offhand, 0, player.getOffhandSlot()}};
    player.sendNetworkPacket(packet);
    return true;
}

bool writeSelectedGun(Player& player, GunItemState const& state, char const* reason) {
    ItemStack item(player.getSelectedItem());
    if (!populateGunStack(item, state)) return false;
    commitSelectedGunItem(player,item,reason);
    return true;
}

bool editMainHandGun(Actor& target, admin::Field field, std::int64_t value) {
    if (!admin::makeEdit(field,value) || !target.isAlive()
        || (!target.isPlayer() && !target.hasCategory(ActorCategory::Mob))) return false;
    auto* player=target.isPlayer() ? static_cast<Player*>(&target) : nullptr;
    ItemStack item(player ? player->getSelectedItem() : target.getCarriedItem());
    if (item.isNull() || !readGun(item)) return false;
    auto tag=item.mUserData->clone();
    if (!admin::applyEdit(*tag,field,value,[](CompoundTag& data,std::string_view key,int amount) {
        data[std::string(key)]=IntTag{amount};
    })) return false;
    item.setUserData(std::move(tag));
    if (player) commitSelectedGunItem(*player,item,"admin-gun-edit");
    else {
        target.setCarriedItem(item);
        static_cast<Mob&>(target).sendInventory(false);
    }
    return true;
}

bool setMainHandAttachmentLock(Actor& target, bool locked) {
    if (!target.isAlive() || (!target.isPlayer() && !target.hasCategory(ActorCategory::Mob))) return false;
    auto* player = target.isPlayer() ? static_cast<Player*>(&target) : nullptr;
    ItemStack item(player ? player->getSelectedItem() : target.getCarriedItem());
    if (item.isNull() || !readGun(item)) return false;
    auto tag = item.mUserData->clone();
    admin::applyAttachmentLock(*tag, locked, [](CompoundTag& data, std::string_view key, std::int8_t value) {
        data[std::string(key)] = ByteTag{value};
    });
    item.setUserData(std::move(tag));
    if (player) commitSelectedGunItem(*player, item, "admin-attachment-lock");
    else {
        target.setCarriedItem(item);
        static_cast<Mob&>(target).sendInventory(false);
    }
    return true;
}

bool cycleSelectedScopeZoom(Player& player, int& outZoomNumber) {
    ItemStack item(player.getSelectedItem());
    auto state = item.isNull() ? std::nullopt : readGun(item);
    if (!state || !item.mUserData) return false;
    auto const& packs = TaczMod::getInstance().gunPacks();
    auto const* entry = packs.gun(state->gunId);
    if (!entry) return false;

    auto tag = item.mUserData->clone();
    std::string const scopeKey = "AttachmentSCOPE";
    bool hasInstalledScopeTag = false;
    if (tag->contains(scopeKey, Tag::Compound)) {
        auto& scopeCompound = (*tag)[scopeKey].get<CompoundTag>();
        if (scopeCompound.contains("tag", Tag::Compound)) {
            auto& innerTag = scopeCompound["tag"].get<CompoundTag>();
            if (innerTag.contains("AttachmentId", Tag::String)) {
                auto const& idStr = static_cast<std::string const&>(innerTag["AttachmentId"]);
                if (!idStr.empty() && idStr != gun::EmptyAttachment) {
                    hasInstalledScopeTag = true;
                    int current = innerTag.contains(std::string(ZoomNumber), Tag::Int)
                        ? std::max(0, static_cast<int>(innerTag[std::string(ZoomNumber)]))
                        : 0;
                    outZoomNumber = (current + 1) % (std::numeric_limits<int>::max() - 1);
                    innerTag[std::string(ZoomNumber)] = IntTag{outZoomNumber};
                }
            }
        }
    }
    if (!hasInstalledScopeTag) {
        auto builtin = pack::effectiveSlotAttachmentId(entry->data, state->attachments, 0);
        if (!builtin) return false;
        int current = tag->contains(std::string(BuiltinZoomNumber), Tag::Int)
            ? std::max(0, static_cast<int>((*tag)[std::string(BuiltinZoomNumber)]))
            : 0;
        outZoomNumber = (current + 1) % (std::numeric_limits<int>::max() - 1);
        (*tag)[std::string(BuiltinZoomNumber)] = IntTag{outZoomNumber};
    }

    item.setUserData(std::move(tag));
    commitSelectedGunItem(player, item, "scope-zoom");
    return true;
}

GunItemState freshGun(pack::ResourceId const& gunId, pack::GunData const& data) {
    GunItemState state{gunId};
    state.fireMode = data.fireModes.empty() ? std::nullopt : data.fireModes.front();
    auto ammo=gun::initialAmmo(data);
    state.ammo     = ammo.magazine;
    state.barrel   = ammo.barrel;
    if (data.heat) state.heat = gun::HeatState{};
    return state;
}

} // namespace tacz::nbt
