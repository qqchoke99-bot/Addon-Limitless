#include "android/EnginePorts.h"

#include <array>
#include <cstdio>
#include <cstring>

namespace tacz::android {
namespace {

// ClientInstance vtable slots verified against the 1.26.62.01_RC0 AArch64 image.
// Slot 24 is `update` (the anchor that locates the vtable itself), 30 and 31 sit right
// after it. Reading a slot is only allowed inside a readable mapping of the module, so a
// vtable pointer that points somewhere unexpected resolves to nothing instead of faulting.
struct KnownSlot {
    EngineCall  call;
    std::size_t slot;
    char const* evidence;
};

constexpr std::array<KnownSlot, 2> kKnownSlots{{
    { EngineCall::GetLocalPlayer, 31, "ClientInstance vtable slot 31" },
    { EngineCall::GetRegion,      30, "ClientInstance vtable slot 30" },
}};

// Extra RVAs that were verified directly against the image (not through the vtable).
// Empty for now: everything else has to be derived the same way before it may be called.
struct KnownRva {
    EngineCall     call;
    std::uintptr_t rva;
    char const*    evidence;
};

constexpr std::array<KnownRva, 0> kKnownRvas{};

std::uintptr_t readSlot(EngineImage const& image, std::size_t slot) {
    auto const address = image.vtableAddressPoint + slot * sizeof(std::uintptr_t);
    if (!image.readable(address, sizeof(std::uintptr_t))) return 0;
    std::uintptr_t value = 0;
    std::memcpy(&value, reinterpret_cast<void const*>(address), sizeof(value));
    return value;
}

} // namespace

char const* engineCallName(EngineCall call) {
    switch (call) {
    case EngineCall::GetLocalPlayer:    return "GetLocalPlayer";
    case EngineCall::GetRegion:         return "GetRegion";
    case EngineCall::GetPlayerPosition: return "GetPlayerPosition";
    case EngineCall::GetPlayerRotation: return "GetPlayerRotation";
    case EngineCall::GetHeldItem:       return "GetHeldItem";
    case EngineCall::SetHeldItemNbt:    return "SetHeldItemNbt";
    case EngineCall::ClipBlocks:        return "ClipBlocks";
    case EngineCall::GetEntitiesInAabb: return "GetEntitiesInAabb";
    case EngineCall::SpawnProjectile:   return "SpawnProjectile";
    case EngineCall::DamageEntity:      return "DamageEntity";
    case EngineCall::PlaySoundAt:       return "PlaySoundAt";
    case EngineCall::SetCameraShake:    return "SetCameraShake";
    case EngineCall::SendActionBar:     return "SendActionBar";
    case EngineCall::Count:             break;
    }
    return "?";
}

std::size_t EngineCallTable::resolvedCount() const {
    std::size_t count = 0;
    for (auto address : addresses_) {
        if (address != 0) ++count;
    }
    return count;
}

std::string EngineCallTable::describe() const {
    std::string out;
    for (std::size_t i = 0; i < kCount; ++i) {
        auto const call = static_cast<EngineCall>(i);
        if (!out.empty()) out += ", ";
        out += engineCallName(call);
        out += addresses_[i] != 0 ? "=set" : "=?";
    }
    return out;
}

EngineCallReport resolveEngineCalls(EngineImage const& image, EngineCallTable& table) {
    EngineCallReport report;
    report.total = static_cast<std::size_t>(EngineCall::Count);
    if (image.base == 0 || !image.hasExecutableMapping) {
        report.detail = "the engine image is not mapped executably; nothing resolved";
    }

    // Vtable slots: absolute, and only trusted when the anchor is known. The anchor
    // itself was produced by locating the slot that holds `update`, so it must point
    // inside the image.
    if (image.hasVtable()) {
        for (auto const& known : kKnownSlots) {
            auto const slot = readSlot(image, known.slot);
            if (slot != 0) table.set(known.call, slot);
        }
    } else if (image.vtableAddressPoint != 0) {
        report.detail = "the ClientInstance vtable anchor is unreadable; slots not resolved";
    }

    // The receiver offsets are only useful once the client instance exists, and only
    // when the vtable that carries slots 30/31 was actually found.
    if (image.hasVtable() && image.clientInstanceToLevel != 0) {
        table.setOffset(EngineCall::GetLocalPlayer, image.clientInstanceToLevel);
        table.setOffset(EngineCall::GetRegion, image.clientInstanceToLevel);
    }

    // RVAs: guarded by the executable size, so an offset that does not belong to this
    // build cannot be called.
    if (image.base != 0 && image.hasExecutableMapping) {
        for (auto const& known : kKnownRvas) {
            if (known.rva == 0) continue;
            if (image.executableSize != 0 && known.rva >= image.executableSize) continue;
            table.set(known.call, image.base + known.rva);
        }
    }

    report.resolved = table.resolvedCount();
    for (std::size_t i = 0; i < static_cast<std::size_t>(EngineCall::Count); ++i) {
        auto const call = static_cast<EngineCall>(i);
        if (!table.available(call)) report.missing.push_back(engineCallName(call));
    }
    char buffer[160];
    std::snprintf(buffer, sizeof(buffer), "%zu/%zu engine call(s) resolved", report.resolved,
        report.total);
    report.detail = buffer;
    return report;
}

} // namespace tacz::android
