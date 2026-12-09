// The on-screen fire / aim / reload / fire-mode buttons.
//
// Registered with the launcher's Mod Menu HUD; every event lands in the shared
// `TriggerState` that the client tick reads (see `SessionInput.h`).

#pragma once

#include <pl/Logger.hpp>

namespace tacz::android {

// Call after the TaCZ module registers. Retrying only attempts failed buttons;
// already registered buttons are not duplicated.
void registerGunButtons(pl::log::Logger& logger);
// Remove only buttons successfully registered by this instance.
void unregisterGunButtons();

} // namespace tacz::android
