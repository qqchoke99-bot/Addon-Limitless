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

    // An address is callable only if it lies in an actual executable mapping.
    // The interval [load bias, load bias + executable size) includes non-code and
    // may exclude code because the executable segment does not start at the bias.
    table = EngineCallTable{};
    auto const accept = [&image](std::uintptr_t address) {
        if (!image.hasExecutableMapping || address == 0 || !image.ranges) return false;
        for (std::size_t i = 0; i < image.rangeCount; ++i) {
            auto const& range = image.ranges[i];
            if (range.executable && address >= range.start && address < range.end)
                return true;
        }
        return false;
    };
    if (accept(image.getRegion)) table.set(EngineCall::GetRegion, image.getRegion);
    if (accept(image.getLocalPlayer)) table.set(EngineCall::GetLocalPlayer, image.getLocalPlayer);
    if (accept(image.getPosition)) table.set(EngineCall::GetPlayerPosition, image.getPosition);

    // RVAs: guarded by the executable size, so an offset that does not belong to this
    // build cannot be called.
    if (image.base != 0 && image.hasExecutableMapping) {
        for (auto const& known : kKnownRvas) {
            if (known.rva == 0) continue;
            if (known.rva > UINTPTR_MAX - image.base) continue;
            auto const address = image.base + known.rva;
            if (accept(address)) table.set(known.call, address);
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
