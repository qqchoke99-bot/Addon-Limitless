#pragma once

#include <optional>
#include <string_view>

#include "model/AmmoBox.h"

class ItemStack;
class ItemStackBase;

namespace tacz::nbt {

inline constexpr std::string_view AmmoBoxItemName           = "tacz:ammo_box";
inline constexpr std::string_view AmmoBoxIdTag              = "AmmoId";
inline constexpr std::string_view AmmoBoxCountTag           = "AmmoCount";
inline constexpr std::string_view AmmoBoxLevelTag           = "Level";
inline constexpr std::string_view AmmoBoxCreativeTag        = "Creative";
inline constexpr std::string_view AmmoBoxAllTypeCreativeTag = "AllTypeCreative";
inline constexpr std::string_view AmmoBoxColorTag           = "TaczAmmoBoxColor";

bool isAmmoBoxItem(ItemStackBase const& item);

std::optional<model::ammobox::AmmoBoxState> readAmmoBox(ItemStackBase const& item);

void writeAmmoBox(ItemStackBase& item, model::ammobox::AmmoBoxState const& state);

ItemStack makeAmmoBoxStack(model::ammobox::AmmoBoxState const& state, int count = 1);

} // namespace tacz::nbt
