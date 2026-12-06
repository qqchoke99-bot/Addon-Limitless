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

// Registers the gun's input sources: the physical-key handler and the on-screen
// buttons. Called from the mod's enable(), i.e. on the launcher thread, because the
// launcher's input and menu APIs are its own to serialise — not from the pack-load
// worker. Safe to call more than once.
void registerGunInput(pl::log::Logger& logger);

// Called once after the registry is loaded (pack-load worker thread). Safe to call more
// than once; the session is only built the first time.
void initializeGunTick(pl::log::Logger& logger, tacz::pack::GunPackRegistry const& packs);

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
