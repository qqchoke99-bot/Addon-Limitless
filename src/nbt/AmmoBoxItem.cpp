#include "nbt/AmmoBoxItem.h"

#include <algorithm>
#include <limits>
#include <memory>
#include <string>

#include "mc/deps/nbt/ByteTag.h"
#include "mc/deps/nbt/CompoundTag.h"
#include "mc/deps/nbt/CompoundTagVariant.h"
#include "mc/deps/nbt/IntTag.h"
#include "mc/deps/nbt/StringTag.h"
#include "mc/world/item/ItemStack.h"

namespace tacz::nbt {

bool isAmmoBoxItem(ItemStackBase const& item) {
    return !item.isNull() && item.getTypeName() == AmmoBoxItemName;
}

std::optional<model::ammobox::AmmoBoxState> readAmmoBox(ItemStackBase const& item) {
    if (!isAmmoBoxItem(item)) {
        return std::nullopt;
    }
    model::ammobox::AmmoBoxState state;
    auto const&                  tag = item.mUserData;
    if (!tag) {
        return state;
    }

    if (tag->contains(AmmoBoxAllTypeCreativeTag, Tag::Byte)) {
        state.allTypeCreative = static_cast<int>((*tag)[AmmoBoxAllTypeCreativeTag]) != 0;
    }
    if (tag->contains(AmmoBoxCreativeTag, Tag::Byte)) {
        state.creative = static_cast<int>((*tag)[AmmoBoxCreativeTag]) != 0;
    }
    if (tag->contains(AmmoBoxLevelTag, Tag::Int)) {
        state.level = model::ammobox::clampLevel(static_cast<int32_t>((*tag)[AmmoBoxLevelTag]));
    }
    if (tag->contains(AmmoBoxIdTag, Tag::String)) {
        std::string const raw = static_cast<std::string const&>((*tag)[AmmoBoxIdTag]);
        if (!model::ammobox::isEmptyAmmoId(raw)) {
            state.ammoId = raw;
        }
    }
    if (state.allTypeCreative || state.creative) {
        state.ammoCount = std::numeric_limits<int32_t>::max();
    } else if (tag->contains(AmmoBoxCountTag, Tag::Int)) {
        state.ammoCount = std::max<int32_t>(0, static_cast<int32_t>((*tag)[AmmoBoxCountTag]));
    }
    if (tag->contains(AmmoBoxColorTag, Tag::Int)) {
        state.color = static_cast<int32_t>((*tag)[AmmoBoxColorTag]) & 0xFFFFFF;
    }
    return state;
}

void writeAmmoBox(ItemStackBase& item, model::ammobox::AmmoBoxState const& state) {
    if (!isAmmoBoxItem(item)) {
        return;
    }
    auto tag = item.mUserData ? item.mUserData->clone() : std::make_unique<CompoundTag>();

    (*tag)[AmmoBoxLevelTag] = IntTag{model::ammobox::clampLevel(state.level)};

    if (state.allTypeCreative) {
        (*tag)[AmmoBoxAllTypeCreativeTag] = ByteTag{1};
        tag->erase(AmmoBoxCreativeTag);
    } else if (state.creative) {
        (*tag)[AmmoBoxCreativeTag] = ByteTag{1};
        tag->erase(AmmoBoxAllTypeCreativeTag);
    } else {
        tag->erase(AmmoBoxCreativeTag);
        tag->erase(AmmoBoxAllTypeCreativeTag);
    }

    if (state.allTypeCreative || model::ammobox::isEmptyAmmoId(state.ammoId)) {
        tag->erase(AmmoBoxIdTag);
        tag->erase(AmmoBoxCountTag);
    } else if (state.creative) {
        (*tag)[AmmoBoxIdTag]    = StringTag{state.ammoId};
        (*tag)[AmmoBoxCountTag] = IntTag{std::numeric_limits<int32_t>::max()};
    } else if (state.ammoCount <= 0) {
        tag->erase(AmmoBoxIdTag);
        (*tag)[AmmoBoxCountTag] = IntTag{0};
    } else {
        (*tag)[AmmoBoxIdTag]    = StringTag{state.ammoId};
        (*tag)[AmmoBoxCountTag] = IntTag{state.ammoCount};
    }

    if (state.color) {
        (*tag)[AmmoBoxColorTag] = IntTag{*state.color & 0xFFFFFF};
    } else {
        tag->erase(AmmoBoxColorTag);
    }

    item.setUserData(tag->empty() ? nullptr : std::move(tag));
}

ItemStack makeAmmoBoxStack(model::ammobox::AmmoBoxState const& state, int count) {
    ItemStack stack;
    stack.reinit(std::string(AmmoBoxItemName), std::max(1, count), 0);
    if (!stack.isNull()) {
        writeAmmoBox(stack, state);
    }
    return stack;
}

} // namespace tacz::nbt
