// Host-only tests of TaCZ's registration logic against a simulated preloader.
// They do not validate a real launcher, device, or native Minecraft ABI.
#include <doctest/doctest.h>
#include <algorithm>
#include <array>
#include <pl/ModMenu.hpp>
#include "android/GunButtons.h"
#include "android/GunTick.h"
#include "android/ModSettings.h"
#include "android/SessionInput.h"

namespace {
pl::log::Logger& logger() { return pl::log::Logger::getOrCreate("menu-test"); }
void cleanup() {
    tacz::android::liveInput().setEnabled(false);
    tacz::android::unregisterGunButtons();
    tacz::android::unregisterModMenu();
}
}

TEST_CASE("menu follows the actual lifecycle owner and retries failed registration") {
    using namespace tacz::android;
    namespace mock = pl::modmenu::test;
    cleanup();
    mock::reset("TaCZ Bedrock Android");
    mock::refuseModule(true);
    CHECK_FALSE(registerModMenu(logger()));
    CHECK(mock::module("tacz") == nullptr);
    mock::refuseModule(false);
    REQUIRE(registerModMenu(logger()));
    auto const* module = mock::module("tacz");
    REQUIRE(module != nullptr);
    CHECK(module->modId == "TaCZ Bedrock Android");
    CHECK(module->displayName == "TaCZ");
    auto probe = std::find_if(module->configs.begin(), module->configs.end(),
        [](auto const& entry) { return entry.key == "experimental_held_item_probe"; });
    REQUIRE(probe != module->configs.end());
    CHECK(probe->defaultValue == "false");
    CHECK(probe->type == pl::modmenu::ConfigType::Toggle);
    CHECK(mock::moduleAttempts() == 2);
    CHECK(registerModMenu(logger()));
    CHECK(mock::moduleAttempts() == 2);
    module->onConfigChanged("tacz", "experimental_held_item_probe", "true");
    CHECK(heldItemProbeEnabled());
    cleanup();
    CHECK_FALSE(heldItemProbeEnabled());
    CHECK(mock::module("tacz") == nullptr);
    REQUIRE(registerModMenu(logger()));
    CHECK(mock::moduleAttempts() == 3);
    cleanup();
}

TEST_CASE("HUD buttons retry independently and are removed before module teardown") {
    using namespace tacz::android;
    namespace mock = pl::modmenu::test;
    cleanup();
    mock::reset("renamed TaCZ folder");
    REQUIRE(registerModMenu(logger()));
    mock::refuseButton("tacz_aim");
    registerGunButtons(logger());
    CHECK(mock::buttonCount() == 3);
    CHECK(mock::button("tacz_aim") == nullptr);
    mock::refuseButton("");
    registerGunButtons(logger());
    CHECK(mock::buttonCount() == 4);
    CHECK(mock::buttonAttempts("tacz_fire") == 1);
    CHECK(mock::buttonAttempts("tacz_aim") == 2);
    auto const* fire = mock::button("tacz_fire");
    REQUIRE(fire != nullptr);
    CHECK(fire->modId == "renamed TaCZ folder");
    liveInput().setEnabled(true);
    fire->onEvent("tacz_fire", pl::modmenu::ButtonEvent::Down, 0);
    CHECK(liveInput().triggerHeld());
    fire->onEvent("tacz_fire", pl::modmenu::ButtonEvent::Up, 0);
    CHECK_FALSE(liveInput().triggerHeld());
    cleanup();
    CHECK(mock::buttonCount() == 0);
    CHECK(mock::module("tacz") == nullptr);
    REQUIRE(registerModMenu(logger()));
    registerGunButtons(logger());
    CHECK(mock::buttonCount() == 4);
    cleanup();
}

TEST_CASE("HUD buttons provide normal and active PNGs with label fallback") {
    using namespace tacz::android;
    namespace mock = pl::modmenu::test;
    cleanup();
    mock::reset("TaCZ Bedrock Android");
    REQUIRE(registerModMenu(logger()));
    registerGunButtons(logger());
    constexpr std::array<unsigned char, 8> png = {0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a};
    for (auto id : {"tacz_fire", "tacz_aim", "tacz_reload", "tacz_mode"}) {
        auto const* button = mock::button(id);
        REQUIRE(button != nullptr);
        CHECK(button->iconFormat == pl::modmenu::ButtonIconFormat::Png);
        CHECK(button->hideLabelWhenIconPresent);
        CHECK_FALSE(button->label.empty());
        CHECK(button->widthScale == 1.0f);
        CHECK(button->heightScale == 1.0f);
        CHECK(button->normalBgColor == 0x01000000u);
        CHECK(button->activeBgColor == 0x01000000u);
        CHECK(button->borderColor == 0x01000000u);
        REQUIRE(button->iconData.size() >= png.size());
        REQUIRE(button->activeIconData.size() >= png.size());
        CHECK(std::equal(png.begin(), png.end(), button->iconData.begin()));
        CHECK(std::equal(png.begin(), png.end(), button->activeIconData.begin()));
        CHECK(button->iconData != button->activeIconData);
    }
    cleanup();
}

TEST_CASE("click HUD controls do not double fire on down and click across ticks") {
    using namespace tacz::android;
    namespace mock = pl::modmenu::test;
    cleanup();
    mock::reset("TaCZ Bedrock Android");
    REQUIRE(registerModMenu(logger()));
    registerGunButtons(logger());
    auto const* reload = mock::button("tacz_reload");
    auto const* mode = mock::button("tacz_mode");
    REQUIRE(reload != nullptr);
    REQUIRE(mode != nullptr);
    liveInput().setEnabled(true);
    reload->onEvent("tacz_reload", pl::modmenu::ButtonEvent::Down, 0);
    mode->onEvent("tacz_mode", pl::modmenu::ButtonEvent::Down, 0);
    CHECK_FALSE(liveInput().consume().reload);
    CHECK_FALSE(liveInput().consume().fireSelect);
    reload->onEvent("tacz_reload", pl::modmenu::ButtonEvent::Click, 0);
    mode->onEvent("tacz_mode", pl::modmenu::ButtonEvent::Click, 0);
    auto input = liveInput().consume();
    CHECK(input.reload);
    CHECK(input.fireSelect);
    CHECK_FALSE(liveInput().consume().reload);
    CHECK_FALSE(liveInput().consume().fireSelect);
    liveInput().setEnabled(false);
    reload->onEvent("tacz_reload", pl::modmenu::ButtonEvent::Click, 0);
    mode->onEvent("tacz_mode", pl::modmenu::ButtonEvent::Click, 0);
    CHECK_FALSE(liveInput().consume().reload);
    CHECK_FALSE(liveInput().consume().fireSelect);
    cleanup();
}

TEST_CASE("menu toggle gates the tick session and clears pending input") {
    using namespace tacz::android;
    namespace mock = pl::modmenu::test;
    cleanup();
    shutdownGunTick();
    setGunModuleEnabled(true);
    mock::reset("TaCZ Bedrock Android");
    REQUIRE(registerModMenu(logger()));
    auto const* module = mock::module("tacz");
    REQUIRE(module != nullptr);
    REQUIRE(static_cast<bool>(module->onToggle));
    tacz::pack::GunPackRegistry packs;
    initializeGunTick(logger(), packs);
    CHECK(gunTickReport().initialized);
    liveInput().setEnabled(true); // emulate a live held gun on the host
    CHECK(liveInput().setTrigger(true));
    liveInput().pressReload();
    module->onToggle("tacz", false);
    CHECK_FALSE(gunModuleEnabled());
    CHECK_FALSE(liveInput().enabled());
    CHECK_FALSE(liveInput().triggerHeld());
    CHECK_FALSE(liveInput().takeReload());
    CHECK(gunTickReport().status == "disabled in Mod Menu");
    onClientTick(nullptr);
    CHECK(gunTickReport().status == "disabled in Mod Menu");
    module->onToggle("tacz", true);
    CHECK(gunModuleEnabled());
    CHECK_FALSE(liveInput().enabled()); // not re-enabled until a gun is actually bound
    onClientTick(nullptr);
    CHECK(gunTickReport().status == "held-gun detection unavailable on Android");
    CHECK_FALSE(liveInput().enabled());
    shutdownGunTick();
    cleanup();
    setGunModuleEnabled(true);
}
