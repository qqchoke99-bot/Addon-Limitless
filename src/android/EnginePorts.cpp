#include "android/EnginePorts.h"

#include <array>
#include <cstdio>
#include <cstring>

namespace tacz::android {
namespace {

// Extra RVAs that were verified directly against the image (not through the vtable).
// Empty for now: everything else has to be derived the same way before it may be called.
struct KnownRva {
    EngineCall     call;
    std::uintptr_t rva;
    char const*    evidence;
};

constexpr std::array<KnownRva, 0> kKnownRvas{};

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

    // The two accessors arrive already resolved by the table reader (`ClientInstance.cpp`),
    // which validated each record against the image's executable ranges. They are only
    // accepted here when they actually point into executable code: an accessor that points
    // at data is called as a function elsewhere and kills the process.
    auto const accept = [&image](std::uintptr_t address) {
        if (address == 0) return false;
        if (image.executableSize != 0 && image.base != 0) {
            return address >= image.base && address < image.base + image.executableSize;
        }
        return true;
    };
    if (accept(image.getRegion)) table.set(EngineCall::GetRegion, image.getRegion);
    if (accept(image.getLocalPlayer)) table.set(EngineCall::GetLocalPlayer, image.getLocalPlayer);
    if (accept(image.getPosition)) table.set(EngineCall::GetPlayerPosition, image.getPosition);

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
