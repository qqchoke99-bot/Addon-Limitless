#pragma once

// M3 — gun items from packs.
//
// Every gun, ammo and attachment in every loaded pack maps onto exactly one of the three
// item identifiers the behavior pack declares (`tacz:modern_kinetic_gun`, `tacz:ammo`,
// `tacz:attachment`). Which one a stack is comes from its NBT user data, so the native
// side only needs this catalog to turn a pack entry into a real in-game item.
//
// This file is platform-independent and is exercised by the host tests; the Android
// layer consumes `catalogManifest()` and never re-derives names, icons or groups.

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#include "pack/CreativeCatalog.h"
#include "pack/GunPackLoader.h"
#include "pack/PackItems.h"

namespace tacz::items {

// The three Bedrock item identifiers declared by packs/behavior_packs/tacz_bp/items.
enum class BedrockItem : unsigned char { Gun, Ammo, Attachment };

[[nodiscard]] constexpr std::string_view bedrockItemId(BedrockItem item) noexcept {
    switch (item) {
    case BedrockItem::Gun:        return "tacz:modern_kinetic_gun";
    case BedrockItem::Ammo:       return "tacz:ammo";
    case BedrockItem::Attachment: return "tacz:attachment";
    }
    return "tacz:modern_kinetic_gun";
}

// Must match the behavior pack's minecraft:max_stack_size.
[[nodiscard]] constexpr int bedrockMaxStackSize(BedrockItem item) noexcept {
    switch (item) {
    case BedrockItem::Gun:        return 1;
    case BedrockItem::Ammo:       return 64;
    case BedrockItem::Attachment: return 1;
    }
    return 1;
}

// Must match the behavior pack's minecraft:allow_off_hand.
[[nodiscard]] constexpr bool bedrockAllowOffHand(BedrockItem) noexcept { return true; }

// Must match the behavior pack's minecraft:menu_category.
[[nodiscard]] constexpr std::string_view bedrockCreativeCategory(BedrockItem) noexcept {
    return "equipment";
}

[[nodiscard]] constexpr BedrockItem bedrockItemFor(pack::ItemKind kind) noexcept {
    switch (kind) {
    case pack::ItemKind::Gun:        return BedrockItem::Gun;
    case pack::ItemKind::Ammo:       return BedrockItem::Ammo;
    case pack::ItemKind::Attachment: return BedrockItem::Attachment;
    }
    return BedrockItem::Gun;
}

// One pack entry, resolved to everything the native side needs to materialise a stack.
struct ItemSpec {
    pack::ItemIdentity identity {};
    BedrockItem        item = BedrockItem::Gun;
    std::string        identifier;                          // bedrockItemId(item)
    std::string        nameKey;                             // lang key, never empty
    std::string        displayName;                         // localized, formatting stripped
    std::string        iconPath;                            // pack-relative, empty if absent
    int                maxStackSize = 1;
    std::string        creativeGroup;                       // itemGroup.name.*
    nlohmann::json     userData = nlohmann::json::object(); // NBT user data
    bool               hidden = false;
    std::string        packName;

    // Stable lookup key: "<kind>|<ns>:<path>".
    [[nodiscard]] std::string key() const;
};

struct ItemCatalog {
    std::vector<ItemSpec>              items;
    std::map<std::string, size_t>      byKey;
    std::vector<pack::CreativeCatalogGroup> groups;
    size_t gunCount = 0;
    size_t ammoCount = 0;
    size_t attachmentCount = 0;

    [[nodiscard]] ItemSpec const* find(pack::ItemIdentity const& identity) const;
};

// Resolves every non-hidden gun, ammo and attachment in `packs`.
// `locale` is a Bedrock locale code ("en_us", "zh_cn", ...); it only affects display names.
[[nodiscard]] ItemCatalog buildItemCatalog(
    pack::GunPackRegistry const& packs,
    std::string const&           locale = "en_us"
);

// Machine-readable catalog for the native layer. Contains no textures, only paths.
[[nodiscard]] nlohmann::json catalogManifest(ItemCatalog const& catalog);

struct CatalogProblem {
    std::string itemKey;
    std::string message;
};

// Structural checks the host tests run over the real default pack.
[[nodiscard]] std::vector<CatalogProblem> validateItemCatalog(
    pack::GunPackRegistry const& packs,
    ItemCatalog const&           catalog
);

// The creative group a gun/attachment type belongs to ("itemGroup.name.tacz_rifle").
[[nodiscard]] std::string creativeGroupForType(pack::ItemKind kind, std::string_view typeKey);

} // namespace tacz::items
