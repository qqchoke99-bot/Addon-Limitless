#include "client/gameplay/AmmoBoxContainerHook.h"

#include <optional>
#include <string>
#include <string_view>
#include <type_traits>

#include "ll/api/memory/Hook.h"
#include "ll/api/service/TargetedBedrock.h"

#include "mc/client/game/ClientInstance.h"
#include "mc/client/game/IClientInstance.h"
#include "mc/client/gui/screens/controllers/ContainerScreenController.h"
#include "mc/client/gui/screens/controllers/CraftingScreenController.h"
#include "mc/client/gui/screens/controllers/FurnaceScreenController.h"
#include "mc/client/player/LocalPlayer.h"
#include "mc/world/actor/player/Inventory.h"
#include "mc/world/containers/ContainerEnumName.h"
#include "mc/world/containers/ContainerFactory.h"
#include "mc/world/containers/FullContainerName.h"
#include "mc/world/containers/SlotData.h"
#include "mc/world/containers/managers/controllers/ContainerManagerController.h"
#include "mc/world/item/ItemStack.h"

#include "client/gameplay/ClientShooter.h"
#include "mod/TaczMod.h"
#include "model/AmmoBox.h"
#include "nbt/AmmoBoxItem.h"
#include "nbt/AmmoItem.h"
#include "net/AmmoStoragePackets.h"
#include "pack/PackItems.h"

namespace tacz::client::ammobox {
namespace {

auto& logger() { return TaczMod::getInstance().getSelf().getLogger(); }

std::optional<int> resolvePlayerSlot(std::string_view collectionName, int index) {
    if (collectionName == "hotbar_items") {
        if (index >= 0 && index < 9) return index;
        return std::nullopt;
    }
    if (collectionName == "inventory_items") {
        if (index >= 0 && index < 27) return 9 + index;
        return std::nullopt;
    }
    if (collectionName == "combined_hotbar_and_inventory_items") {
        if (index >= 0 && index < 36) return index;
        return std::nullopt;
    }
    return std::nullopt;
}

using PlaceOneFn         = void (ContainerScreenController::*)(std::string const&, int);
using CraftingPlaceOneFn = void (CraftingScreenController::*)(std::string const&, int);
using FurnacePlaceOneFn  = void (FurnaceScreenController::*)(std::string const&, int);
static_assert(std::is_same_v<decltype(&ContainerScreenController::$_handlePlaceOne), PlaceOneFn>);
static_assert(std::is_same_v<decltype(&CraftingScreenController::$_handlePlaceOne), CraftingPlaceOneFn>);
static_assert(std::is_same_v<decltype(&FurnaceScreenController::$_handlePlaceOne), FurnacePlaceOneFn>);

bool tryHandlePlaceOne(ContainerScreenController& controller, std::string const& collectionName, int index) {
    if (!shooter::worldToken()) return false;
    auto ci = ll::service::getClientInstance();
    if (!ci || !shooter::ownsClient(&*ci)) return false;
    auto* player = ci->getLocalPlayer();
    if (!player || !player->isAlive() || player->isDead() || player->isSpectator()) return false;

    auto const& cursorSlot = ContainerScreenController::mCursorSlotData();
    ItemStack const* cursorPtr =
        &controller._getItemStack(cursorSlot.mCollectionName.get(), cursorSlot.mCollectionIndex);
    if (cursorPtr->isNull() && cursorSlot.mCollectionName.get() != "cursor_items") {
        cursorPtr = &controller._getItemStack("cursor_items", 0);
    }
    auto box = nbt::readAmmoBox(*cursorPtr);
    if (!box) return false;

    int     slotArg       = -1;
    uint8_t containerEnum = 0;
    if (auto playerSlot = resolvePlayerSlot(collectionName, index)) {
        if (*playerSlot >= player->getInventory().getContainerSize()) return false;
        slotArg = *playerSlot;
    } else {
        auto mgr = controller.mContainerManagerController.get();
        if (!mgr || !mgr->hasContainerController(collectionName)) return false;
        int const contSize = mgr->getContainerSize(collectionName);
        if (index < 0 || index >= contSize) return false;
        auto const fullName = ContainerFactory::getContainerEnumName(collectionName);
        if (fullName.mDynamicId->has_value()) return false;
        switch (fullName.mName) {
        case ContainerEnumName::LevelEntityContainer:
        case ContainerEnumName::ShulkerBoxContainer:
        case ContainerEnumName::BarrelContainer:
        case ContainerEnumName::CrafterLevelEntityContainer:
            slotArg       = index;
            containerEnum = static_cast<uint8_t>(fullName.mName);
            break;
        default:
            return false;
        }
    }

    ItemStack const& targetItem = controller._getItemStack(collectionName, index);
    bool const       emptyExtract = targetItem.isNull() && model::ammobox::canExtractToEmptySlot(*box);
    auto const       slotAmmoId   = nbt::readAmmoId(targetItem);
    bool const       ammoDeposit =
        !targetItem.isNull() && targetItem.getTypeName() == pack::itemType(pack::ItemKind::Ammo)
        && slotAmmoId.has_value() && !box->allTypeCreative;

    if (!emptyExtract && !ammoDeposit) return false;

    if (net::AmmoBoxSlotActionPacket::canSendToServer()) {
        net::AmmoBoxSlotActionPacket{slotArg, containerEnum}.sendToServer();
    }
    return true;
}

LL_TYPE_INSTANCE_HOOK(
    AmmoBoxPlaceOneHook,
    ll::memory::HookPriority::Normal,
    ContainerScreenController,
    &ContainerScreenController::$_handlePlaceOne,
    void,
    std::string const& collectionName,
    int                index
) {
    if (!tryHandlePlaceOne(*this, collectionName, index)) {
        origin(collectionName, index);
    }
}

LL_TYPE_INSTANCE_HOOK(
    AmmoBoxCraftingPlaceOneHook,
    ll::memory::HookPriority::Normal,
    CraftingScreenController,
    &CraftingScreenController::$_handlePlaceOne,
    void,
    std::string const& collectionName,
    int                index
) {
    if (!tryHandlePlaceOne(*this, collectionName, index)) {
        origin(collectionName, index);
    }
}

LL_TYPE_INSTANCE_HOOK(
    AmmoBoxFurnacePlaceOneHook,
    ll::memory::HookPriority::Normal,
    FurnaceScreenController,
    &FurnaceScreenController::$_handlePlaceOne,
    void,
    std::string const& collectionName,
    int                index
) {
    if (!tryHandlePlaceOne(*this, collectionName, index)) {
        origin(collectionName, index);
    }
}

bool placeOneHooked         = false;
bool craftingPlaceOneHooked = false;
bool furnacePlaceOneHooked  = false;

} // namespace

void enable() {
    if (!placeOneHooked) {
        placeOneHooked = AmmoBoxPlaceOneHook::hook() == 0;
    }
    if (!craftingPlaceOneHooked) {
        craftingPlaceOneHooked = AmmoBoxCraftingPlaceOneHook::hook() == 0;
    }
    if (!furnacePlaceOneHooked) {
        furnacePlaceOneHooked = AmmoBoxFurnacePlaceOneHook::hook() == 0;
    }
    logger().info(
        "[ammo-box] container right-click hooks: container={} crafting={} furnace={}",
        placeOneHooked,
        craftingPlaceOneHooked,
        furnacePlaceOneHooked
    );
}

void disable() {
    if (furnacePlaceOneHooked) {
        AmmoBoxFurnacePlaceOneHook::unhook();
        furnacePlaceOneHooked = false;
    }
    if (craftingPlaceOneHooked) {
        AmmoBoxCraftingPlaceOneHook::unhook();
        craftingPlaceOneHooked = false;
    }
    if (placeOneHooked) {
        AmmoBoxPlaceOneHook::unhook();
        placeOneHooked = false;
    }
}

} // namespace tacz::client::ammobox
