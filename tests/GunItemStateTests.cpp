#include <doctest/doctest.h>
#include <limits>
#include "android/GunItemState.h"
#include "pack/PackItems.h"

using namespace tacz;

TEST_CASE("TaCZ item fields map to runtime state without copying unrelated tags") {
    nlohmann::json tag = {{"GunId", "tacz:ak47"}, {"GunCurrentAmmoCount", 7},
        {"HasBulletInBarrel", 1}, {"GunFireMode", "BURST"},
        {"HeatAmount", 2.5}, {"OverHeated", 0}, {"AttachmentSCOPE", {{"tag", {{"x", 2}}}}}};
    auto state = android::runtimeStateFromGunTag(tag);
    REQUIRE(state);
    CHECK((*state)["magazine"] == 7);
    CHECK((*state)["chambered"] == true);
    CHECK((*state)["fire_mode"] == static_cast<int>(pack::FireMode::Burst));
    CHECK((*state)["heat"] == doctest::Approx(2.5));
    CHECK((*state)["heat_locked"] == false);
    CHECK_FALSE(state->contains("AttachmentSCOPE"));
    auto patch = android::gunTagPatchFromRuntimeState(*state, true);
    REQUIRE(patch);
    CHECK((*patch)["GunCurrentAmmoCount"] == 7);
    CHECK((*patch)["HasBulletInBarrel"] == true);
    CHECK((*patch)["GunFireMode"] == "BURST");
    CHECK_FALSE(patch->contains("AttachmentSCOPE"));
    tag.update(*patch);
    CHECK(tag["AttachmentSCOPE"]["tag"]["x"] == 2);
}

TEST_CASE("creative gun tag decodes and heat fields are omitted for non-heat guns") {
    pack::GunData data;
    data.ammoAmount = 15;
    data.fireModes = {pack::FireMode::Semi};
    auto tag = pack::itemUserData({pack::ItemKind::Gun, {"tacz", "test"}}, &data);
    auto state = android::runtimeStateFromGunTag(tag);
    REQUIRE(state);
    auto patch = android::gunTagPatchFromRuntimeState(*state, false);
    REQUIRE(patch);
    CHECK((*patch)["GunCurrentAmmoCount"] == 15);
    CHECK((*patch)["GunFireMode"] == "SEMI");
    CHECK_FALSE(patch->contains("HeatAmount"));
    CHECK_FALSE(patch->contains("OverHeated"));
}

TEST_CASE("invalid or incomplete state never produces a native patch") {
    using android::runtimeStateFromGunTag;
    CHECK_FALSE(runtimeStateFromGunTag(nlohmann::json::array()));
    CHECK_FALSE(runtimeStateFromGunTag({{"GunFireMode", "OTHER"}}));
    CHECK_FALSE(runtimeStateFromGunTag({{"GunCurrentAmmoCount", -1}}));
    CHECK_FALSE(runtimeStateFromGunTag({{"GunCurrentAmmoCount", std::numeric_limits<std::uint64_t>::max()}}));
    CHECK_FALSE(runtimeStateFromGunTag({{"HasBulletInBarrel", 256}}));
    CHECK_FALSE(runtimeStateFromGunTag({{"HeatAmount", -1}}));
    CHECK_FALSE(android::gunTagPatchFromRuntimeState(nlohmann::json::object(), false));
    nlohmann::json state = {{"magazine", 1}, {"chambered", true}, {"fire_mode", 99}};
    CHECK_FALSE(android::gunTagPatchFromRuntimeState(state, false));
    state["fire_mode"] = static_cast<int>(pack::FireMode::Auto);
    CHECK_FALSE(android::gunTagPatchFromRuntimeState(state, true));
}

#include "gun/GunRuntime.h"
TEST_CASE("runtime can restore decoded item state and produce a typed-writer patch") {
    pack::GunData data;
    data.ammoAmount = 20;
    data.fireModes = {pack::FireMode::Auto, pack::FireMode::Semi};
    auto tag = pack::itemUserData({pack::ItemKind::Gun, {"tacz", "test"}}, &data);
    tag["GunCurrentAmmoCount"] = 4;
    tag["HasBulletInBarrel"] = 0;
    tag["GunFireMode"] = "SEMI";
    tag["AttachmentSCOPE"] = {{"id", "example"}};
    gun::GunRuntime runtime(data, gun::identityFor({"tacz", "test"}));
    auto state = android::runtimeStateFromGunTag(tag);
    REQUIRE(state);
    REQUIRE(runtime.restoreState(*state));
    CHECK(runtime.ammo().magazine == 4);
    CHECK_FALSE(runtime.ammo().barrel);
    CHECK(runtime.fireMode() == pack::FireMode::Semi);
    auto patch = android::gunTagPatchFromRuntimeState(runtime.saveState(), false);
    REQUIRE(patch);
    tag.update(*patch);
    CHECK(tag["GunCurrentAmmoCount"] == 4);
    CHECK(tag["GunFireMode"] == "SEMI");
    CHECK(tag["AttachmentSCOPE"]["id"] == "example");
}
