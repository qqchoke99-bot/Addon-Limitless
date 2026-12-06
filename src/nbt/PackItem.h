#pragma once
#include "pack/PackItems.h"
class CompoundTag;
class ItemStack;
class ItemStackBase;
class Player;
namespace tacz::pack {
class GunPackRegistry;
}
namespace tacz::nbt {
std::optional<pack::ItemIdentity> readItemIdentity(ItemStackBase const& item);
std::optional<pack::ResourceId> readBlockId(ItemStackBase const& item);
std::optional<pack::ResourceId> resolvedBlockId(ItemStackBase const& item);
void writeBlockId(ItemStack& item, pack::ResourceId const& id);
std::optional<pack::ResourceId> readAttachmentId(ItemStackBase const& item);
void writeAttachmentId(ItemStack& item,pack::ResourceId const& id);
void applyDefaultBuiltInAttachments(CompoundTag& root, pack::GunPackRegistry const& packs, pack::GunData const& gun);
bool giveGun(Player& player,pack::ResourceId const& id);
bool giveAttachment(Player& player,pack::ResourceId const& id);
void enablePackItems();
void disablePackItems();
void onPackReload();
}
