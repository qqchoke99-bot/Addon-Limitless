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

// Indices of the ClientInstance table in 1.26.62, derived in
// docs/ENGINE-LAYOUT-26.62.md. The table packs slots as 24-byte records, so these are
// record indices, not byte offsets into a pointer array.
namespace client_slot {
constexpr std::size_t Update  = 8;   // ClientInstance::update(bool, bool)
constexpr std::size_t Region  = 14;  // resolve(this + 0x240) -> Level*
constexpr std::size_t Player  = 15;  // resolve(this + 0x240), then slot 0x10 -> LocalPlayer*
} // namespace client_slot

// LocalPlayer's vtable is a plain pointer array (see docs/ENGINE-LAYOUT-26.62.md), so its
// indices are unrelated to ClientInstance's. This one was identified by disassembly: it
// reads `[this+0x228]` and returns three floats. Slot 0 is the first word after the
// typeinfo, so the position getter is at index 13 (slot 14's `getHeight` and slot 15's
// bounds accessor are what confirm it).
namespace local_player_slot {
constexpr std::size_t Position = 13;
} // namespace local_player_slot

// The typeinfo object of a class, found by its mangled name; 0 when absent. Only used to
// anchor a vtable search, never for a call.
[[nodiscard]] std::uintptr_t findTypeinfo(Module const& module, std::string_view mangledName);

struct ClientInstanceVtable {
    std::uintptr_t addressPoint = 0;   // token of record 0
    std::uintptr_t origin       = 0;   // address of record 0
    std::uintptr_t update       = 0;   // client_slot::Update
    std::uintptr_t getRegion    = 0;   // client_slot::Region
    std::uintptr_t getLocalPlayer = 0; // client_slot::Player
    std::size_t    candidates   = 0;
    std::size_t    slotsRead    = 0;
    bool           resolved     = false;
    std::string    error;
};

// Finds the ClientInstance vtable at runtime. The record for `update` is the only record
// whose function address is the `updateAddress` resolved above, and every record carries
// the 0x403 tag, so the table origin is `thatRecord - index*24`. The old version of this
// function assumed a bare pointer array (and "slot 24"), which resolved `getLocalPlayer`
// to a `.data.rel.ro` token whose contents are `udf #0`. Do not reintroduce that scan.
[[nodiscard]] ClientInstanceVtable resolveClientInstanceVtable(Module const& module,
                                                               std::uintptr_t updateAddress);

// Resolves the LocalPlayer vtable and its position accessor. Returns 0 when the typeinfo
// or the table cannot be found, so the port keeps its synthetic position instead of
// calling something that is not a function.
[[nodiscard]] std::uintptr_t resolveLocalPlayerPosition(Module const& module);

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
