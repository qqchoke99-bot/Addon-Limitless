// The settings the Android mod exposes in the launcher's Mod Menu.
//
// The launcher hands values back as strings, so every value is parsed. A malformed value
// must leave the config untouched: a typo in the menu can never zero a setting.

#include <doctest/doctest.h>

#include <string>

#include "android/SettingsValues.h"

using namespace tacz::android;

namespace {

namespace cfg = tacz::model::config;

cfg::ClientConfig sample() {
    cfg::ClientConfig config;
    config.holdToAim = true;
    config.autoReload = false;
    config.gunHudEnable = true;
    config.crosshairType = "dot_1";
    config.bulletHoleParticleLife = 400;
    config.enableLaserFadeOut = true;
    config.disableThirdPersonOffhandAndHotbarGunRender = false;
    config.gunLodRenderDistance = 0;
    return config;
}

} // namespace

TEST_CASE("every advertised key round-trips") {
    std::size_t count = 0;
    auto const* all = settings(count);
    REQUIRE(count >= 8);

    for (std::size_t i = 0; i < count; ++i) {
        auto const& entry = all[i];
        auto config = sample();
        CHECK_MESSAGE(!settingValue(config, entry.key).empty(), entry.key);
        // Writing the value read back must be a no-op, not a rejection.
        auto const before = settingValue(config, entry.key);
        CHECK_MESSAGE(applySettingValue(config, entry.key, before), entry.key);
        CHECK_MESSAGE(settingValue(config, entry.key) == before, entry.key);
    }
}

TEST_CASE("booleans accept the usual spellings") {
    auto config = sample();
    for (auto const value : { "true", "1", "on" }) {
        config.autoReload = false;
        CHECK(applySettingValue(config, "auto_reload", value));
        CHECK(config.autoReload);
    }
    for (auto const value : { "false", "0", "off" }) {
        config.autoReload = true;
        CHECK(applySettingValue(config, "auto_reload", value));
        CHECK_FALSE(config.autoReload);
    }
}

TEST_CASE("a malformed boolean is refused and changes nothing") {
    auto config = sample();
    CHECK_FALSE(applySettingValue(config, "hold_to_aim", "yes"));
    CHECK_FALSE(applySettingValue(config, "hold_to_aim", ""));
    CHECK_FALSE(applySettingValue(config, "hold_to_aim", "2"));
    CHECK(config == sample());
}

TEST_CASE("numbers parse, and garbage is refused") {
    auto config = sample();
    CHECK(applySettingValue(config, "bullet_hole_life", "750"));
    CHECK(config.bulletHoleParticleLife == 750);
    CHECK(applySettingValue(config, "render_distance", "128"));
    CHECK(config.gunLodRenderDistance == 128);

    auto const before = config;
    CHECK_FALSE(applySettingValue(config, "bullet_hole_life", "12abc"));
    CHECK_FALSE(applySettingValue(config, "bullet_hole_life", "-1"));
    CHECK_FALSE(applySettingValue(config, "render_distance", "999999"));
    CHECK(config == before);
}

TEST_CASE("unknown keys are refused") {
    auto config = sample();
    CHECK_FALSE(applySettingValue(config, "nope", "1"));
    CHECK(settingValue(config, "nope").empty());
    CHECK(config == sample());
}

TEST_CASE("the crosshair cannot be set to nothing") {
    auto config = sample();
    CHECK_FALSE(applySettingValue(config, "crosshair_type", ""));
    CHECK(config.crosshairType == "dot_1");
    CHECK(applySettingValue(config, "crosshair_type", "cross_2"));
    CHECK(config.crosshairType == "cross_2");
}

TEST_CASE("keys are unique and their defaults are accepted") {
    std::size_t count = 0;
    auto const* all = settings(count);
    for (std::size_t i = 0; i < count; ++i) {
        for (std::size_t j = i + 1; j < count; ++j) {
            CHECK(std::string(all[i].key) != std::string(all[j].key));
        }
        // A default the parser refuses would make the menu show a value it cannot save.
        auto config = sample();
        CHECK_MESSAGE(applySettingValue(config, all[i].key, all[i].defaultValue), all[i].key);
    }
}
