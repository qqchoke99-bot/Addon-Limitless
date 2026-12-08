#pragma once
#include <cstdint>
#include <limits>
#include <optional>
#include <string_view>

namespace tacz::nbt::admin {
enum class Field { DummyAmmo, HideFlags };
struct Edit { std::string_view key; int value; };

// Java IntegerArgumentType.integer(0): reject overflow, never truncate or clamp.
// GunItemDataAccessor.setDummyAmmoAmount writes Math.max(amount, 0);
// MaxDummyAmmo is deliberately not part of this edit.
inline constexpr std::optional<Edit> makeEdit(Field field, std::int64_t value) {
    if (value < 0 || value > std::numeric_limits<std::int32_t>::max()) return std::nullopt;
    return Edit{field == Field::DummyAmmo ? "DummyAmmo" : "HideFlags", static_cast<int>(value)};
}

// One IntTag assignment preserves every other tag, including MaxDummyAmmo.
template<class Tag, class WriteInt>
bool applyEdit(Tag& tag, Field field, std::int64_t value, WriteInt writeInt) {
    auto edit = makeEdit(field, value);
    if (!edit) return false;
    writeInt(tag, edit->key, edit->value);
    return true;
}

inline constexpr std::string_view AttachmentLockKey = "AttachmentLock";

// Java AttachmentLockCommand / GunItemDataAccessor.setAttachmentLock:
// writes ByteTag 1/0 to "AttachmentLock", preserving every unrelated tag.
template<class Tag, class WriteByte>
void applyAttachmentLock(Tag& tag, bool locked, WriteByte writeByte) {
    writeByte(tag, AttachmentLockKey, static_cast<std::int8_t>(locked ? 1 : 0));
}
}
