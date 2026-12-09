#pragma once

#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

#include "pack/GunPackLoader.h"
#include "pack/PackItems.h"

class Level;
#ifdef TACZ_CLIENT
class IClientInstance;
#endif

// Injects loaded gunpack guns, attachments, and ammo into Bedrock's vanilla
// Equipment creative tab via CreativeItemInitializer::initializeFromCraftingItemCatalog.
// Runs on Dedicated BDS and on the client-hosted integrated server.
// Installed in TaczMod::load() because BDS initializes CreativeItemRegistry
// before enableAllMods().
namespace tacz::server::creative {

void load();
void disable();
void onGunPacksReloadedServer(Level& level);
#ifdef TACZ_CLIENT
void onGunPacksReloadedClient(IClientInstance& client);
#endif

struct CreativeGroupPrunePlan {
    std::vector<uint32_t>   keptItemIndexes;
    std::vector<uint32_t>   removedItemIndexes;
    std::optional<uint32_t> replacementIconItemIndex;
    bool                    shouldRemoveGroup = false;
};

[[nodiscard]] inline bool isTaczCreativeGroupName(std::string_view name) noexcept {
    return name.starts_with("itemGroup.name.tacz_");
}

[[nodiscard]] inline bool isCreativeIdentityAlive(
    pack::GunPackRegistry const&             packs,
    std::optional<pack::ItemIdentity> const& identity
) {
    if (!identity) return false;
    switch (identity->kind) {
    case pack::ItemKind::Gun:
        return packs.gun(identity->id) != nullptr;
    case pack::ItemKind::Ammo:
        return packs.ammo(identity->id) != nullptr;
    case pack::ItemKind::Attachment: {
        auto const* attachment = packs.attachment(identity->id);
        return attachment != nullptr && !attachment->index.hidden;
    }
    }
    return false;
}

template <typename AlivePred>
[[nodiscard]] CreativeGroupPrunePlan planCreativeGroupPrune(
    std::vector<uint32_t> const& itemIndexes,
    AlivePred&&                  isEntryAlive,
    bool                         iconAlive
) {
    CreativeGroupPrunePlan plan;
    plan.keptItemIndexes.reserve(itemIndexes.size());
    for (uint32_t const idx : itemIndexes) {
        if (isEntryAlive(idx)) {
            plan.keptItemIndexes.push_back(idx);
        } else {
            plan.removedItemIndexes.push_back(idx);
        }
    }
    plan.shouldRemoveGroup = plan.keptItemIndexes.empty();
    if (!iconAlive && !plan.keptItemIndexes.empty()) {
        plan.replacementIconItemIndex = plan.keptItemIndexes.front();
    }
    return plan;
}

} // namespace tacz::server::creative
