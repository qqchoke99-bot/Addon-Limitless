// Resolves and hooks ClientInstance::update — the per-tick entry point that
// every client-side milestone (view-model, camera, input, third person) hangs
// off.
//
// The offsets below were derived from the 1.26.62.01_RC0 AArch64
// libminecraftpe.so (342,231,392 bytes) and verified by scanning its .text:
// the prologue at RVA 0x09b7b338 is
//
//     stp x28,x19,[sp,#-0x60]!   ; fc190fe8
//     stp x29,x30,[sp,#0x10]     ; a9017bfd
//     ...                        ; six more callee-saved pairs
//     add x29, sp, #0            ; 910043fd
//     sub sp, sp, #0x4c0         ; d11303ff
//     mrs x25, tpidr_el0         ; d53bd059   <- thread-local cache
//     ...                        ; 12 bytes of accessors
//     mov x20, x1                ; f403012a   (second bool arg)
//     mov x19, x0                ; f30300aa   (this)
//
// and the 40-byte signature used here matches exactly once in the whole .text.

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
    std::uintptr_t addressPoint = 0;   // slot 0
    std::uintptr_t update       = 0;   // slot 24
    std::uintptr_t getRegion    = 0;   // slot 30
    std::uintptr_t getLocalPlayer = 0; // slot 31
    std::size_t    candidates   = 0;
    bool           resolved     = false;
    std::string    error;
};

// Finds the ClientInstance vtable at runtime: slot 24 holds the absolute
// address of the `update` function resolved above, so scanning the module's
// data for that pointer locates the vtable without any load-base arithmetic
// (Android maps a large library in unrelated segments).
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
