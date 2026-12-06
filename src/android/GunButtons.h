// The on-screen fire / aim / reload / fire-mode buttons.
//
// Registered with the launcher's Mod Menu HUD; every event lands in the shared
// `TriggerState` that the client tick reads (see `SessionInput.h`).

#pragma once

#include <pl/Logger.hpp>

namespace tacz::android {

// Safe to call more than once; a rejected button is logged, never fatal.
void registerGunButtons(pl::log::Logger& logger);

} // namespace tacz::android
