// Wires the per-tick gun session to ClientInstance::update.
//
// The hook already exists (ClientInstance.cpp); this is what it calls once a tick. It
// owns the session, the engine call table and the input state, and never throws into the
// game: any failure logs once and leaves the tick doing nothing.

#pragma once

#include <cstdint>
#include <string>

#include <pl/Logger.hpp>

#include "pack/GunPackLoader.h"

namespace tacz::android {

struct GunTickReport {
    bool initialized = false; // session owns references to a live registry
    bool active = false;      // a gun was held and the session ran
    bool fired = false;
    int  projectiles = 0;
    int  entityHits = 0;
    int  blockHits = 0;
    std::string status;
};

// Register the process-lifetime physical-key callback once. It is gated by the
// live session. On-screen buttons have a separate enable/disable lifecycle and
// are registered only after the menu module succeeds.
void registerGunInput(pl::log::Logger& logger);

// Called from the launcher's Java-origin button callback. It can resolve the
// launcher class with the application class loader even when the native game
// thread cannot. Enables input only for an active module and gameplay HUD.
void primeScriptBridgeInput();

// Called once after the registry is loaded (pack-load worker thread). Safe to call more
// than once; the session is only built the first time.
void initializeGunTick(pl::log::Logger& logger, tacz::pack::GunPackRegistry const& packs);

// Gate tick processing and all gun input on the launcher's module toggle.
// Disabling clears pending input and discards the session, including pending bursts;
// re-enabling creates a fresh session on the next tick if a registry is attached.
void setGunModuleEnabled(bool enabled);
[[nodiscard]] bool gunModuleEnabled();

// Stops and destroys the session and port under the tick lock. The caller must
// prevent new initialization and wait for the loader before destroying `packs`.
void shutdownGunTick();

// Called from the ClientInstance::update detour. `clientInstance` is the pointer the hook
// received; it is stored for the engine port.
void onClientTick(void* clientInstance);

// Opt-in only: this read-only experiment calls still-unverified engine ABIs.
void setHeldItemProbeEnabled(bool enabled) noexcept;
[[nodiscard]] bool heldItemProbeEnabled() noexcept;

[[nodiscard]] GunTickReport gunTickReport();

} // namespace tacz::android
