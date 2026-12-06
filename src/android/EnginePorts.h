// Platform scaffolding for the gun session's EnginePort on Android.
//
// The session needs a handful of engine services: what the local player holds, where
// they look, what blocks/entities a segment crosses, and a way to spawn a projectile,
// damage something, play a sound and kick the camera. Each of those is a stripped-engine
// entry point, so this header keeps the *resolution* of them testable: a small table of
// named slots is filled by signature/vtable lookups, and the port only ever calls
// through that table. A slot that could not be resolved is reported once and then
// treated as "not available", so an unverified offset degrades to "that feature does
// nothing" instead of a crash — the same contract the existing `ClientInstance::update`
// hook follows.

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "android/ModuleMap.h"

namespace tacz::android {

// Indices into the engine call table. Keep the list append-only: the reports and the
// log lines are keyed by these names.
//
// Receiver and ABI matter as much as the address. Production accessors are withheld
// until independently verified against call sites and on device.
enum class EngineCall : unsigned char {
    GetLocalPlayer,      // ClientInstance* -> LocalPlayer*
    GetRegion,           // ClientInstance* -> BlockSource*
    // Candidate ABI remains unverified; not currently resolved on Android.
    GetPlayerPosition,
    GetPlayerRotation,   // LocalPlayer* -> (pitch, yaw)
    GetHeldItem,         // LocalPlayer* -> ItemStack* (main hand)
    SetHeldItemNbt,      // LocalPlayer*, ItemStack*, CompoundTag* -> void
    ClipBlocks,          // Level*, Vec3 from, Vec3 to -> HitResult*
    GetEntitiesInAabb,   // Level*, Aabb* -> std::vector<Actor*>*
    SpawnProjectile,     // Level*, Actor*, Vec3 pos, Vec3 vel -> Actor*
    DamageEntity,        // Level*, Actor*, float normal, float piercing, Actor* source
    PlaySoundAt,         // Level*, Vec3, ResourceLocation*, float volume, float pitch
    SetCameraShake,      // ClientInstance*, float pitch, float yaw
    SendActionBar,       // LocalPlayer*, std::string const*
    Count,
};

[[nodiscard]] char const* engineCallName(EngineCall call);

// Resolved addresses, zero when a call is unavailable.
class EngineCallTable {
public:
    void set(EngineCall call, std::uintptr_t address) { addresses_[index(call)] = address; }
    [[nodiscard]] std::uintptr_t get(EngineCall call) const { return addresses_[index(call)]; }
    [[nodiscard]] bool available(EngineCall call) const { return get(call) != 0; }

    // Some engine state is reached by offset instead of by call (see `EngineImage`).
    void setOffset(EngineCall call, std::uintptr_t offset) { offsets_[index(call)] = offset; }
    [[nodiscard]] std::uintptr_t offset(EngineCall call) const { return offsets_[index(call)]; }

    [[nodiscard]] std::size_t resolvedCount() const;
    [[nodiscard]] std::string describe() const;

private:
    static constexpr std::size_t kCount = static_cast<std::size_t>(EngineCall::Count);
    static std::size_t index(EngineCall call) { return static_cast<std::size_t>(call); }
    std::uintptr_t addresses_[kCount] {};
    std::uintptr_t offsets_[kCount]   {};
};

// Resolution result for the whole table, reported once at startup.
struct EngineCallReport {
    std::size_t resolved = 0;
    std::size_t total = 0;
    std::vector<std::string> missing;
    std::string detail;
};

// Where the engine image was loaded, plus the ClientInstance vtable anchor.
//
// Accessor addresses are absolute, not RVAs, and must be verified before publication.
struct EngineImage {
    std::uintptr_t base = 0;
    std::uintptr_t executableSize = 0;
    bool           hasExecutableMapping = false;

    // Optional caller-supplied addresses; must already be independently verified.
    std::uintptr_t vtableOrigin = 0;
    std::uintptr_t getRegion = 0;
    std::uintptr_t getLocalPlayer = 0;
    // LocalPlayer accessors, resolved from its own (plain pointer array) vtable.
    std::uintptr_t getPosition = 0;

    // Readable mappings of the engine module. A slot is only read when it lies inside
    // one of them, so a bad anchor resolves to zero instead of faulting.
    MemoryRange const* ranges = nullptr;
    std::size_t        rangeCount = 0;

    [[nodiscard]] bool readable(std::uintptr_t address, std::size_t size) const noexcept {
        if (ranges == nullptr) return false;
        for (std::size_t i = 0; i < rangeCount; ++i) {
            auto const& range = ranges[i];
            if (address >= range.start && address <= range.end && size <= range.end - address) return true;
        }
        return false;
    }

    // True when the vtable was located and its accessors are non-zero. There is no
    // "read a slot from a mapping" step any more; the table reader already validated
    // every address against the image's executable ranges.
    [[nodiscard]] bool hasVtable() const noexcept {
        return getRegion != 0 || getLocalPlayer != 0;
    }
};

// Fills the table from the 1.26.62 image. Anything that cannot be identified by more
// than one independent anchor is left at zero rather than guessed, so an unverified
// entry degrades to "the feature does nothing" instead of a bad call.
[[nodiscard]] EngineCallReport resolveEngineCalls(EngineImage const& image,
    EngineCallTable& table);

} // namespace tacz::android
