#pragma once

#include <optional>
#include <string_view>

#include "mc/world/item/HandSlot.h"
#include "pack/ResourceId.h"

class Actor;
class Block;
class BlockActor;
class BlockPos;
class BlockSource;
class Player;

namespace tacz::block::workbench {

inline constexpr std::string_view WorkbenchSherdPrefix = "tacz_wb:";
inline constexpr std::string_view PegboardColorNbtKey  = "TaczPegboardColor";
inline constexpr std::string_view AmmoStorageNbtKey    = "TaczAmmoStorage";

using ServerInteractHandler              = void (*)(Player&, BlockPos const&, Block const&);
using ServerStatueInteractHandler        = void (*)(Player&, BlockPos const&, Block const&, HandSlot);
using ServerSuppressUseItemChecker       = bool (*)(Player const&);
using ServerSlotUseHandler               = void (*)(Player&, BlockPos const&, Block const&, std::optional<int> slot, HandSlot);
using ServerSlotDestroyHandler           = bool (*)(Player&, BlockPos const&, Block const&, int slot);
using ServerAmmoStorageUseHandler      = void (*)(Player&, BlockPos const&, Block const&, HandSlot);
using ServerAmmoStorageComparatorHandler = std::optional<int> (*)(BlockSource&, BlockPos const&, Block const&);
using ServerTargetActorLoadHandler       = void (*)(BlockPos const&, BlockActor const&);

void load();
void enable();
void disable();
bool isShiftInputHeld(Actor const& actor);
void setServerInteractHandler(ServerInteractHandler handler);
void setServerStatueInteractHandler(ServerStatueInteractHandler handler);
void setServerSuppressUseItemChecker(ServerSuppressUseItemChecker checker);
void setServerPegboardHandlers(ServerSlotUseHandler useFn, ServerSlotDestroyHandler destroyFn);
void setServerDisplayCaseHandlers(ServerSlotUseHandler useFn, ServerSlotDestroyHandler destroyFn);
void setServerAmmoStorageHandlers(ServerAmmoStorageUseHandler useFn, ServerAmmoStorageComparatorHandler compFn);
void setServerTargetActorLoadHandler(ServerTargetActorLoadHandler loadFn);

void applyPackIdToWorkbenchActor(BlockActor& actor, pack::ResourceId const& packId);
std::optional<pack::ResourceId> readPackIdFromWorkbenchActor(BlockActor const& actor);
void registerPendingWorkbenchActorPackId(
    BlockPos const&         pos,
    std::string_view        blockName,
    pack::ResourceId const& packId
);
std::optional<pack::ResourceId> lookupPendingWorkbenchActorPackId(BlockPos const& pos, std::string_view blockName);
void                            registerPredictedPegboardColor(BlockPos const& pos, int rgbColor);
std::optional<int>              lookupPredictedPegboardColor(BlockPos const& pos);
void                            clearPredictedPegboardColor(BlockPos const& pos);

} // namespace tacz::block::workbench
