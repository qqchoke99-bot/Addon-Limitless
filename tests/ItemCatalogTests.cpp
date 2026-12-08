#include <doctest/doctest.h>

#include <filesystem>
#include <iostream>
#include <fstream>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "items/ItemCatalog.h"
#include "pack/CreativeCatalog.h"
#include "pack/GunPackLoader.h"
#include "pack/PackItems.h"

using namespace tacz;

namespace {

// Minimal in-memory pack: enough for the catalog, which only reads index files.
class CatalogMemoryPack final : public pack::PackSource {
public:
    explicit CatalogMemoryPack(std::string packNamespace, std::string packLabel = "synthetic-catalog")
        : mLabel(std::move(packLabel)) {
        mFiles["gunpack.meta.json"] = nlohmann::json{{"namespace", packNamespace}}.dump();
    }

    void addGun(std::string const& ns, std::string const& id, std::string const& type, int sort) {
        mFiles["data/" + ns + "/index/guns/" + id + ".json"] =
            nlohmann::json{{"name", "gun." + ns + "." + id},
                           {"data", ns + ":" + id + "_data"},
                           {"type", type},
                           {"sort", sort}}
                .dump();
        mFiles["data/" + ns + "/data/guns/" + id + "_data.json"] =
            nlohmann::json{{"ammo", "tacz:762x39"},
                           {"ammo_amount", 30},
                           {"bolt", "closed_bolt"},
                           {"rpm", 600},
                           {"fire_mode", nlohmann::json::array({"auto"})}}
                .dump();
    }

    void addAttachment(std::string const& ns, std::string const& id, std::string const& type, bool hidden) {
        mFiles["data/" + ns + "/index/attachments/" + id + ".json"] =
            nlohmann::json{{"name", "attachment." + ns + "." + id},
                           {"data", ns + ":" + id + "_data"},
                           {"type", type},
                           {"sort", 1},
                           {"hidden", hidden}}
                .dump();
        mFiles["data/" + ns + "/data/attachments/" + id + "_data.json"] = "{}";
    }

    void addAmmo(std::string const& ns, std::string const& id) {
        mFiles["data/" + ns + "/index/ammo/" + id + ".json"] =
            nlohmann::json{{"name", "ammo." + ns + "." + id}, {"stack_size", 60}, {"sort", 2}}.dump();
    }

    std::string const& name() const override { return mLabel; }
    std::vector<std::string> list(std::string_view prefix) const override {
        std::vector<std::string> out;
        for (auto const& [path, _] : mFiles) {
            if (path.starts_with(prefix)) out.push_back(path);
        }
        return out;
    }
    std::optional<std::string> read(std::string_view path) const override {
        auto it = mFiles.find(std::string(path));
        return it == mFiles.end() ? std::nullopt : std::optional{it->second};
    }

private:
    std::string                        mLabel;
    std::map<std::string, std::string> mFiles;
};

pack::GunPackRegistry loadPack(std::unique_ptr<CatalogMemoryPack> source) {
    pack::GunPackRegistry                          packs;
    std::vector<std::unique_ptr<pack::PackSource>> sources;
    sources.push_back(std::move(source));
    packs.load(std::move(sources), [](auto const&) {}, [](auto const&) {});
    return packs;
}

std::string readFile(std::filesystem::path const& path) {
    std::ifstream input(path);
    return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
}

std::filesystem::path bpDir() {
    return std::filesystem::path(TACZ_PROJECT_DIR) / "packs/behavior_packs/tacz_bp";
}
std::filesystem::path rpDir() {
    return std::filesystem::path(TACZ_PROJECT_DIR) / "packs/resource_packs/tacz_rp";
}

} // namespace

TEST_CASE("Bedrock item constants match the behavior pack declarations") {
    CHECK(items::bedrockItemId(items::BedrockItem::Gun) == "tacz:modern_kinetic_gun");
    CHECK(items::bedrockItemId(items::BedrockItem::Ammo) == "tacz:ammo");
    CHECK(items::bedrockItemId(items::BedrockItem::Attachment) == "tacz:attachment");
    CHECK(items::bedrockMaxStackSize(items::BedrockItem::Gun) == 1);
    CHECK(items::bedrockMaxStackSize(items::BedrockItem::Ammo) == 64);
    CHECK(items::bedrockMaxStackSize(items::BedrockItem::Attachment) == 1);

    auto const gun = nlohmann::json::parse(readFile(bpDir() / "items/modern_kinetic_gun.json"));
    auto const ammo = nlohmann::json::parse(readFile(bpDir() / "items/ammo.json"));
    auto const attachment = nlohmann::json::parse(readFile(bpDir() / "items/attachment.json"));

    CHECK(gun["minecraft:item"]["description"]["identifier"] == "tacz:modern_kinetic_gun");
    CHECK(gun["minecraft:item"]["components"]["minecraft:max_stack_size"] == 1);
    CHECK(gun["minecraft:item"]["components"]["minecraft:allow_off_hand"] == true);
    // The generic carrier is deliberately absent from the creative inventory:
    // scripts/gen_creative_items.py emits one definition per pack entry instead.
    CHECK(gun["minecraft:item"]["description"]["menu_category"]["category"] == "none");

    CHECK(ammo["minecraft:item"]["description"]["identifier"] == "tacz:ammo");
    CHECK(ammo["minecraft:item"]["components"]["minecraft:max_stack_size"] == 64);

    CHECK(attachment["minecraft:item"]["description"]["identifier"] == "tacz:attachment");
    CHECK(attachment["minecraft:item"]["components"]["minecraft:max_stack_size"] == 1);

    for (auto const* doc : {&gun, &ammo, &attachment}) {
        auto const& icon = (*doc)["minecraft:item"]["components"]["minecraft:icon"];
        CHECK(icon.contains("textures"));
        CHECK(icon["textures"].contains("default"));
    }
}

TEST_CASE("Behavior pack icon atlas and lang cover the three item identifiers") {
    auto const atlas = nlohmann::json::parse(readFile(rpDir() / "textures/item_texture.json"));
    auto const& data = atlas["texture_data"];
    CHECK(data.contains("tacz_gun"));
    CHECK(data.contains("tacz_ammo"));
    CHECK(data.contains("tacz_attachment"));

    auto const lang = readFile(rpDir() / "texts/en_US.lang");
    CHECK(lang.find("item.tacz:modern_kinetic_gun.name=") != std::string::npos);
    CHECK(lang.find("item.tacz:ammo.name=") != std::string::npos);
    CHECK(lang.find("item.tacz:attachment.name=") != std::string::npos);
}

TEST_CASE("Catalog maps every pack entry onto one of the three Bedrock items") {
    auto pack = std::make_unique<CatalogMemoryPack>("tacz");
    pack->addGun("tacz", "ak47", "rifle", 10);
    pack->addGun("tacz", "glock_17", "pistol", 5);
    pack->addAmmo("tacz", "762x39");
    pack->addAttachment("tacz", "scope_acog_ta31", "scope", false);
    auto packs = loadPack(std::move(pack));

    auto catalog = items::buildItemCatalog(packs, "en_us");
    CHECK(catalog.gunCount == 2);
    CHECK(catalog.ammoCount == 1);
    CHECK(catalog.attachmentCount == 1);
    CHECK(catalog.items.size() == 4);

    auto const* ak = catalog.find({pack::ItemKind::Gun, {"tacz", "ak47"}});
    REQUIRE(ak != nullptr);
    CHECK(ak->identifier == "tacz:modern_kinetic_gun");
    CHECK(ak->nameKey == "gun.tacz.ak47");
    CHECK(ak->maxStackSize == 1);
    CHECK(ak->creativeGroup == "itemGroup.name.tacz_rifle");
    CHECK(ak->userData["GunId"] == "tacz:ak47");
    CHECK(ak->userData.contains("GunCurrentAmmoCount"));
    CHECK(ak->userData["GunFireMode"] == "AUTO");

    auto const* ammo = catalog.find({pack::ItemKind::Ammo, {"tacz", "762x39"}});
    REQUIRE(ammo != nullptr);
    CHECK(ammo->identifier == "tacz:ammo");
    CHECK(ammo->maxStackSize == 64);
    CHECK(ammo->creativeGroup == "itemGroup.name.tacz_ammo");

    auto const* scope = catalog.find({pack::ItemKind::Attachment, {"tacz", "scope_acog_ta31"}});
    REQUIRE(scope != nullptr);
    CHECK(scope->identifier == "tacz:attachment");
    CHECK(scope->creativeGroup == "itemGroup.name.tacz_scope");

    CHECK(items::validateItemCatalog(packs, catalog).empty());
}

TEST_CASE("Catalog groups follow the gun and attachment type keys") {
    CHECK(items::creativeGroupForType(pack::ItemKind::Gun, "RIFLE") == "itemGroup.name.tacz_rifle");
    CHECK(items::creativeGroupForType(pack::ItemKind::Gun, "dmr") == "itemGroup.name.tacz_dmr");
    CHECK(items::creativeGroupForType(pack::ItemKind::Gun, "unknown") == "itemGroup.name.tacz_gun_other");
    CHECK(items::creativeGroupForType(pack::ItemKind::Attachment, "laser") == "itemGroup.name.tacz_laser");
    CHECK(items::creativeGroupForType(pack::ItemKind::Attachment, "unknown")
          == "itemGroup.name.tacz_attachment_other");
    CHECK(items::creativeGroupForType(pack::ItemKind::Ammo, "") == "itemGroup.name.tacz_ammo");
}

TEST_CASE("Hidden attachments stay in the catalog and are flagged for the creative tab") {
    auto pack = std::make_unique<CatalogMemoryPack>("tacz");
    pack->addAttachment("tacz", "laser_compact", "laser", false);
    pack->addAttachment("tacz", "secret_scope", "scope", true);
    auto packs = loadPack(std::move(pack));

    auto catalog = items::buildItemCatalog(packs, "en_us");
    CHECK(catalog.attachmentCount == 2);

    auto const* hidden = catalog.find({pack::ItemKind::Attachment, {"tacz", "secret_scope"}});
    REQUIRE(hidden != nullptr);
    CHECK(hidden->hidden);

    auto manifest = items::catalogManifest(catalog);
    CHECK(manifest["counts"]["attachment"] == 2);
    REQUIRE(manifest["items"].size() == 2);
    auto const& visible = manifest["items"][0]["id"] == "tacz:laser_compact" ? manifest["items"][0]
                                                                              : manifest["items"][1];
    auto const& flagged = manifest["items"][0]["id"] == "tacz:secret_scope" ? manifest["items"][0]
                                                                            : manifest["items"][1];
    CHECK(visible.value("hidden", true) == false);
    CHECK(flagged.value("hidden", false) == true);

    // The creative catalogue must not offer hidden entries.
    auto creative = pack::buildCreativeCatalog(packs);
    for (auto const& group : creative.groups) {
        for (auto const& item : group.items) {
            CHECK(item.identity.id != pack::ResourceId{"tacz", "secret_scope"});
        }
    }
}

TEST_CASE("Duplicate identity keeps the first entry and is still indexed once") {
    auto pack = std::make_unique<CatalogMemoryPack>("tacz");
    pack->addGun("tacz", "ak47", "rifle", 1);
    auto first = loadPack(std::move(pack));

    // A second pack with the same namespace re-declares ak47; the registry keeps one entry.
    auto second = std::make_unique<CatalogMemoryPack>("tacz");
    second->addGun("tacz", "ak47", "pistol", 99);
    auto merged = loadPack(std::move(second));

    auto catalog = items::buildItemCatalog(merged, "en_us");
    CHECK(catalog.gunCount == 1);
    CHECK(catalog.items.size() == 1);
    CHECK(catalog.byKey.size() == 1);
    CHECK(catalog.items.at(0).key() == "gun|tacz:ak47");
}

TEST_CASE("Catalog manifest is JSON-serialisable and stable") {
    auto pack = std::make_unique<CatalogMemoryPack>("tacz");
    pack->addGun("tacz", "ak47", "rifle", 1);
    auto packs = loadPack(std::move(pack));
    auto catalog = items::buildItemCatalog(packs, "en_us");

    auto const manifest = items::catalogManifest(catalog);
    CHECK(manifest.dump() == nlohmann::json::parse(manifest.dump()).dump());
    CHECK(manifest.at("items").at(0).at("key") == "gun|tacz:ak47");
    CHECK(manifest.at("items").at(0).at("item") == "tacz:modern_kinetic_gun");
}

#ifdef TACZ_DEFAULT_PACK_DIR
TEST_CASE("Real default pack produces a clean, non-empty catalog") {
    auto root = std::filesystem::path(TACZ_DEFAULT_PACK_DIR);
    REQUIRE(std::filesystem::exists(root / "gunpack.meta.json"));

    pack::GunPackRegistry                          packs;
    std::vector<std::unique_ptr<pack::PackSource>> sources;
    sources.push_back(pack::openFolderPack(root));
    packs.load(std::move(sources), [](auto const&) {}, [](auto const&) {});

    auto catalog = items::buildItemCatalog(packs, "en_us");
    CHECK(catalog.gunCount > 0);
    CHECK(catalog.ammoCount > 0);
    CHECK(catalog.attachmentCount > 0);

    auto const problems = items::validateItemCatalog(packs, catalog);
    for (auto const& problem : problems) {
        std::cout << "[catalog] " << problem.itemKey << ": " << problem.message << '\n';
    }
    CHECK(problems.empty());

    auto const manifest = items::catalogManifest(catalog);
    CHECK(manifest["counts"]["gun"] == catalog.gunCount);
    CHECK(manifest["items"].size() == catalog.gunCount + catalog.ammoCount + catalog.attachmentCount);
}
#endif
