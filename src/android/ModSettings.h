// TaCZ's configuration, surfaced in LeviLauncher's in-game Mod Menu.
//
// The portable client config (`model::config::ClientConfig`) is what the game logic
// reads; the Mod Menu is how the player changes it on Android without a Java-style
// config screen. LeviLauncher's overlay already provides toggles, sliders and keybinds,
// so M11's "in-game config UI" is a registration, not a renderer.

#pragma once

#include <string>

#include <pl/Logger.hpp>

#include "android/SettingsValues.h"

namespace tacz::android {

// Registers the TaCZ module synchronously during the preloader lifecycle. Safe to
// call again after failure; successful registration is not duplicated. Returns false
// when the menu rejects registration, which is reported and never fatal.
bool registerModMenu(pl::log::Logger& logger);

// Remove only a module this instance successfully registered. Preloader 0.2.3
// removes associated buttons as well; call this after unregistering our buttons.
void unregisterModMenu();

// Applies one Mod Menu value to the portable config and persists it.
bool applySetting(std::string const& key, std::string const& value);

} // namespace tacz::android
