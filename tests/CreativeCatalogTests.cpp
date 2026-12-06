#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "pack/CreativeCatalog.h"
#include "pack/GunPackLoader.h"
#include "server/CreativeCatalog.h"

using namespace tacz;

namespace {

class CreativeMemoryPack final : public pack::PackSource {
public:
    explicit CreativeMemoryPack(std::string packNamespace, std::string packLabel = "synthetic-creative")
        : mLabel(std::move(packLabel)) {
        mFiles["gunpack.meta.json"] = nlohmann::json{{"namespace", packNamespace}}.dump();
    }

    void addGun(
        std::string const& ns,
        std::string const& id,
        std::string const& type,
        int                sort,
        int                ammoAmount = 30,
        std::string const& bolt       = "closed_bolt",
        std::string const& fireMode   = "auto",
        bool               withHeat   = false
    ) {
        nlohmann::json index{
            {"name", "gun." + ns + "." + id},
            {"data", ns + ":" + id + "_data"},
            {"type", type},
            {"sort", sort},
        };
        nlohmann::json data{
            {"ammo", "tacz:762x39"},
            {"ammo_amount", ammoAmount},
            {"bolt", bolt},
            {"rpm", 600},
            {"fire_mode", nlohmann::json::array({fireMode})},
        };
        if (withHeat) {
            data["heat"] = nlohmann::json{{"max", 100.0}, {"per_shot", 5.0}};
        }
        mFiles["data/" + ns + "/index/guns/" + id + ".json"]      = index.dump();
        mFiles["data/" + ns + "/data/guns/" + id + "_data.json"]  = data.dump();
    }

    void addAttachment(
        std::string const& ns,
        std::string const& id,
        std::string const& type,
        int                sort,
        bool               hidden = false
    ) {
        nlohmann::json index{
            {"name", "attachment." + ns + "." + id},
            {"data", ns + ":" + id + "_data"},
            {"type", type},
            {"sort", sort},
            {"hidden", hidden},
        };
        mFiles["data/" + ns + "/index/attachments/" + id + ".json"]     = index.dump();
        mFiles["data/" + ns + "/data/attachments/" + id + "_data.json"] = "{}";
    }

    void addAmmo(std::string const& ns, std::string const& id, int sort, int stackSize = 60) {
        nlohmann::json index{
            {"name", "ammo." + ns + "." + id},
            {"stack_size", stackSize},
            {"sort", sort},
        };
        mFiles["data/" + ns + "/index/ammo/" + id + ".json"] = index.dump();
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

pack::GunPackRegistry loadSinglePack(std::unique_ptr<CreativeMemoryPack> source) {
    pack::GunPackRegistry                    packs;
    std::vector<std::unique_ptr<pack::PackSource>> sources;
    sources.push_back(std::move(source));
    packs.load(std::move(sources), [](auto const&) {}, [](auto const&) {});
    return packs;
}

std::map<std::string, std::string> parseLangFile(std::filesystem::path const& path) {
    std::ifstream                      input(path);
    std::map<std::string, std::string> entries;
    std::string                        line;
    while (std::getline(input, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        auto eq = line.find('=');
        if (eq != std::string::npos) {
            entries.emplace(line.substr(0, eq), line.substr(eq + 1));
        }
    }
    return entries;
}

} // namespace

TEST_CASE("CreativeCatalog omits all groups when gun pack registry is empty") {
    pack::GunPackRegistry packs;
    auto const            catalog = pack::buildCreativeCatalog(packs);
    CHECK(catalog.groups.empty());
    CHECK(catalog.gunCount == 0);
    CHECK(catalog.attachmentCount == 0);
    CHECK(catalog.ammoCount == 0);
}

TEST_CASE("CreativeCatalog builds all 15 Java-parity groups in canonical order with preferred icons") {
    auto source = std::make_unique<CreativeMemoryPack>("tacz");

    // Add an earlier-sorted filler AND the preferred icon item for every one of the 15 groups
    // to verify preferred icon beats items.front().
    source->addGun("tacz", "aaa_pistol", "pistol", 0);
    source->addGun("tacz", "glock_17", "pistol", 10);
    source->addGun("tacz", "aaa_sniper", "sniper", 0);
    source->addGun("tacz", "ai_awp", "sniper", 10);
    source->addGun("tacz", "aaa_dmr", "dmr", 0);
    source->addGun("tacz", "mk14", "dmr", 10);
    source->addGun("tacz", "aaa_rifle", "rifle", 0);
    source->addGun("tacz", "ak47", "rifle", 10);
    source->addGun("tacz", "aaa_shotgun", "shotgun", 0);
    source->addGun("tacz", "db_short", "shotgun", 10);
    source->addGun("tacz", "aaa_smg", "smg", 0);
    source->addGun("tacz", "hk_mp5a5", "smg", 10);
    source->addGun("tacz", "aaa_rpg", "rpg", 0);
    source->addGun("tacz", "rpg7", "rpg", 10);
    source->addGun("tacz", "aaa_mg", "mg", 0);
    source->addGun("tacz", "m249", "mg", 10);

    source->addAttachment("tacz", "aaa_scope", "scope", 0);
    source->addAttachment("tacz", "scope_acog_ta31", "scope", 10);
    source->addAttachment("tacz", "aaa_muzzle", "muzzle", 0);
    source->addAttachment("tacz", "muzzle_compensator_trident", "muzzle", 10);
    source->addAttachment("tacz", "aaa_stock", "stock", 0);
    source->addAttachment("tacz", "stock_militech_b5", "stock", 10);
    source->addAttachment("tacz", "aaa_grip", "grip", 0);
    source->addAttachment("tacz", "grip_magpul_afg_2", "grip", 10);
    source->addAttachment("tacz", "aaa_mag", "extended_mag", 0);
    source->addAttachment("tacz", "extended_mag_3", "extended_mag", 10);
    source->addAttachment("tacz", "aaa_laser", "laser", 0);
    source->addAttachment("tacz", "laser_compact", "laser", 10);

    source->addAmmo("tacz", "aaa_ammo", 0);
    source->addAmmo("tacz", "762x39", 10);

    auto const packs   = loadSinglePack(std::move(source));
    auto const catalog = pack::buildCreativeCatalog(packs);

    REQUIRE(catalog.groups.size() == 15);
    CHECK(catalog.gunCount == 16);
    CHECK(catalog.attachmentCount == 12);
    CHECK(catalog.ammoCount == 2);

    std::vector<std::pair<std::string, std::string>> const expected{
        {"itemGroup.name.tacz_pistol",       "tacz:glock_17"},
        {"itemGroup.name.tacz_sniper",       "tacz:ai_awp"},
        {"itemGroup.name.tacz_dmr",          "tacz:mk14"},
        {"itemGroup.name.tacz_rifle",        "tacz:ak47"},
        {"itemGroup.name.tacz_shotgun",      "tacz:db_short"},
        {"itemGroup.name.tacz_smg",          "tacz:hk_mp5a5"},
        {"itemGroup.name.tacz_rpg",          "tacz:rpg7"},
        {"itemGroup.name.tacz_mg",           "tacz:m249"},
        {"itemGroup.name.tacz_scope",        "tacz:scope_acog_ta31"},
        {"itemGroup.name.tacz_muzzle",       "tacz:muzzle_compensator_trident"},
        {"itemGroup.name.tacz_stock",        "tacz:stock_militech_b5"},
        {"itemGroup.name.tacz_grip",         "tacz:grip_magpul_afg_2"},
        {"itemGroup.name.tacz_extended_mag", "tacz:extended_mag_3"},
        {"itemGroup.name.tacz_laser",        "tacz:laser_compact"},
        {"itemGroup.name.tacz_ammo",         "tacz:762x39"},
    };

    for (size_t i = 0; i < expected.size(); ++i) {
        CHECK(catalog.groups[i].name == expected[i].first);
        CHECK(catalog.groups[i].icon.identity.id.toString() == expected[i].second);
        REQUIRE(catalog.groups[i].items.size() == 2);
        CHECK(catalog.groups[i].items.front().identity.id.path.starts_with("aaa_"));
    }
}

TEST_CASE("CreativeCatalog sorts by ContentPackOrder (tacz first, then namespace, sort, path)") {
    auto source = std::make_unique<CreativeMemoryPack>("tacz");

    source->addGun("zebra", "z_gun", "rifle", 1);
    source->addGun("alpha", "b_gun", "rifle", 5);
    source->addGun("alpha", "a_gun", "rifle", 5);
    source->addGun("alpha", "early_gun", "rifle", 2);
    source->addGun("tacz", "late_tacz", "rifle", 50);
    source->addGun("tacz", "tie_b", "rifle", 10);
    source->addGun("tacz", "tie_a", "rifle", 10);

    source->addAmmo("beta", "b_round", 1);
    source->addAmmo("alpha", "a_round", 1);
    source->addAmmo("tacz", "t_high", 20);
    source->addAmmo("tacz", "t_low", 5);

    auto const packs   = loadSinglePack(std::move(source));
    auto const catalog = pack::buildCreativeCatalog(packs);

    REQUIRE(catalog.groups.size() == 2);

    auto const& rifles = catalog.groups[0];
    CHECK(rifles.name == "itemGroup.name.tacz_rifle");
    // Preferred icon tacz:ak47 is absent -> falls back to first sorted item.
    CHECK(rifles.icon.identity.id.toString() == "tacz:tie_a");

    std::vector<std::string> rifleIds;
    for (auto const& item : rifles.items) rifleIds.push_back(item.identity.id.toString());
    CHECK(
        rifleIds
        == std::vector<std::string>{
            "tacz:tie_a",
            "tacz:tie_b",
            "tacz:late_tacz",
            "alpha:early_gun",
            "alpha:a_gun",
            "alpha:b_gun",
            "zebra:z_gun",
        }
    );

    auto const& ammo = catalog.groups[1];
    CHECK(ammo.name == "itemGroup.name.tacz_ammo");
    CHECK(ammo.icon.identity.id.toString() == "tacz:t_low");

    std::vector<std::string> ammoIds;
    for (auto const& item : ammo.items) ammoIds.push_back(item.identity.id.toString());
    CHECK(
        ammoIds
        == std::vector<std::string>{
            "tacz:t_low",
            "tacz:t_high",
            "alpha:a_round",
            "beta:b_round",
        }
    );
}

TEST_CASE("CreativeCatalog skips hidden attachments and preserves unknown types in fallback groups") {
    auto source = std::make_unique<CreativeMemoryPack>("custom");

    // Case-insensitive known gun type + custom/unknown gun type.
    source->addGun("custom", "upper_pistol", "PISTOL", 1);
    source->addGun("custom", "rail_b", "railgun", 2);
    source->addGun("custom", "rail_a", "railgun", 1);

    // Visible and hidden attachments across known and fallback ("NONE") types.
    source->addAttachment("custom", "hidden_only_grip", "grip", 1, true);
    source->addAttachment("custom", "hidden_scope", "scope", 1, true);
    source->addAttachment("custom", "visible_scope", "scope", 5, false);
    source->addAttachment("custom", "hidden_none", "NONE", 1, true);
    source->addAttachment("custom", "visible_none", "NONE", 3, false);

    auto const packs   = loadSinglePack(std::move(source));
    auto const catalog = pack::buildCreativeCatalog(packs);

    // Expected groups: pistol, gun_other, scope, attachment_other (grip omitted because only hidden).
    REQUIRE(catalog.groups.size() == 4);
    CHECK(catalog.gunCount == 3);
    CHECK(catalog.attachmentCount == 2);
    CHECK(catalog.ammoCount == 0);

    CHECK(catalog.groups[0].name == "itemGroup.name.tacz_pistol");
    CHECK(catalog.groups[0].icon.identity.id.toString() == "custom:upper_pistol");

    CHECK(catalog.groups[1].name == "itemGroup.name.tacz_gun_other");
    CHECK(catalog.groups[1].icon.identity.id.toString() == "custom:rail_a");
    REQUIRE(catalog.groups[1].items.size() == 2);
    CHECK(catalog.groups[1].items[0].identity.id.toString() == "custom:rail_a");
    CHECK(catalog.groups[1].items[1].identity.id.toString() == "custom:rail_b");

    CHECK(catalog.groups[2].name == "itemGroup.name.tacz_scope");
    REQUIRE(catalog.groups[2].items.size() == 1);
    CHECK(catalog.groups[2].items[0].identity.id.toString() == "custom:visible_scope");
    CHECK(catalog.groups[2].icon.identity.id.toString() == "custom:visible_scope");

    CHECK(catalog.groups[3].name == "itemGroup.name.tacz_attachment_other");
    REQUIRE(catalog.groups[3].items.size() == 1);
    CHECK(catalog.groups[3].items[0].identity.id.toString() == "custom:visible_none");
    CHECK(catalog.groups[3].icon.identity.id.toString() == "custom:visible_none");
}

TEST_CASE("CreativeCatalog emits full initial NBT matching pack::itemUserData") {
    auto source = std::make_unique<CreativeMemoryPack>("tacz");
    source->addGun("tacz", "cold_gun", "pistol", 1, 15, "closed_bolt", "semi", false);
    source->addGun("tacz", "heat_gun", "mg", 1, 100, "open_bolt", "auto", true);
    source->addAttachment("tacz", "opt_1", "scope", 1);
    source->addAmmo("tacz", "9mm", 1);

    auto const packs   = loadSinglePack(std::move(source));
    auto const catalog = pack::buildCreativeCatalog(packs);

    REQUIRE(catalog.groups.size() == 4);

    auto const& coldTag = catalog.groups[0].items[0].userData;
    CHECK(coldTag["GunId"] == "tacz:cold_gun");
    CHECK(coldTag["GunFireMode"] == "SEMI");
    CHECK(coldTag["GunCurrentAmmoCount"] == 15);
    CHECK(coldTag["HasBulletInBarrel"] == true);
    CHECK_FALSE(coldTag.contains("HeatAmount"));
    CHECK(catalog.groups[0].icon.userData == coldTag);

    auto const& heatTag = catalog.groups[1].items[0].userData;
    CHECK(heatTag["GunId"] == "tacz:heat_gun");
    CHECK(heatTag["GunFireMode"] == "AUTO");
    CHECK(heatTag["GunCurrentAmmoCount"] == 100);
    CHECK(heatTag["HasBulletInBarrel"] == true);
    REQUIRE(heatTag.contains("HeatAmount"));
    CHECK(heatTag["HeatAmount"].is_number_float());
    CHECK(heatTag["HeatAmount"].get<float>() == doctest::Approx(0.f));

    auto const& attachTag = catalog.groups[2].items[0].userData;
    CHECK(attachTag.size() == 1);
    CHECK(attachTag["AttachmentId"] == "tacz:opt_1");

    auto const& ammoTag = catalog.groups[3].items[0].userData;
    CHECK(ammoTag.size() == 1);
    CHECK(ammoTag["AmmoId"] == "tacz:9mm");
}

TEST_CASE("CreativeCatalog matches real default gunpack groups, hidden filtering, icons, and NBT") {
    pack::GunPackRegistry                        packs;
    std::vector<std::unique_ptr<pack::PackSource>> sources;
    sources.push_back(pack::openFolderPack(std::filesystem::path(TACZ_DEFAULT_PACK_DIR)));
    packs.load(std::move(sources), [](auto const&) {}, [](auto const&) {});

    auto const catalog = pack::buildCreativeCatalog(packs);

    size_t visibleAttachments = 0;
    std::set<std::string> hiddenAttachmentIds;
    for (auto const& [id, entry] : packs.attachments()) {
        if (entry.index.hidden) hiddenAttachmentIds.insert(id.toString());
        else ++visibleAttachments;
    }

    CHECK(catalog.gunCount == packs.guns().size());
    CHECK(catalog.attachmentCount == visibleAttachments);
    CHECK(catalog.ammoCount == packs.ammos().size());
    CHECK(catalog.workbenchCount == packs.blocks().size());
    REQUIRE(hiddenAttachmentIds.size() > 0);

    std::map<std::string, pack::CreativeCatalogGroup const*> byName;
    for (auto const& group : catalog.groups) {
        CHECK_FALSE(group.items.empty());
        byName.emplace(group.name, &group);
        for (auto const& item : group.items) {
            if (group.isWorkbenchGroup) {
                REQUIRE(item.userData.contains("BlockId"));
                CHECK(item.userData.at("BlockId").get<std::string>() == item.identity.id.toString());
                continue;
            }
            if (item.identity.kind == pack::ItemKind::Attachment) {
                CHECK_FALSE(hiddenAttachmentIds.contains(item.identity.id.toString()));
            }
            auto parsedIdentity = pack::itemIdentity(item.userData);
            REQUIRE(parsedIdentity.has_value());
            CHECK(*parsedIdentity == item.identity);
        }
    }

    CHECK_FALSE(byName.contains("itemGroup.name.tacz_gun_other"));
    CHECK_FALSE(byName.contains("itemGroup.name.tacz_attachment_other"));

    REQUIRE(byName.contains("itemGroup.name.tacz_pistol"));
    CHECK(byName["itemGroup.name.tacz_pistol"]->icon.identity.id.toString() == "tacz:glock_17");
    REQUIRE(byName.contains("itemGroup.name.tacz_sniper"));
    CHECK(byName["itemGroup.name.tacz_sniper"]->icon.identity.id.toString() == "tacz:ai_awp");
    REQUIRE(byName.contains("itemGroup.name.tacz_rifle"));
    CHECK(byName["itemGroup.name.tacz_rifle"]->icon.identity.id.toString() == "tacz:ak47");
    REQUIRE(byName.contains("itemGroup.name.tacz_shotgun"));
    CHECK(byName["itemGroup.name.tacz_shotgun"]->icon.identity.id.toString() == "tacz:db_short");
    REQUIRE(byName.contains("itemGroup.name.tacz_smg"));
    CHECK(byName["itemGroup.name.tacz_smg"]->icon.identity.id.toString() == "tacz:hk_mp5a5");
    REQUIRE(byName.contains("itemGroup.name.tacz_rpg"));
    CHECK(byName["itemGroup.name.tacz_rpg"]->icon.identity.id.toString() == "tacz:rpg7");
    REQUIRE(byName.contains("itemGroup.name.tacz_mg"));
    CHECK(byName["itemGroup.name.tacz_mg"]->icon.identity.id.toString() == "tacz:m249");
    REQUIRE(byName.contains("itemGroup.name.tacz_scope"));
    CHECK(byName["itemGroup.name.tacz_scope"]->icon.identity.id.toString() == "tacz:scope_acog_ta31");
    REQUIRE(byName.contains("itemGroup.name.tacz_muzzle"));
    CHECK(byName["itemGroup.name.tacz_muzzle"]->icon.identity.id.toString() == "tacz:muzzle_compensator_trident");
    REQUIRE(byName.contains("itemGroup.name.tacz_stock"));
    CHECK(byName["itemGroup.name.tacz_stock"]->icon.identity.id.toString() == "tacz:stock_militech_b5");
    REQUIRE(byName.contains("itemGroup.name.tacz_grip"));
    CHECK(byName["itemGroup.name.tacz_grip"]->icon.identity.id.toString() == "tacz:grip_magpul_afg_2");
    REQUIRE(byName.contains("itemGroup.name.tacz_extended_mag"));
    CHECK(byName["itemGroup.name.tacz_extended_mag"]->icon.identity.id.toString() == "tacz:extended_mag_3");
    REQUIRE(byName.contains("itemGroup.name.tacz_laser"));
    CHECK(byName["itemGroup.name.tacz_laser"]->icon.identity.id.toString() == "tacz:laser_compact");
    REQUIRE(byName.contains("itemGroup.name.tacz_ammo"));
    CHECK(byName["itemGroup.name.tacz_ammo"]->icon.identity.id.toString() == "tacz:762x39");

    // Verify AKM (tacz:ak47) initial NBT matches pack::itemUserData.
    auto const* ak = packs.gun(*pack::ResourceId::parse("tacz:ak47"));
    REQUIRE(ak != nullptr);
    CHECK(byName["itemGroup.name.tacz_rifle"]->icon.userData == pack::itemUserData({pack::ItemKind::Gun, ak->id}, &ak->data));
}

TEST_CASE("Resource pack language files cover every CreativeCatalog group identifier") {
    std::filesystem::path const textsDir = std::filesystem::path(TACZ_PROJECT_DIR) / "packs/resource_packs/tacz_rp/texts";
    auto const en = parseLangFile(textsDir / "en_US.lang");
    auto const zh = parseLangFile(textsDir / "zh_CN.lang");

    REQUIRE(en.contains("item.tacz:attachment.name"));
    CHECK(en.at("item.tacz:attachment.name").find("not implemented") == std::string::npos);
    REQUIRE(zh.contains("item.tacz:attachment.name"));
    CHECK(zh.at("item.tacz:attachment.name").find("尚未实现") == std::string::npos);

    std::vector<std::string_view> keys;
    for (auto const& spec : pack::CreativeGunGroups) keys.push_back(spec.groupName);
    keys.push_back(pack::CreativeGunFallbackGroup.groupName);
    for (auto const& spec : pack::CreativeAttachmentGroups) keys.push_back(spec.groupName);
    keys.push_back(pack::CreativeAttachmentFallbackGroup.groupName);
    keys.push_back(pack::CreativeAmmoGroup.groupName);

    for (auto key : keys) {
        std::string const k(key);
        INFO("Checking localization key: " << k);
        REQUIRE(en.contains(k));
        CHECK_FALSE(en.at(k).empty());
        REQUIRE(zh.contains(k));
        CHECK_FALSE(zh.at(k).empty());
    }
}

TEST_CASE("Creative pruning helpers identify tacz_* groups and resolve alive pack identities") {
    CHECK(tacz::server::creative::isTaczCreativeGroupName("itemGroup.name.tacz_rifle"));
    CHECK(tacz::server::creative::isTaczCreativeGroupName("itemGroup.name.tacz_ammo"));
    CHECK(tacz::server::creative::isTaczCreativeGroupName("itemGroup.name.tacz_attachment_other"));
    CHECK_FALSE(tacz::server::creative::isTaczCreativeGroupName("itemGroup.name.sword"));
    CHECK_FALSE(tacz::server::creative::isTaczCreativeGroupName("tacz_rifle"));
    CHECK_FALSE(tacz::server::creative::isTaczCreativeGroupName(""));

    auto source = std::make_unique<CreativeMemoryPack>("tacz");
    source->addGun("tacz", "ak47", "rifle", 10);
    source->addAttachment("tacz", "scope_1", "scope", 10, false);
    source->addAttachment("tacz", "hidden_scope", "scope", 20, true);
    source->addAmmo("tacz", "762x39", 10);
    auto const packs = loadSinglePack(std::move(source));

    auto const akId     = pack::ItemIdentity{pack::ItemKind::Gun, *pack::ResourceId::parse("tacz:ak47")};
    auto const deadGun  = pack::ItemIdentity{pack::ItemKind::Gun, *pack::ResourceId::parse("tacz:m4a1")};
    auto const visAtt   = pack::ItemIdentity{pack::ItemKind::Attachment, *pack::ResourceId::parse("tacz:scope_1")};
    auto const hidAtt   = pack::ItemIdentity{pack::ItemKind::Attachment, *pack::ResourceId::parse("tacz:hidden_scope")};
    auto const deadAtt  = pack::ItemIdentity{pack::ItemKind::Attachment, *pack::ResourceId::parse("tacz:missing")};
    auto const ammoId   = pack::ItemIdentity{pack::ItemKind::Ammo, *pack::ResourceId::parse("tacz:762x39")};
    auto const deadAmmo = pack::ItemIdentity{pack::ItemKind::Ammo, *pack::ResourceId::parse("tacz:9mm")};

    CHECK(tacz::server::creative::isCreativeIdentityAlive(packs, akId));
    CHECK_FALSE(tacz::server::creative::isCreativeIdentityAlive(packs, deadGun));
    CHECK(tacz::server::creative::isCreativeIdentityAlive(packs, visAtt));
    CHECK_FALSE(tacz::server::creative::isCreativeIdentityAlive(packs, hidAtt));
    CHECK_FALSE(tacz::server::creative::isCreativeIdentityAlive(packs, deadAtt));
    CHECK(tacz::server::creative::isCreativeIdentityAlive(packs, ammoId));
    CHECK_FALSE(tacz::server::creative::isCreativeIdentityAlive(packs, deadAmmo));
    CHECK_FALSE(tacz::server::creative::isCreativeIdentityAlive(packs, std::nullopt));
}

TEST_CASE("Creative group prune plan filters items, refreshes stale icon, and marks empty groups") {
    std::vector<uint32_t> const groupIndexes{10, 11, 12, 13};

    SUBCASE("Partial prune with surviving icon keeps original icon") {
        auto const plan = tacz::server::creative::planCreativeGroupPrune(
            groupIndexes,
            [](uint32_t idx) { return idx == 11 || idx == 13; },
            true
        );
        CHECK(plan.keptItemIndexes == std::vector<uint32_t>{11, 13});
        CHECK(plan.removedItemIndexes == std::vector<uint32_t>{10, 12});
        CHECK_FALSE(plan.replacementIconItemIndex.has_value());
        CHECK_FALSE(plan.shouldRemoveGroup);
    }

    SUBCASE("Partial prune with removed icon picks first surviving item as replacement icon") {
        auto const plan = tacz::server::creative::planCreativeGroupPrune(
            groupIndexes,
            [](uint32_t idx) { return idx == 12 || idx == 13; },
            false
        );
        CHECK(plan.keptItemIndexes == std::vector<uint32_t>{12, 13});
        CHECK(plan.removedItemIndexes == std::vector<uint32_t>{10, 11});
        REQUIRE(plan.replacementIconItemIndex.has_value());
        CHECK(*plan.replacementIconItemIndex == 12);
        CHECK_FALSE(plan.shouldRemoveGroup);
    }

    SUBCASE("Full prune marks group for removal without icon replacement") {
        auto const plan = tacz::server::creative::planCreativeGroupPrune(
            groupIndexes,
            [](uint32_t) { return false; },
            false
        );
        CHECK(plan.keptItemIndexes.empty());
        CHECK(plan.removedItemIndexes == groupIndexes);
        CHECK_FALSE(plan.replacementIconItemIndex.has_value());
        CHECK(plan.shouldRemoveGroup);
    }

    SUBCASE("No-op prune preserves all items and leaves icon untouched") {
        auto const plan = tacz::server::creative::planCreativeGroupPrune(
            groupIndexes,
            [](uint32_t) { return true; },
            true
        );
        CHECK(plan.keptItemIndexes == groupIndexes);
        CHECK(plan.removedItemIndexes.empty());
        CHECK_FALSE(plan.replacementIconItemIndex.has_value());
        CHECK_FALSE(plan.shouldRemoveGroup);
    }
}
