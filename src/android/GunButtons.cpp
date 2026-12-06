// On-screen gun controls for touch input.
//
// The launcher's Mod Menu can place buttons on the HUD, which is the only touch input a
// native mod gets that is not "any tap anywhere". That matters: `pl::input`'s touch
// callback sees the game's own taps (inventory, pause, crafting), so a global "tap =
// fire" would shoot the moment a menu opens. Each button here maps to exactly one edge
// in the shared `TriggerState`.

#include "android/GunButtons.h"

#include <pl/ModMenu.hpp>

#include "android/SessionInput.h"
#include "config/RuntimeConfig.h"

namespace tacz::android {
namespace {

void bindButton(pl::modmenu::ButtonBuilder& button,
    void (*apply)(pl::modmenu::ButtonEvent)) {
    button.moduleId("tacz")
          .onEvent([apply](std::string_view, pl::modmenu::ButtonEvent event, float) {
              apply(event);
          });
}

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

void applyReload(pl::modmenu::ButtonEvent event) {
    if (event != pl::modmenu::ButtonEvent::Down && event != pl::modmenu::ButtonEvent::Click) {
        return;
    }
    liveInput().pressReload();
}

void applyFireSelect(pl::modmenu::ButtonEvent event) {
    if (event != pl::modmenu::ButtonEvent::Down && event != pl::modmenu::ButtonEvent::Click) {
        return;
    }
    liveInput().pressFireSelect();
}

} // namespace

void registerGunButtons(pl::log::Logger& logger) {
    struct Spec {
        char const* id;
        char const* name;
        char const* label;
        pl::modmenu::ButtonBehavior behavior;
        void (*apply)(pl::modmenu::ButtonEvent);
    };
    static const Spec kSpecs[] = {
        { "tacz_fire",   "Fire",      "FIRE", pl::modmenu::ButtonBehavior::Hold,  applyFire       },
        { "tacz_aim",    "Aim",       "AIM",  pl::modmenu::ButtonBehavior::Hold,  applyAim        },
        { "tacz_reload", "Reload",    "R",    pl::modmenu::ButtonBehavior::Click, applyReload     },
        { "tacz_mode",   "Fire mode", "MODE", pl::modmenu::ButtonBehavior::Click, applyFireSelect },
    };
    for (auto const& spec : kSpecs) {
        pl::modmenu::ButtonBuilder button{spec.id, spec.name};
        bindButton(button, spec.apply);
        button.label(spec.label).behavior(spec.behavior).defaultVisible(true);
        if (!button.registerButton()) {
            logger.warn("TaCZ: the mod menu refused the '{}' button", spec.name);
        }
    }
}

} // namespace tacz::android
