#pragma once

#include <string_view>

namespace tacz::block::crafting {

inline constexpr std::string_view AmmoBoxColorNbtKey        = "TaczAmmoBoxColor";
inline constexpr std::string_view AmmoBoxLevelNbtKey        = "Level";
inline constexpr std::string_view AmmoBoxAmmoIdNbtKey       = "AmmoId";
inline constexpr std::string_view AmmoBoxAmmoCountNbtKey    = "AmmoCount";
inline constexpr std::string_view AmmoBoxCreativeNbtKey     = "Creative";
inline constexpr std::string_view AmmoBoxAllTypeCreatNbtKey = "AllTypeCreative";

void registerDyeTags();
void load();
void unload();
void enable();
void disable();

} // namespace tacz::block::crafting
