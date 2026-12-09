#include "block/TaczCraftingRecipes.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "ll/api/io/Logger.h"
#include "ll/api/memory/Hook.h"
#include "ll/api/service/Bedrock.h"
#include "ll/api/thread/ServerThreadExecutor.h"

#include "mc/deps/core/string/HashedString.h"
#include "mc/deps/nbt/CompoundTag.h"
#include "mc/deps/nbt/IntTag.h"
#include "mc/deps/nbt/StringTag.h"
#include "mc/network/packet/InventorySlotPacket.h"
#include "mc/network/packet/InventorySlotPacketPayload.h"
#include "mc/world/ContainerID.h"
#include "mc/world/PlayerUIContainer.h"
#include "mc/world/SimpleSparseContainer.h"
#include "mc/world/actor/Mob.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/actor/player/PlayerUISlot.h"
#include "mc/world/containers/ContainerEnumName.h"
#include "mc/world/containers/FullContainerName.h"
#include "mc/world/inventory/network/ItemStackNetResult.h"
#include "mc/world/inventory/network/ItemStackRequestActionHandler.h"
#include "mc/world/inventory/network/ItemStackRequestActionTransferBase.h"
#include "mc/world/inventory/network/ItemStackRequestSlotInfo.h"
#include "mc/world/inventory/network/crafting/CraftHandlerBase.h"
#include "mc/world/inventory/network/crafting/CraftHandlerCrafting.h"
#include "mc/world/inventory/network/crafting/ItemStackRequestActionCraftHandler.h"
#include "mc/world/item/Item.h"
#include "mc/world/item/ItemDescriptor.h"
#include "mc/world/item/ItemInstance.h"
#include "mc/world/item/ItemStack.h"
#include "mc/world/item/ItemStackBase.h"
#include "mc/world/item/ItemTag.h"
#include "mc/world/item/crafting/Recipe.h"
#include "mc/world/item/crafting/Recipes.h"
#include "mc/world/item/registry/ItemRegistry.h"
#include "mc/world/item/registry/ItemRegistryManager.h"
#include "mc/world/item/registry/ItemRegistryRef.h"
#include "mc/world/item/registry/TagUpdateToken.h"
#include "mc/world/level/Level.h"
#ifdef TACZ_CLIENT
#include "mc/client/gui/screens/controllers/ContainerScreenController.h"
#include "mc/client/gui/screens/controllers/CraftingScreenController.h"
#include "mc/world/containers/managers/controllers/ContainerManagerController.h"
#endif

#include "block/WorkbenchBlock.h"
#include "mod/TaczMod.h"
#include "model/AmmoStorage.h"
#include "model/TaczBlocks.h"

class BaseGameVersion;
class Experiments;
class ExternalRecipeStore;
class IAssetLoadWorkQueue;
class IEducationOptions;
class ItemStackRequestActionCraftBase;
class ResourcePackManager;

namespace tacz::block::crafting {
namespace {

static_assert(std::is_same_v<
              decltype(&Recipes::init),
              void (Recipes::*)(
                  ResourcePackManager&,
                  ExternalRecipeStore&,
                  IAssetLoadWorkQueue&,
                  BaseGameVersion const&,
                  Experiments const&,
                  IEducationOptions const&
              )>);
static_assert(std::is_same_v<decltype(&Recipes::clearRecipes), void (Recipes::*)()>);
#ifdef TACZ_CLIENT
static_assert(std::is_same_v<decltype(&Recipes::_addItemRecipe), void (Recipes::*)(std::unique_ptr<Recipe>)>);
#endif
static_assert(std::is_same_v<
              decltype(&CraftHandlerCrafting::$_handleCraftAction),
              ItemStackNetResult (CraftHandlerCrafting::*)(ItemStackRequestActionCraftBase const&)>);
static_assert(std::is_same_v<
              decltype(&CraftHandlerCrafting::$handleConsumedItem),
              ItemStackNetResult (CraftHandlerCrafting::*)(FullContainerName const&, uchar const, ItemStack const&)>);
static_assert(std::is_same_v<
              decltype(&ItemStackRequestActionHandler::_handleTransfer),
              ItemStackNetResult (
                  ItemStackRequestActionHandler::*
              )(ItemStackRequestActionTransferBase const&, bool const, bool const, bool const)>);
static_assert(std::is_same_v<
              decltype(&ItemStackRequestActionHandler::_handleRemove),
              ItemStackNetResult (ItemStackRequestActionHandler::*)(
                  ItemStackRequestActionTransferBase const&,
                  ItemStack&,
                  ItemStackRequestActionHandler::RemoveType
              )>);
#ifdef TACZ_CLIENT
static_assert(std::is_same_v<
              decltype(&ContainerScreenController::$_getVisualItemStackImpl),
              ItemStackBase const& (ContainerScreenController::*)(std::string const&, int) const>);
static_assert(std::is_same_v<
              decltype(&CraftingScreenController::$_getVisualItemStackImpl),
              ItemStackBase const& (CraftingScreenController::*)(std::string const&, int) const>);
static_assert(std::is_same_v<
              decltype(&ContainerScreenController::_getItemStack),
              ItemStack const& (ContainerScreenController::*)(std::string const&, int) const>);
static_assert(std::is_same_v<
              decltype(&ContainerManagerController::getContainerSize),
              int (ContainerManagerController::*)(std::string const&) const>);
#endif

ll::io::Logger& logger() { return TaczMod::getInstance().getSelf().getLogger(); }

bool isDynamicRecipeOutput(std::string_view itemName) {
    return model::blocks::isPegboardBlockName(itemName) || itemName == "tacz:ammo_box"
        || model::blocks::isAmmoStorageBlockName(itemName)
        || itemName == "tacz:workbench_a" || itemName == "tacz:workbench_c";
}

std::optional<int> readIntTag(CompoundTag const* tag, std::string_view key) {
    if (!tag || !tag->contains(key, Tag::Int)) return std::nullopt;
    return static_cast<int>((*tag)[key]);
}

std::unique_ptr<CompoundTag> buildCraftedUserData(
    ItemStackBase const&                 outputBase,
    std::span<ItemStackBase const* const> inputs
) {
    if (outputBase.isNull() || inputs.empty()) return nullptr;
    std::string const outName = outputBase.getTypeName();

    if (model::blocks::isPegboardBlockName(outName)) {
        ItemStackBase const* sourcePegboard = nullptr;
        int                  pegboardCount  = 0;
        std::vector<int>     dyeRgbs;
        for (ItemStackBase const* in : inputs) {
            if (!in || in->isNull()) continue;
            std::string const inName = in->getTypeName();
            if (inName == outName) {
                sourcePegboard = in;
                ++pegboardCount;
            } else if (auto dye = model::blocks::dyeColorFromItemName(inName)) {
                dyeRgbs.push_back(*dye);
            }
        }
        if (pegboardCount != 1 || dyeRgbs.empty() || !sourcePegboard) return nullptr;
        auto const baseColor = readIntTag(sourcePegboard->mUserData.get(), workbench::PegboardColorNbtKey);
        auto const mixed     = model::blocks::mixDyeColors(
            baseColor ? std::optional<int>(*baseColor & 0xFFFFFF) : std::nullopt,
            dyeRgbs
        );
        if (!mixed) return nullptr;
        auto tag = sourcePegboard->mUserData ? sourcePegboard->mUserData->clone() : std::make_unique<CompoundTag>();
        (*tag)[workbench::PegboardColorNbtKey] = IntTag{*mixed & 0xFFFFFF};
        return tag;
    }

    if (outName == "tacz:ammo_box") {
        ItemStackBase const* sourceBox  = nullptr;
        int                  boxCount   = 0;
        std::vector<int>     dyeRgbs;
        bool                 hasIron    = false;
        bool                 hasGold    = false;
        bool                 hasDiamond = false;
        for (ItemStackBase const* in : inputs) {
            if (!in || in->isNull()) continue;
            std::string const inName = in->getTypeName();
            if (inName == "tacz:ammo_box") {
                sourceBox = in;
                ++boxCount;
            } else if (auto dye = model::blocks::dyeColorFromItemName(inName)) {
                dyeRgbs.push_back(*dye);
            } else if (inName == "minecraft:iron_ingot") {
                hasIron = true;
            } else if (inName == "minecraft:gold_ingot") {
                hasGold = true;
            } else if (inName == "minecraft:diamond") {
                hasDiamond = true;
            }
        }
        if (boxCount == 1 && !dyeRgbs.empty() && sourceBox) {
            auto const baseColor = readIntTag(sourceBox->mUserData.get(), AmmoBoxColorNbtKey);
            auto const mixed     = model::blocks::mixDyeColors(
                baseColor ? std::optional<int>(*baseColor & 0xFFFFFF) : std::nullopt,
                dyeRgbs
            );
            if (!mixed) return nullptr;
            auto tag = sourceBox->mUserData ? sourceBox->mUserData->clone() : std::make_unique<CompoundTag>();
            (*tag)[AmmoBoxColorNbtKey] = IntTag{*mixed & 0xFFFFFF};
            return tag;
        }
        if (boxCount == 0 && (hasIron || hasGold || hasDiamond)) {
            int const level = hasDiamond ? 2 : (hasGold ? 1 : 0);
            auto tag        = outputBase.mUserData ? outputBase.mUserData->clone() : std::make_unique<CompoundTag>();
            (*tag)[AmmoBoxLevelNbtKey] = IntTag{level};
            return tag;
        }
        return nullptr;
    }

    if (model::blocks::isAmmoStorageBlockName(outName)) {
        ItemStackBase const* sourceStorage = nullptr;
        for (ItemStackBase const* in : inputs) {
            if (!in || in->isNull()) continue;
            if (model::blocks::isAmmoStorageBlockName(in->getTypeName())) {
                sourceStorage = in;
                break;
            }
        }
        if (!sourceStorage || !sourceStorage->mUserData) return nullptr;
        auto tag = sourceStorage->mUserData->clone();
        if (tag->contains(workbench::AmmoStorageNbtKey, Tag::String)) {
            std::string const& rawJson = static_cast<std::string const&>((*tag)[workbench::AmmoStorageNbtKey]);
            int const          newCap  = model::blocks::ammoStorageCapacityStacks(outName);
            if (auto state = model::ammostorage::decodeJson(rawJson, newCap); state && !state->entries.empty()) {
                (*tag)[workbench::AmmoStorageNbtKey] = StringTag{model::ammostorage::encodeJson(*state)};
            } else {
                tag->erase(workbench::AmmoStorageNbtKey);
            }
        }
        return tag->empty() ? nullptr : std::move(tag);
    }

    if (outName == "tacz:workbench_a" || outName == "tacz:workbench_c") {
        auto tag = outputBase.mUserData ? outputBase.mUserData->clone() : std::make_unique<CompoundTag>();
        if (!tag->contains("BlockId", Tag::String)) {
            (*tag)["BlockId"] = StringTag{std::string_view(
                outName == "tacz:workbench_a" ? "tacz:ammo_workbench" : "tacz:attachment_workbench"
            )};
        }
        return tag;
    }

    return nullptr;
}

struct ConsumedSlotEntry {
    ContainerEnumName   container{};
    std::optional<uint> dynamicId;
    uchar               slot = 0;
    ItemStack           stack;
};

constexpr int CreatedOutputSlot = 50;

std::mutex                                                                        dyeTagMutex;
std::mutex                                                                        consumedMutex;
std::unordered_map<ItemStackRequestActionHandler const*, std::vector<ConsumedSlotEntry>> consumedByHandler;

ItemStackRequestActionHandler const* actionHandlerOf(CraftHandlerCrafting& craftHandler) {
    auto& craftReq = static_cast<ItemStackRequestActionCraftHandler&>(craftHandler.mCraftRequestHandler);
    return &static_cast<ItemStackRequestActionHandler&>(craftReq.mRequestActionHandler);
}

void clearConsumedForHandler(ItemStackRequestActionHandler const* handler) {
    std::lock_guard lock(consumedMutex);
    consumedByHandler.erase(handler);
}

std::vector<ItemStack> recordAndSnapshotConsumed(
    ItemStackRequestActionHandler const* handler,
    FullContainerName const&             openContainerNetId,
    uchar                                slot,
    ItemStack const&                     consumedItem
) {
    std::lock_guard lock(consumedMutex);
    if (consumedByHandler.size() > 256) {
        consumedByHandler.clear();
    }
    auto& entries = consumedByHandler[handler];
    if (!consumedItem.isNull() && entries.size() < 64) {
        ContainerEnumName const   cName = openContainerNetId.mName;
        std::optional<uint> const dynId = openContainerNetId.mDynamicId.get();
        entries.push_back(ConsumedSlotEntry{cName, dynId, slot, consumedItem});
    }
    std::vector<ItemStack> snapshot;
    snapshot.reserve(entries.size());
    for (auto const& e : entries) {
        snapshot.push_back(e.stack);
    }
    return snapshot;
}

std::vector<ItemStack> takeConsumedSnapshot(ItemStackRequestActionHandler const* handler) {
    std::lock_guard        lock(consumedMutex);
    std::vector<ItemStack> snapshot;
    auto                   it = consumedByHandler.find(handler);
    if (it == consumedByHandler.end()) return snapshot;
    snapshot.reserve(it->second.size());
    for (auto const& e : it->second) {
        snapshot.push_back(e.stack);
    }
    consumedByHandler.erase(it);
    return snapshot;
}

bool applyPendingSnapshotToCreatedOutput(
    ItemStackRequestActionHandler& handler,
    FullContainerName const&       srcContainerName,
    uchar                          srcSlot
) {
    if (srcContainerName.mName != ContainerEnumName::CreatedOutputContainer) return false;
    auto const snapshot = takeConsumedSnapshot(&handler);
    if (snapshot.empty()) return false;

    auto container = handler._getOrInitSparseContainer(srcContainerName);
    if (!container) return false;
    ItemStack const& cur = container->getItem(srcSlot);
    if (cur.isNull() || !isDynamicRecipeOutput(cur.getTypeName())) return false;

    std::vector<ItemStackBase const*> inputPtrs;
    inputPtrs.reserve(snapshot.size());
    for (auto const& s : snapshot) {
        inputPtrs.push_back(&s);
    }
    if (auto tag = buildCraftedUserData(cur, inputPtrs)) {
        ItemStack updated(cur);
        updated.setUserData(std::move(tag));
        container->setItem(srcSlot, updated);
        return true;
    }
    return false;
}

thread_local bool inRegisterDyeTags = false;

LL_TYPE_INSTANCE_HOOK(
    ItemDescriptorTagCtorHook,
    ll::memory::HookPriority::Normal,
    ItemDescriptor,
    static_cast<void* (ItemDescriptor::*)(ItemTag const&)>(&ItemDescriptor::$ctor),
    void*,
    ItemTag const& itemTag
) {
    if (!inRegisterDyeTags && std::string_view(itemTag.mStr) == "tacz:dye") {
        registerDyeTags();
    }
    return origin(itemTag);
}

LL_TYPE_INSTANCE_HOOK(
    ItemRegistryLookupByTagHook,
    ll::memory::HookPriority::Normal,
    ItemRegistryRef,
    static_cast<std::unordered_set<Item const*> (ItemRegistryRef::*)(ItemTag const&) const>(&ItemRegistryRef::lookupByTag),
    std::unordered_set<Item const*>,
    ItemTag const& tag
) {
    if (!inRegisterDyeTags && std::string_view(tag.mStr) == "tacz:dye") {
        registerDyeTags();
    }
    return origin(tag);
}

LL_TYPE_INSTANCE_HOOK(
    RecipesInitHook,
    ll::memory::HookPriority::Normal,
    Recipes,
    &Recipes::init,
    void,
    ResourcePackManager&     resourcePackManager,
    ExternalRecipeStore&     recipeStorage,
    IAssetLoadWorkQueue&     queue,
    BaseGameVersion const&   baseGameVersion,
    Experiments const&       experiments,
    IEducationOptions const& educationOptions
) {
    registerDyeTags();
    origin(resourcePackManager, recipeStorage, queue, baseGameVersion, experiments, educationOptions);
}

LL_TYPE_INSTANCE_HOOK(
    RecipesClearHook,
    ll::memory::HookPriority::Normal,
    Recipes,
    &Recipes::clearRecipes,
    void
) {
    origin();
    registerDyeTags();
}

#ifdef TACZ_CLIENT
LL_TYPE_INSTANCE_HOOK(
    ClientAddItemRecipeHook,
    ll::memory::HookPriority::Normal,
    Recipes,
    &Recipes::_addItemRecipe,
    void,
    std::unique_ptr<Recipe> recipe
) {
    registerDyeTags();
    if (recipe) {
        std::string const& rid = recipe->mRecipeId.get();
        if (rid.find("_dye_") != std::string::npos) {
            bool        allValid = true;
            auto const& ings     = recipe->mMyIngredients.get();
            for (auto const& ing : ings) {
                if (!ing.isValid(true)) {
                    allValid = false;
                    break;
                }
            }
            if (!allValid) {
                logger().warn("[crafting-nbt] client recipe {} has invalid ingredient(s) count={}", rid, ings.size());
            }
        }
    }
    origin(std::move(recipe));
}
#endif

LL_TYPE_INSTANCE_HOOK(
    CraftHandleActionHook,
    ll::memory::HookPriority::Normal,
    CraftHandlerCrafting,
    &CraftHandlerCrafting::$_handleCraftAction,
    ItemStackNetResult,
    ItemStackRequestActionCraftBase const& requestAction
) {
    auto const* actionHandler = actionHandlerOf(*this);
    clearConsumedForHandler(actionHandler);
    ItemStackNetResult const res = origin(requestAction);
    if (res != ItemStackNetResult::Success) {
        clearConsumedForHandler(actionHandler);
    }
    return res;
}

LL_TYPE_INSTANCE_HOOK(
    CraftHandleConsumedItemHook,
    ll::memory::HookPriority::Normal,
    CraftHandlerCrafting,
    &CraftHandlerCrafting::$handleConsumedItem,
    ItemStackNetResult,
    FullContainerName const& openContainerNetId,
    uchar const                slot,
    ItemStack const&         consumedItem
) {
    ItemStackNetResult const res = origin(openContainerNetId, slot, consumedItem);
    if (res != ItemStackNetResult::Success) return res;

    auto const snapshot = recordAndSnapshotConsumed(actionHandlerOf(*this), openContainerNetId, slot, consumedItem);
    if (snapshot.empty()) return res;

    std::vector<ItemStackBase const*> inputPtrs;
    inputPtrs.reserve(snapshot.size());
    for (auto const& s : snapshot) {
        inputPtrs.push_back(&s);
    }

    auto& reqHandler = static_cast<ItemStackRequestActionCraftHandler&>(this->mCraftRequestHandler);
    if (auto container = reqHandler.mCreatedOutputSparseContainer.get()) {
        ItemStack const& cur = container->getItem(CreatedOutputSlot);
        if (!cur.isNull() && isDynamicRecipeOutput(cur.getTypeName())) {
            if (auto tag = buildCraftedUserData(cur, inputPtrs)) {
                ItemStack updated(cur);
                updated.setUserData(std::move(tag));
                container->setItem(CreatedOutputSlot, updated);
            }
        }
    }
    for (auto& [inst, count] : reqHandler.mCraftResults.get()) {
        (void)count;
        if (inst.isNull() || !isDynamicRecipeOutput(inst.getTypeName())) continue;
        if (auto tag = buildCraftedUserData(inst, inputPtrs)) {
            inst.setUserData(std::move(tag));
        }
    }
    return res;
}

LL_TYPE_INSTANCE_HOOK(
    ActionHandlerTransferHook,
    ll::memory::HookPriority::Normal,
    ItemStackRequestActionHandler,
    &ItemStackRequestActionHandler::_handleTransfer,
    ItemStackNetResult,
    ItemStackRequestActionTransferBase const& requestAction,
    bool const                                isSrcHintSlot,
    bool const                                isDstHintSlot,
    bool const                                isSwap
) {
    bool const applied =
        applyPendingSnapshotToCreatedOutput(*this, requestAction.mSrc->mFullContainerName, requestAction.mSrc->mSlot);
    ItemStackNetResult const res = origin(requestAction, isSrcHintSlot, isDstHintSlot, isSwap);
    if (applied && res == ItemStackNetResult::Success) {
        Player& player = this->mPlayer;
        if (!player.isClientSide()) {
            auto const uid = player.getOrCreateUniqueID();
            ll::thread::ServerThreadExecutor::getDefault().execute([uid] {
                auto level = ll::service::getLevel();
                if (!level) return;
                auto* actor = level->fetchEntity(uid, false);
                if (!actor || !actor->isPlayer() || !actor->isAlive()) return;
                auto* p = static_cast<Player*>(actor);
                InventorySlotPacket cursorPkt{InventorySlotPacketPayload{
                    ContainerID::PlayerOnlyUi,
                    static_cast<int>(PlayerUISlot::CursorSelected),
                    p->mPlayerUIContainer->getItem(static_cast<int>(PlayerUISlot::CursorSelected)),
                }};
                p->sendNetworkPacket(cursorPkt);
                static_cast<Mob*>(p)->sendInventory(false);
            });
        }
    }
    return res;
}

LL_TYPE_INSTANCE_HOOK(
    ActionHandlerRemoveHook,
    ll::memory::HookPriority::Normal,
    ItemStackRequestActionHandler,
    &ItemStackRequestActionHandler::_handleRemove,
    ItemStackNetResult,
    ItemStackRequestActionTransferBase const& requestAction,
    ItemStack&                                removedItem,
    ItemStackRequestActionHandler::RemoveType removeType
) {
    applyPendingSnapshotToCreatedOutput(*this, requestAction.mSrc->mFullContainerName, requestAction.mSrc->mSlot);
    return origin(requestAction, removedItem, removeType);
}

#ifdef TACZ_CLIENT
thread_local int       visualItemStackDepth = 0;
thread_local ItemStack visualPreviewStack{};

ItemStackBase const& applyCraftingVisualPreview(
    ContainerScreenController const& controller,
    ItemStackBase const&             base,
    std::string const&               collectionName
) {
    if (base.isNull()) return base;
    if (collectionName != "created_item_output" && collectionName != "crafting_output_items") return base;
    if (!isDynamicRecipeOutput(base.getTypeName())) return base;

    int const gridSize = controller.mContainerManagerController
                         ? std::clamp(controller.mContainerManagerController->getContainerSize("crafting_input_items"), 0, 9)
                         : 0;
    if (gridSize <= 0) return base;

    std::vector<ItemStackBase const*> inputs;
    inputs.reserve(static_cast<size_t>(gridSize));
    for (int i = 0; i < gridSize; ++i) {
        ItemStack const& slotStack = controller._getItemStack("crafting_input_items", i);
        if (!slotStack.isNull()) {
            inputs.push_back(&slotStack);
        }
    }
    if (inputs.empty()) return base;

    auto tag = buildCraftedUserData(base, inputs);
    if (!tag) return base;

    visualPreviewStack.reinit(
        base.getTypeName(),
        std::max(1, static_cast<int>(base.mCount)),
        static_cast<int>(base.getAuxValue())
    );
    visualPreviewStack.setUserData(std::move(tag));
    return visualPreviewStack;
}

LL_TYPE_INSTANCE_HOOK(
    ContainerVisualItemStackHook,
    ll::memory::HookPriority::Normal,
    ContainerScreenController,
    &ContainerScreenController::$_getVisualItemStackImpl,
    ItemStackBase const&,
    std::string const& collectionName,
    int                collectionIndex
) {
    struct DepthGuard {
        int& depth;
        ~DepthGuard() { --depth; }
    } const guard{visualItemStackDepth};
    ++visualItemStackDepth;

    ItemStackBase const& base = origin(collectionName, collectionIndex);
    if (visualItemStackDepth != 1) return base;
    return applyCraftingVisualPreview(*this, base, collectionName);
}

LL_TYPE_INSTANCE_HOOK(
    CraftingVisualItemStackHook,
    ll::memory::HookPriority::Normal,
    CraftingScreenController,
    &CraftingScreenController::$_getVisualItemStackImpl,
    ItemStackBase const&,
    std::string const& collectionName,
    int                collectionIndex
) {
    struct DepthGuard {
        int& depth;
        ~DepthGuard() { --depth; }
    } const guard{visualItemStackDepth};
    ++visualItemStackDepth;

    ItemStackBase const& base = origin(collectionName, collectionIndex);
    if (visualItemStackDepth != 1) return base;
    return applyCraftingVisualPreview(*this, base, collectionName);
}
#endif

bool tagCtorHooked               = false;
bool lookupByTagHooked           = false;
bool recipesInitHooked           = false;
bool recipesClearHooked          = false;
bool handleCraftActionHooked     = false;
bool handleConsumedItemHooked    = false;
bool actionTransferHooked        = false;
bool actionRemoveHooked          = false;
#ifdef TACZ_CLIENT
bool clientAddRecipeHooked = false;
bool containerVisualHooked = false;
bool craftingVisualHooked  = false;
#endif

} // namespace

void registerDyeTags() {
    static constexpr std::array<std::string_view, 16> kStandardDyes{{
        "minecraft:white_dye",
        "minecraft:orange_dye",
        "minecraft:magenta_dye",
        "minecraft:light_blue_dye",
        "minecraft:yellow_dye",
        "minecraft:lime_dye",
        "minecraft:pink_dye",
        "minecraft:gray_dye",
        "minecraft:light_gray_dye",
        "minecraft:cyan_dye",
        "minecraft:purple_dye",
        "minecraft:blue_dye",
        "minecraft:brown_dye",
        "minecraft:green_dye",
        "minecraft:red_dye",
        "minecraft:black_dye",
    }};

    if (inRegisterDyeTags) return;
    struct ReentryGuard {
        bool& flag;
        explicit ReentryGuard(bool& f) : flag(f) { flag = true; }
        ~ReentryGuard() { flag = false; }
    } const guard{inRegisterDyeTags};

    auto reg    = ItemRegistryManager::getItemRegistry();
    auto locked = reg.mWeakRegistry.lock();
    if (!locked) return;

    HashedString const tagName{"tacz:dye"};
    ItemTag const      itemTag{tagName};

    std::lock_guard lock(dyeTagMutex);
    {
        WeakPtr<Item> redWeak = reg.lookupByName(HashedString{"minecraft:red_dye"});
        if (!redWeak.expired() && redWeak.get() && redWeak.get()->hasTag(itemTag)
            && !reg.lookupByTag(itemTag).empty()) {
            return;
        }
    }

    auto   token       = reg.allowTagUpdate();
    size_t taggedCount = 0;
    for (std::string_view dyeName : kStandardDyes) {
        WeakPtr<Item> itemWeak = reg.lookupByName(HashedString{dyeName});
        if (itemWeak.expired() || !itemWeak.get()) continue;
        Item* item = const_cast<Item*>(itemWeak.get());
        if (!item->hasTag(itemTag)) {
            item->addTag(tagName);
        }
        reg.addItemToTagMap(*item);
        ++taggedCount;
    }
    if (taggedCount > 0) {
        logger().info("[crafting-nbt] registerDyeTags tagged {}/{} dyes with tacz:dye", taggedCount, kStandardDyes.size());
    }
}

void load() {
    if (!tagCtorHooked) tagCtorHooked = ItemDescriptorTagCtorHook::hook() == 0;
    if (!lookupByTagHooked) lookupByTagHooked = ItemRegistryLookupByTagHook::hook() == 0;
    if (!recipesInitHooked) recipesInitHooked = RecipesInitHook::hook() == 0;
    if (!recipesClearHooked) recipesClearHooked = RecipesClearHook::hook() == 0;
#ifdef TACZ_CLIENT
    if (!clientAddRecipeHooked) clientAddRecipeHooked = ClientAddItemRecipeHook::hook() == 0;
    logger().info(
        "[crafting-nbt] load tagCtor={} lookupByTag={} recipesInit={} recipesClear={} addRecipe={}",
        tagCtorHooked,
        lookupByTagHooked,
        recipesInitHooked,
        recipesClearHooked,
        clientAddRecipeHooked
    );
#else
    logger().info(
        "[crafting-nbt] load tagCtor={} lookupByTag={} recipesInit={} recipesClear={}",
        tagCtorHooked,
        lookupByTagHooked,
        recipesInitHooked,
        recipesClearHooked
    );
#endif
}

void unload() {
#ifdef TACZ_CLIENT
    if (clientAddRecipeHooked) {
        ClientAddItemRecipeHook::unhook();
        clientAddRecipeHooked = false;
    }
#endif
    if (recipesClearHooked) {
        RecipesClearHook::unhook();
        recipesClearHooked = false;
    }
    if (recipesInitHooked) {
        RecipesInitHook::unhook();
        recipesInitHooked = false;
    }
    if (lookupByTagHooked) {
        ItemRegistryLookupByTagHook::unhook();
        lookupByTagHooked = false;
    }
    if (tagCtorHooked) {
        ItemDescriptorTagCtorHook::unhook();
        tagCtorHooked = false;
    }
}

void enable() {
    load();
    registerDyeTags();
    if (!handleCraftActionHooked) handleCraftActionHooked = CraftHandleActionHook::hook() == 0;
    if (!handleConsumedItemHooked) handleConsumedItemHooked = CraftHandleConsumedItemHook::hook() == 0;
    if (!actionTransferHooked) actionTransferHooked = ActionHandlerTransferHook::hook() == 0;
    if (!actionRemoveHooked) actionRemoveHooked = ActionHandlerRemoveHook::hook() == 0;
#ifdef TACZ_CLIENT
    if (!containerVisualHooked) containerVisualHooked = ContainerVisualItemStackHook::hook() == 0;
    if (!craftingVisualHooked) craftingVisualHooked = CraftingVisualItemStackHook::hook() == 0;
    logger().info(
        "[crafting-nbt] enable recipesInit={} craftAction={} consumedItem={} transfer={} remove={} containerVisual={} craftingVisual={}",
        recipesInitHooked,
        handleCraftActionHooked,
        handleConsumedItemHooked,
        actionTransferHooked,
        actionRemoveHooked,
        containerVisualHooked,
        craftingVisualHooked
    );
#else
    logger().info(
        "[crafting-nbt] enable recipesInit={} craftAction={} consumedItem={} transfer={} remove={}",
        recipesInitHooked,
        handleCraftActionHooked,
        handleConsumedItemHooked,
        actionTransferHooked,
        actionRemoveHooked
    );
#endif
}

void disable() {
#ifdef TACZ_CLIENT
    if (craftingVisualHooked) {
        CraftingVisualItemStackHook::unhook();
        craftingVisualHooked = false;
    }
    if (containerVisualHooked) {
        ContainerVisualItemStackHook::unhook();
        containerVisualHooked = false;
    }
#endif
    if (actionRemoveHooked) {
        ActionHandlerRemoveHook::unhook();
        actionRemoveHooked = false;
    }
    if (actionTransferHooked) {
        ActionHandlerTransferHook::unhook();
        actionTransferHooked = false;
    }
    if (handleConsumedItemHooked) {
        CraftHandleConsumedItemHook::unhook();
        handleConsumedItemHooked = false;
    }
    if (handleCraftActionHooked) {
        CraftHandleActionHook::unhook();
        handleCraftActionHooked = false;
    }
    unload();
    std::lock_guard lock(consumedMutex);
    consumedByHandler.clear();
}

} // namespace tacz::block::crafting
