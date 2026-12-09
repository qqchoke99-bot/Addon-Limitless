// On-screen gun controls for touch input.
//
// The launcher's Mod Menu can place buttons on the HUD, which is the only touch input a
// native mod gets that is not "any tap anywhere". That matters: `pl::input`'s touch
// callback sees the game's own taps (inventory, pause, crafting), so a global "tap =
// fire" would shoot the moment a menu opens. Each button here maps to exactly one edge
// in the shared `TriggerState`.

#include "android/GunButtons.h"

#include <array>
#include <mutex>
#include <span>

#include <pl/ModMenu.hpp>

#include "android/SessionInput.h"
#include "android/GunTick.h"
#include "android/TouchButtonIcons.h"
#include "config/RuntimeConfig.h"

namespace tacz::android {
namespace {

void applyFire(pl::modmenu::ButtonEvent event) {
    auto& input = liveInput();
    switch (event) {
    case pl::modmenu::ButtonEvent::Down:
        input.setTrigger(true);
        break;
    case pl::modmenu::ButtonEvent::Up:
        input.setTrigger(false);
        break;
    default:
        break;
    }
}

void applyAim(pl::modmenu::ButtonEvent event) {
    if (event != pl::modmenu::ButtonEvent::Down && event != pl::modmenu::ButtonEvent::Up)
        return;
    constexpr unsigned kHudAim = 1;
    liveInput().setAimSource(kHudAim, event == pl::modmenu::ButtonEvent::Down,
                             config::clientConfig().holdToAim);
}

// These controls are registered as Click, for which the launcher dispatches a
// single Click. Do not also accept Down: mixed streams could otherwise cause two
// actions when a client tick occurs between the two events.
void applyReload(pl::modmenu::ButtonEvent event) {
    if (event == pl::modmenu::ButtonEvent::Click) liveInput().pressReload();
}

void applyFireSelect(pl::modmenu::ButtonEvent event) {
    if (event == pl::modmenu::ButtonEvent::Click) liveInput().pressFireSelect();
}

} // namespace

namespace {
struct Spec {
    char const* id;
    char const* name;
    char const* label;
    pl::modmenu::ButtonBehavior behavior;
    void (*apply)(pl::modmenu::ButtonEvent);
    std::span<unsigned char const> normalIcon;
    std::span<unsigned char const> pressedIcon;
};
constexpr std::array<Spec, 4> kSpecs{{
    { "tacz_fire",   "Fire",      "FIRE", pl::modmenu::ButtonBehavior::Hold,  applyFire,
      touch_icons::fire_normal, touch_icons::fire_pressed },
    { "tacz_aim",    "Aim",       "AIM",  pl::modmenu::ButtonBehavior::Hold,  applyAim,
      touch_icons::aim_normal, touch_icons::aim_pressed },
    { "tacz_reload", "Reload",    "R",    pl::modmenu::ButtonBehavior::Click, applyReload,
      touch_icons::reload_normal, touch_icons::reload_pressed },
    { "tacz_mode",   "Fire mode", "MODE", pl::modmenu::ButtonBehavior::Click, applyFireSelect,
      touch_icons::switch_normal, touch_icons::switch_pressed },
}};
std::mutex sButtonMutex;
std::array<bool, kSpecs.size()> sRegistered{};
} // namespace

void registerGunButtons(pl::log::Logger& logger) {
    std::lock_guard lock(sButtonMutex);
    for (std::size_t i = 0; i < kSpecs.size(); ++i) {
        if (sRegistered[i]) continue;
        auto const& spec = kSpecs[i];
        // ButtonBuilder exposes PNG for the normal icon but not active PNG.
        // ButtonInfo carries both; the preloader copies the data on registration.
        // Leave modId empty so the lifecycle owner is assigned by the preloader.
        pl::modmenu::ButtonInfo button;
        button.buttonId = spec.id;
        button.moduleId = "tacz";
        button.displayName = spec.name;
        button.label = spec.label; // launcher fallback if the icon cannot be decoded
        button.behavior = spec.behavior;
        button.defaultVisible = true;
        // The launcher otherwise derives the width from the fallback label even
        // when the icon hides that label ("FIRE"/"MODE" become 1.8x wide).
        // The PNG already contains its own M17 button frame; don't draw a
        // second opaque launcher keycap behind it. Zero means "use default"
        // in the examined launcher, so use an almost-transparent nonzero ARGB.
        button.widthScale = 1.0f;
        button.heightScale = 1.0f;
        button.normalBgColor = 0x01000000u;
        button.activeBgColor = 0x01000000u;
        button.borderColor = 0x01000000u;
        button.textColor = 0xffffffffu;
        button.activeTextColor = 0xffffffffu;
        button.iconFormat = pl::modmenu::ButtonIconFormat::Png;
        button.hideLabelWhenIconPresent = true;
        button.iconData.assign(spec.normalIcon.begin(), spec.normalIcon.end());
        button.activeIconData.assign(spec.pressedIcon.begin(), spec.pressedIcon.end());
        button.onEvent = [apply = spec.apply](std::string_view, pl::modmenu::ButtonEvent event, float) {
            // The preloader dispatches this synchronously from Java's native
            // button callback, where FindClass uses the launcher class loader.
            // Do not prime on UP: a hidden HUD must only clear held input.
            if (event == pl::modmenu::ButtonEvent::Down || event == pl::modmenu::ButtonEvent::Click)
                primeScriptBridgeInput();
            apply(event);
        };
        sRegistered[i] = pl::modmenu::registerButton(button);
        if (!sRegistered[i]) {
            logger.warn("TaCZ: the mod menu refused the '{}' button", spec.name);
        }
    }
}

void unregisterGunButtons() {
    std::lock_guard lock(sButtonMutex);
    for (std::size_t i = 0; i < kSpecs.size(); ++i) {
        if (!sRegistered[i]) continue;
        pl::modmenu::unregisterButton(kSpecs[i].id);
        sRegistered[i] = false;
    }
}

} // namespace tacz::android
