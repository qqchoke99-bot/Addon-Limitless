#pragma once

#include <string_view>

// Item NBT keys, kept identical to TACZ (com.tacz.guns.api.item.nbt) so that
// data written by either side reads the same way.
namespace tacz::nbt {

inline constexpr std::string_view GunId               = "GunId";
inline constexpr std::string_view GunDisplayId        = "GunDisplayId";
inline constexpr std::string_view GunFireMode         = "GunFireMode";
inline constexpr std::string_view GunCurrentAmmoCount = "GunCurrentAmmoCount";
inline constexpr std::string_view HasBulletInBarrel   = "HasBulletInBarrel";

// SlotAdapterHelper: gun root compound "SlotAdapters", one string per attachment type name (SCOPE ...).
inline constexpr std::string_view SlotAdapters        = "SlotAdapters";
// VariantHelper: string on the attachment stack's tag ("AttachmentSCOPE/tag/Variant" once installed).
inline constexpr std::string_view Variant             = "Variant";
// Scope zoom step index on AttachmentSCOPE/tag (AttachmentItemDataAccessor.ZOOM_NUMBER_TAG).
inline constexpr std::string_view ZoomNumber          = "ZoomNumber";
inline constexpr std::string_view BuiltinZoomNumber   = "TaczBuiltinZoomNumber";
// Attachment stack tag and gun root: ARGB int (AttachmentItemDataAccessor / GunItemDataAccessor).
inline constexpr std::string_view LaserColor          = "LaserColor";

// Ammo items (api/item/nbt/AmmoItemDataAccessor).
inline constexpr std::string_view AmmoId = "AmmoId";

} // namespace tacz::nbt
