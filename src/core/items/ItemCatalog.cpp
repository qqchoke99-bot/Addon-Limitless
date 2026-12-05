#include "items/ItemCatalog.h"

#include <algorithm>
#include <set>

#include "pack/CreativeCatalog.h"

namespace tacz::items {
namespace {

std::string nameKeyFor(pack::ItemIdentity const& identity, pack::GunPackRegistry const& packs) {
    std::string name;
    if (identity.kind == pack::ItemKind::Gun) {
        if (auto const* gun = packs.gun(identity.id)) name = gun->index.name;
    } else if (identity.kind == pack::ItemKind::Ammo) {
        if (auto const* ammo = packs.ammo(identity.id)) name = ammo->index.name;
    } else {
        if (auto const* attachment = packs.attachment(identity.id)) name = attachment->index.name;
    }
    return name.empty() ? identity.id.toString() : name;
}

std::string packNameFor(pack::ItemIdentity const& identity, pack::GunPackRegistry const& packs) {
    if (identity.kind == pack::ItemKind::Gun) {
        if (auto const* gun = packs.gun(identity.id)) return gun->packName;
    } else if (identity.kind == pack::ItemKind::Ammo) {
        if (auto const* ammo = packs.ammo(identity.id)) return ammo->packName;
    } else {
        if (auto const* attachment = packs.attachment(identity.id)) return attachment->packName;
    }
    return {};
}

// CreativeCatalog.h lists the groups in display order; the type key is the lower-cased
// pack index type, unmatched entries fall back to the "other" group.
std::string asciiLower(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (unsigned char c : text) {
        out.push_back((c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : static_cast<char>(c));
    }
    return out;
}

} // namespace

std::string ItemSpec::key() const {
    std::string out;
    switch (identity.kind) {
    case pack::ItemKind::Gun:        out = "gun|"; break;
    case pack::ItemKind::Ammo:       out = "ammo|"; break;
    case pack::ItemKind::Attachment: out = "attachment|"; break;
    }
    return out + identity.id.toString();
}

ItemSpec const* ItemCatalog::find(pack::ItemIdentity const& identity) const {
    ItemSpec probe;
    probe.identity = identity;
    auto it = byKey.find(probe.key());
    return it == byKey.end() ? nullptr : &items[it->second];
}

std::string creativeGroupForType(pack::ItemKind kind, std::string_view typeKey) {
    std::string const type = asciiLower(typeKey);
    if (kind == pack::ItemKind::Gun) {
        for (auto const& group : pack::CreativeGunGroups) {
            if (type == group.typeKey) return std::string(group.groupName);
        }
        return std::string(pack::CreativeGunFallbackGroup.groupName);
    }
    if (kind == pack::ItemKind::Attachment) {
        for (auto const& group : pack::CreativeAttachmentGroups) {
            if (type == group.typeKey) return std::string(group.groupName);
        }
        return std::string(pack::CreativeAttachmentFallbackGroup.groupName);
    }
    return std::string(pack::CreativeAmmoGroup.groupName);
}

ItemCatalog buildItemCatalog(pack::GunPackRegistry const& packs, std::string const& locale) {
    ItemCatalog catalog;

    auto add = [&](pack::ItemIdentity const& identity, std::string const& nameKey,
                   std::string const& creativeGroup, bool hidden, pack::GunData const* gun) {
        ItemSpec spec;
        spec.identity     = identity;
        spec.item         = bedrockItemFor(identity.kind);
        spec.identifier   = std::string(bedrockItemId(spec.item));
        spec.nameKey      = nameKey;
        spec.displayName  = pack::itemName(packs, identity, locale);
        spec.iconPath     = pack::itemIcon(packs, identity).value_or("");
        spec.maxStackSize = bedrockMaxStackSize(spec.item);
        spec.creativeGroup = creativeGroup;
        spec.userData     = pack::itemUserData(identity, gun);
        spec.hidden       = hidden;
        spec.packName     = packNameFor(identity, packs);

        std::string const key = spec.key();
        if (catalog.byKey.contains(key)) return; // duplicate pack entry: keep the first
        catalog.byKey.emplace(key, catalog.items.size());
        switch (identity.kind) {
        case pack::ItemKind::Gun:        ++catalog.gunCount; break;
        case pack::ItemKind::Ammo:       ++catalog.ammoCount; break;
        case pack::ItemKind::Attachment: ++catalog.attachmentCount; break;
        }
        catalog.items.push_back(std::move(spec));
    };

    for (auto const& [id, entry] : packs.guns()) {
        pack::ItemIdentity const identity{pack::ItemKind::Gun, id};
        add(identity, nameKeyFor(identity, packs), creativeGroupForType(pack::ItemKind::Gun, entry.index.type),
            false, &entry.data);
    }
    for (auto const& [id, entry] : packs.attachments()) {
        pack::ItemIdentity const identity{pack::ItemKind::Attachment, id};
        add(identity, nameKeyFor(identity, packs),
            creativeGroupForType(pack::ItemKind::Attachment, entry.index.type), entry.index.hidden, nullptr);
    }
    for (auto const& [id, entry] : packs.ammos()) {
        pack::ItemIdentity const identity{pack::ItemKind::Ammo, id};
        add(identity, nameKeyFor(identity, packs), creativeGroupForType(pack::ItemKind::Ammo, {}), false, nullptr);
    }

    catalog.groups = pack::buildCreativeCatalog(packs).groups;
    return catalog;
}

nlohmann::json catalogManifest(ItemCatalog const& catalog) {
    nlohmann::json items = nlohmann::json::array();
    for (auto const& spec : catalog.items) {
        // Hidden entries stay in the manifest: the native side still has to materialise
        // their stacks, it just must not offer them in the creative catalogue.
        items.push_back(nlohmann::json{
            {"key", spec.key()},
            {"kind", std::string(pack::itemType(spec.identity.kind))},
            {"id", spec.identity.id.toString()},
            {"item", spec.identifier},
            {"name_key", spec.nameKey},
            {"name", spec.displayName},
            {"icon", spec.iconPath},
            {"max_stack", spec.maxStackSize},
            {"creative_group", spec.creativeGroup},
            {"hidden", spec.hidden},
            {"pack", spec.packName},
        });
    }
    return nlohmann::json{
        {"counts", nlohmann::json{
                       {"gun", catalog.gunCount},
                       {"ammo", catalog.ammoCount},
                       {"attachment", catalog.attachmentCount},
                   }},
        {"items", std::move(items)},
    };
}

std::vector<CatalogProblem> validateItemCatalog(
    pack::GunPackRegistry const& packs,
    ItemCatalog const&           catalog
) {
    std::vector<CatalogProblem> problems;

    if (catalog.items.size() != catalog.byKey.size()) {
        problems.push_back({"*", "catalog items and index disagree on size"});
    }
    if (catalog.gunCount != packs.guns().size()) {
        problems.push_back({"*", "gun count does not match the registry"});
    }
    if (catalog.ammoCount != packs.ammos().size()) {
        problems.push_back({"*", "ammo count does not match the registry"});
    }

    for (auto const& spec : catalog.items) {
        if (spec.identifier != bedrockItemId(spec.item)) {
            problems.push_back({spec.key(), "identifier does not match its Bedrock item"});
        }
        if (spec.maxStackSize != bedrockMaxStackSize(spec.item)) {
            problems.push_back({spec.key(), "stack size does not match the behavior pack"});
        }
        if (spec.nameKey.empty()) {
            problems.push_back({spec.key(), "empty name key"});
        }
        if (spec.creativeGroup.empty()) {
            problems.push_back({spec.key(), "empty creative group"});
        }
        if (!spec.iconPath.empty() && !packs.hasFile(spec.iconPath)) {
            problems.push_back({spec.key(), "icon path is not in the pack: " + spec.iconPath});
        }
        if (spec.identity.kind == pack::ItemKind::Gun) {
            auto const& data = spec.userData;
            if (!data.contains("GunId") || !data.contains("GunCurrentAmmoCount")) {
                problems.push_back({spec.key(), "gun user data is incomplete"});
            }
        }
    }
    return problems;
}

} // namespace tacz::items
