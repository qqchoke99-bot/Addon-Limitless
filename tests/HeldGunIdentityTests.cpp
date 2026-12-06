#include <doctest/doctest.h>
#include "android/HeldGunIdentity.h"

using namespace tacz;
TEST_CASE("generated gun identifiers resolve only when unambiguous and consistent") {
    android::HeldGunIdentityIndex index({{"tacz", "ak47"}, {"one", "same"}, {"two", "same"}});
    nlohmann::json tag = nlohmann::json::object();
    CHECK(index.resolve("tacz:gun_ak47", tag) == pack::ResourceId{"tacz", "ak47"});
    CHECK_FALSE(index.resolve("tacz:gun_same", tag));
    CHECK_FALSE(index.resolve("minecraft:gun_ak47", tag));
    CHECK_FALSE(index.resolve("tacz:ammo_ak47", tag));
    CHECK_FALSE(index.resolve("tacz:gun_missing", tag));
    tag["GunId"] = "one:same";
    CHECK_FALSE(index.resolve("tacz:gun_ak47", tag));
    CHECK_FALSE(index.resolve("tacz:gun_same", tag));
    tag["GunId"] = "tacz:ak47";
    CHECK(index.resolve("tacz:gun_ak47", tag) == pack::ResourceId{"tacz", "ak47"});
    CHECK(index.resolve("tacz:modern_kinetic_gun", tag) == pack::ResourceId{"tacz", "ak47"});
    CHECK_FALSE(index.resolve("minecraft:stick", tag));
    tag["GunId"] = "unknown:ak47";
    CHECK_FALSE(index.resolve("tacz:modern_kinetic_gun", tag));
    tag["GunId"] = 1;
    CHECK_FALSE(index.resolve("tacz:gun_ak47", tag));
    CHECK_FALSE(index.resolve("tacz:gun_ak47", nlohmann::json::array()));
    CHECK_FALSE(index.resolve("tacz:modern_kinetic_gun", nlohmann::json::object()));
}

TEST_CASE("repeated entries with the same identity are not collisions") {
    android::HeldGunIdentityIndex index({{"tacz", "ak47"}, {"tacz", "ak47"}});
    CHECK(index.resolve("tacz:gun_ak47", nlohmann::json::object()) == pack::ResourceId{"tacz", "ak47"});
}

#ifdef TACZ_GUNPACK_DIR
#include <filesystem>
#include <fstream>
#include <memory>
#include "pack/GunPackLoader.h"
TEST_CASE("shipped generated gun definitions resolve to their pack identities") {
    pack::GunPackRegistry registry;
    std::vector<std::unique_ptr<pack::PackSource>> sources;
    sources.push_back(pack::openFolderPack(std::filesystem::path{TACZ_GUNPACK_DIR}));
    registry.load(std::move(sources), [](auto const&) {}, [](auto const&) {});
    std::vector<pack::ResourceId> ids;
    for (auto const& [id, entry] : registry.guns()) ids.push_back(id);
    REQUIRE(ids.size() == 70);
    android::HeldGunIdentityIndex index(ids);
    for (auto const& id : ids) {
        auto file = std::filesystem::path{TACZ_SOURCE_DIR} /
            "packs/behavior_packs/tacz_bp/items" / ("tacz_gun_" + id.path + ".json");
        REQUIRE(std::filesystem::exists(file));
        auto item = nlohmann::json::parse(std::ifstream(file));
        auto identifier = item.at("minecraft:item").at("description").at("identifier").get<std::string>();
        CHECK(index.resolve(identifier, nlohmann::json::object()) == id);
    }
}
#endif

TEST_CASE("raw-name candidates never silently resolve namespace collisions") {
    using namespace tacz;
    android::HeldGunIdentityIndex index(std::vector<pack::ResourceId>{{"tacz", "rpg7"}});
    auto full = android::identifyProbedGun(index, "tacz:gun_rpg7");
    REQUIRE(full); CHECK(full->id == pack::ResourceId{"tacz", "rpg7"});
    CHECK_FALSE(full->assumedNamespace);
    auto unqualified = android::identifyProbedGun(index, "gun_rpg7");
    REQUIRE(unqualified); CHECK(unqualified->assumedNamespace);
    CHECK(unqualified->id == full->id);
    CHECK_FALSE(android::identifyProbedGun(index, "other:gun_rpg7"));
    CHECK_FALSE(android::identifyProbedGun(index, "tacz:modern_kinetic_gun"));
    android::HeldGunIdentityIndex collision({{"tacz", "rpg7"}, {"other", "rpg7"}});
    CHECK_FALSE(android::identifyProbedGun(collision, "tacz:gun_rpg7"));
    CHECK_FALSE(android::identifyProbedGun(collision, "gun_rpg7"));
}
