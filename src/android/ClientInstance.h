// Resolves and hooks ClientInstance::update — the per-tick entry point that
// every client-side milestone (view-model, camera, input, third person) hangs
// off.
//
// The offsets below were derived from the 1.26.62.01_RC0 AArch64
// libminecraftpe.so (342,231,392 bytes) and verified by scanning its .text:
// see ClientInstanceSignature.h for the prologue and signature details.

#pragma once

#include <cstdint>
#include <string>

#include <pl/Logger.hpp>

#include "pack/GunPackLoader.h"

#include "android/ClientInstanceSignature.h"
#include "android/ModuleMap.h"

namespace tacz::android {

struct ClientInstanceOffsets {
    std::uintptr_t moduleBase = 0;
    std::uintptr_t update     = 0;   // absolute address of ClientInstance::update(bool,bool)
    std::size_t    candidates = 0;
    bool           resolved   = false;
    std::string    error;
};

// Scans `module` (libminecraftpe.so) for ClientInstance::update. Requires
// exactly one match; anything else is reported, never guessed.
[[nodiscard]] ClientInstanceOffsets resolveClientInstance(Module const& module);

struct ClientInstanceVtable {
    std::uintptr_t addressPoint = 0;
    std::uintptr_t origin = 0;
    std::uintptr_t update = 0;
    std::uintptr_t getRegion = 0;
    std::uintptr_t getLocalPlayer = 0;
    // Diagnostic only; distinct from the production call table.
    std::uintptr_t candidateLocalPlayer = 0;
    std::size_t candidates = 0;
    std::size_t slotsRead = 0;
    bool resolved = false;
    std::string error;
};

// Checks the RTTI anchor against per-accessor instruction signatures for diagnostics.
// Does not publish callable accessors until their lifecycle is verified on-device.
[[nodiscard]] ClientInstanceVtable resolveClientInstanceVtable(Module const& module,
                                                               std::uintptr_t updateAddress);

// Installs the per-tick detour. Returns false (and logs) if the target is
// unresolved or the hook fails; never throws into the game.
bool hookClientInstanceUpdate(ClientInstanceOffsets const& offsets,
                              pl::log::Logger& logger);

// Number of ticks observed since the hook was installed.
[[nodiscard]] std::uint64_t clientInstanceTickCount() noexcept;

// The ClientInstance* seen on the most recent tick, for later milestones.
[[nodiscard]] void const* lastClientInstance() noexcept;

// The absolute address of `ClientInstance::update` the bridge resolved, so later
// milestones reuse the same verified anchor instead of re-scanning the image.
[[nodiscard]] std::uintptr_t clientUpdateAddress() noexcept;

// Starts driving the gun session from the update detour. Called once the pack registry
// has been published; until then the tick hook deliberately does nothing, so a missing
// or still-loading pack cannot fault the game thread. Does not throw.
void attachGunSession(pl::log::Logger& logger, tacz::pack::GunPackRegistry const& packs);

// Stops driving the session (disable/unload). The detour itself stays installed.
void detachGunSession() noexcept;

} // namespace tacz::android
