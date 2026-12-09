#pragma once

// Pure conversion at the boundary between TaCZ item tags and GunRuntime state.
// This does not read or write Bedrock's NBT objects, identify a selected slot, or
// synchronize inventory. The future native writer must use IntTag/StringTag/ByteTag/
// FloatTag and only apply a patch to the same validated stack it read.

#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>

#include <nlohmann/json.hpp>
#include "pack/GunData.h"

namespace tacz::android {
namespace detail {
inline std::optional<int> nbtInt(nlohmann::json const& value) {
    if (!value.is_number_integer()) return std::nullopt;
    if (value.is_number_unsigned()) {
        auto n = value.get<std::uint64_t>();
        if (n > static_cast<std::uint64_t>(std::numeric_limits<int>::max())) return std::nullopt;
        return static_cast<int>(n);
    }
    auto n = value.get<std::int64_t>();
    if (n < std::numeric_limits<int>::min() || n > std::numeric_limits<int>::max()) return std::nullopt;
    return static_cast<int>(n);
}
inline std::optional<bool> nbtBool(nlohmann::json const& value) {
    if (value.is_boolean()) return value.get<bool>();
    auto n = nbtInt(value);
    if (!n || *n < -128 || *n > 127) return std::nullopt;
    return *n != 0;
}
inline std::optional<float> nbtFloat(nlohmann::json const& value) {
    if (!value.is_number()) return std::nullopt;
    double n = value.get<double>();
    if (!std::isfinite(n) || n < 0 || n > std::numeric_limits<float>::max()) return std::nullopt;
    return static_cast<float>(n);
}
inline std::optional<pack::FireMode> parseMode(std::string const& mode) {
    if (mode == "AUTO") return pack::FireMode::Auto;
    if (mode == "SEMI") return pack::FireMode::Semi;
    if (mode == "BURST") return pack::FireMode::Burst;
    return std::nullopt;
}
inline char const* modeName(int mode) {
    if (mode == static_cast<int>(pack::FireMode::Auto)) return "AUTO";
    if (mode == static_cast<int>(pack::FireMode::Semi)) return "SEMI";
    if (mode == static_cast<int>(pack::FireMode::Burst)) return "BURST";
    return nullptr;
}
} // namespace detail

// Missing fields remain missing; malformed recognized fields fail closed. The JSON
// input is a *decoded view*; it does not retain Minecraft Tag type information.
inline std::optional<nlohmann::json> runtimeStateFromGunTag(nlohmann::json const& tag) {
    if (!tag.is_object()) return std::nullopt;
    nlohmann::json state = nlohmann::json::object();
    if (auto it = tag.find("GunCurrentAmmoCount"); it != tag.end()) {
        auto n = detail::nbtInt(*it); if (!n || *n < 0) return std::nullopt;
        state["magazine"] = *n;
    }
    if (auto it = tag.find("HasBulletInBarrel"); it != tag.end()) {
        auto value = detail::nbtBool(*it); if (!value) return std::nullopt;
        state["chambered"] = *value;
    }
    if (auto it = tag.find("GunFireMode"); it != tag.end()) {
        if (!it->is_string()) return std::nullopt;
        auto mode = detail::parseMode(it->get<std::string>());
        if (!mode) return std::nullopt;
        state["fire_mode"] = static_cast<int>(*mode);
    }
    if (auto it = tag.find("HeatAmount"); it != tag.end()) {
        auto heat = detail::nbtFloat(*it); if (!heat) return std::nullopt;
        state["heat"] = *heat;
    }
    if (auto it = tag.find("OverHeated"); it != tag.end()) {
        auto value = detail::nbtBool(*it); if (!value) return std::nullopt;
        state["heat_locked"] = *value;
    }
    return state;
}

// A patch includes only known writable fields; the native layer must preserve all
// unrelated NBT and its types. No attachment-derived value is serialized here.
inline std::optional<nlohmann::json> gunTagPatchFromRuntimeState(nlohmann::json const& state,
                                                                 bool supportsHeat) {
    if (!state.is_object()) return std::nullopt;
    auto ammo = state.find("magazine"), chamber = state.find("chambered"), mode = state.find("fire_mode");
    if (ammo == state.end() || chamber == state.end() || mode == state.end()) return std::nullopt;
    auto n = detail::nbtInt(*ammo);
    auto chambered = detail::nbtBool(*chamber);
    auto modeNumber = detail::nbtInt(*mode);
    auto name = modeNumber ? detail::modeName(*modeNumber) : nullptr;
    if (!n || *n < 0 || !chambered || !name) return std::nullopt;
    nlohmann::json patch = {{"GunCurrentAmmoCount", *n}, {"HasBulletInBarrel", *chambered},
                            {"GunFireMode", name}};
    if (supportsHeat) {
        auto heat = state.find("heat"), locked = state.find("heat_locked");
        if (heat == state.end() || locked == state.end()) return std::nullopt;
        auto amount = detail::nbtFloat(*heat);
        auto isLocked = detail::nbtBool(*locked);
        if (!amount || !isLocked) return std::nullopt;
        patch["HeatAmount"] = *amount;
        patch["OverHeated"] = *isLocked;
    }
    return patch;
}
} // namespace tacz::android
