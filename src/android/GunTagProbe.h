#pragma once

// Observational only: never mutates inventory or authorizes a gun action.
#include <cstdint>
#include <nlohmann/json.hpp>

namespace tacz::android {
struct HeldItemProbeMemory;
enum class GunTagProbeStatus { Unavailable, NoTag, Snapshot, Invalid, Changed };
struct GunTagProbeResult {
    GunTagProbeStatus status = GunTagProbeStatus::Unavailable;
    nlohmann::json fields = nlohmann::json::object();
};
[[nodiscard]] GunTagProbeResult probeGunTag(std::uintptr_t stack,
    std::uintptr_t expectedCompoundVtable, HeldItemProbeMemory const& memory);
[[nodiscard]] char const* gunTagProbeStatusName(GunTagProbeStatus status);
} // namespace tacz::android
