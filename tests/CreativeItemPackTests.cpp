// Guards the generated per-entry creative item definitions in the behavior pack
// against the real default gun pack (scripts/gen_creative_items.py output).
//
// The Android port cannot reuse the Windows port's creative-injection hook: the
// Android libminecraftpe.so has no `CreativeItemInitializer` symbol. Instead every
// non-hidden pack entry gets its own data-driven `minecraft:item` definition whose
// `menu_category.group` selects the creative tab section. These checks pin that the
// generated pack is complete and internally consistent.

#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "items/ItemCatalog.h"
#include "pack/GunPackLoader.h"

namespace {

namespace fs = std::filesystem;

std::string readFile(fs::path const& path) {
    std::ifstream input(path);
    return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
}

fs::path bpItemsDir() { return fs::path(TACZ_PROJECT_DIR) / "packs/behavior_packs/tacz_bp/items"; }
fs::path rpDir() { return fs::path(TACZ_PROJECT_DIR) / "packs/resource_packs/tacz_rp"; }

std::map<std::string, nlohmann::json> loadItemDefinitions() {
    std::map<std::string, nlohmann::json> out;
    for (auto const& entry : fs::directory_iterator(bpItemsDir())) {
        if (!entry.is_regular_file() || entry.path().extension() != ".json") {
            continue;
        }
        auto document = nlohmann::json::parse(std::ifstream(entry.path()));
        auto const& item = document.at("minecraft:item");
        out.emplace(item.at("description").at("identifier").get<std::string>(), item);
    }
    return out;
}

std::set<std::string> langKeys(fs::path const& file) {
    std::set<std::string> keys;
    std::ifstream in(file);
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty() || line.front() == '#') continue;
        auto eq = line.find('=');
        if (eq != std::string::npos) keys.insert(line.substr(0, eq));
    }
    return keys;
}

std::string expectedIdentifier(tacz::pack::ItemKind kind, std::string const& path) {
    switch (kind) {
    case tacz::pack::ItemKind::Gun:        return "tacz:gun_" + path;
    case tacz::pack::ItemKind::Ammo:       return "tacz:ammo_" + path;
    case tacz::pack::ItemKind::Attachment: return "tacz:attachment_" + path;
    }
    return {};
}

} // namespace

#ifdef TACZ_GUNPACK_DIR

TEST_CASE("Behavior pack declares one creative item per visible pack entry") {
    auto root = fs::path(TACZ_GUNPACK_DIR);
    REQUIRE(fs::exists(root / "gunpack.meta.json"));

    tacz::pack::GunPackRegistry                          packs;
    std::vector<std::unique_ptr<tacz::pack::PackSource>> sources;
    sources.push_back(tacz::pack::openFolderPack(root));
    packs.load(std::move(sources), [](auto const&) {}, [](auto const&) {});

    auto const catalog = tacz::items::buildItemCatalog(packs, "en_us");
    auto const defs    = loadItemDefinitions();
    auto const lang    = langKeys(rpDir() / "texts/en_US.lang");
    auto const atlas   = nlohmann::json::parse(readFile(rpDir() / "textures/item_texture.json"))
                           .at("texture_data");

    std::set<std::string> seen;
    std::size_t visible = 0;
    for (auto const& spec : catalog.items) {
        if (spec.hidden) continue;
        ++visible;
        CAPTURE(spec.key());
        auto const identifier = expectedIdentifier(spec.identity.kind, spec.identity.id.path);
        REQUIRE(seen.insert(identifier).second);

        auto it = defs.find(identifier);
        INFO("missing item definition for ", identifier);
        REQUIRE(it != defs.end());

        auto const& description = it->second.at("description");
        CHECK(description.at("menu_category").at("category") == "equipment");
        CHECK(description.at("menu_category").at("group") == spec.creativeGroup);
        CHECK(lang.contains(spec.creativeGroup));

        auto const& components = it->second.at("components");
        CHECK(components.at("minecraft:max_stack_size") == spec.maxStackSize);
        CHECK(lang.contains(spec.nameKey));

        // The display name must be a literal, not the lang key: a key only
        // resolves while the resource pack is active, and when it is not the
        // engine shows `item.<identifier>` (e.g. `item.tacz:ak47`) instead.
        auto const displayName = components.at("minecraft:display_name").at("value").get<std::string>();
        CAPTURE(displayName);
        CHECK_FALSE(displayName.empty());
        CHECK(displayName != spec.nameKey);
        CHECK(displayName.rfind("tacz.", 0) != 0);
        CHECK(displayName.rfind("item.", 0) != 0);
        CHECK(displayName.find("tacz:") == std::string::npos);
        // UTF-8 encoding of the legacy colour-code marker (U+00A7).
        CHECK(displayName.find("\xC2\xA7") == std::string::npos);

        auto const texture = components.at("minecraft:icon").at("textures").at("default")
                                 .get<std::string>();
        REQUIRE(atlas.contains(texture));
        CHECK(fs::exists(rpDir() / "textures/items" / (texture + ".png")));
    }

    // The three generic carrier definitions stay out of the creative inventory;
    // they exist so the native layer can materialise a stack by NBT.
    for (auto const* stem : {"modern_kinetic_gun", "ammo", "attachment"}) {
        auto it = defs.find("tacz:" + std::string(stem));
        REQUIRE(it != defs.end());
        CHECK(it->second.at("description").at("menu_category").at("category") == "none");
    }

    CHECK(visible == 206);
}

TEST_CASE("Every item icon resolves through the resource pack atlas") {
    auto const defs  = loadItemDefinitions();
    auto const atlas = nlohmann::json::parse(readFile(rpDir() / "textures/item_texture.json"))
                           .at("texture_data");
    for (auto const& [identifier, item] : defs) {
        auto const& icon = item.at("components").at("minecraft:icon").at("textures");
        for (auto const& [_, texture] : icon.items()) {
            CAPTURE(identifier + " -> " + texture.get<std::string>());
            REQUIRE(atlas.contains(texture.get<std::string>()));
            CHECK(fs::exists(rpDir() / "textures/items" / (texture.get<std::string>() + ".png")));
        }
    }
}

#endif
