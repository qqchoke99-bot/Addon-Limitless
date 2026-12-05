#include "server/TaczBlocks.h"
#include "config/RuntimeConfig.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <deque>
#include <exception>
#include <map>
#include <mutex>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <fmt/format.h>

#include "ll/api/event/EventBus.h"
#include "ll/api/event/ListenerBase.h"
#include "ll/api/event/entity/ActorHurtEvent.h"
#include "ll/api/event/player/PlayerAttackEvent.h"
#include "ll/api/event/player/PlayerDestroyBlockEvent.h"
#include "ll/api/event/player/PlayerDisconnectEvent.h"
#include "ll/api/event/player/PlayerInteractBlockEvent.h"
#include "ll/api/event/player/PlayerPlaceBlockEvent.h"
#include "ll/api/event/player/PlayerUseItemEvent.h"
#include "ll/api/event/world/BlockChangedEvent.h"
#include "ll/api/io/Logger.h"
#include "ll/api/memory/Hook.h"
#include "ll/api/network/packet/Packet.h"
#include "ll/api/service/Bedrock.h"
#include "ll/api/thread/ServerThreadExecutor.h"

#include "mc/deps/core/math/Vec2.h"
#include "mc/deps/core/math/Vec3.h"
#include "mc/deps/core/string/HashedString.h"
#include "mc/deps/ecs/gamerefs_entity/EntityContext.h"
#include "mc/deps/ecs/gamerefs_entity/GameRefsEntity.h"
#include "mc/deps/nbt/ByteTag.h"
#include "mc/deps/nbt/CompoundTag.h"
#include "mc/deps/nbt/CompoundTagVariant.h"
#include "mc/deps/nbt/IntTag.h"
#include "mc/deps/nbt/StringTag.h"
#include "mc/deps/shared_types/legacy/LevelSoundEvent.h"
#include "mc/deps/shared_types/legacy/actor/ActorDamageCause.h"
#include "mc/deps/vanilla_components/AABBShapeComponent.h"
#include "mc/deps/vanilla_components/ActorDataDirtyFlagsComponent.h"
#include "mc/deps/vanilla_components/OffsetsComponent.h"
#include "mc/entity/components/ActorRotationComponent.h"
#include "mc/entity/components/SynchedActorDataComponent.h"
#include "mc/entity/components_json_legacy/ProjectileComponent.h"
#include "mc/legacy/ActorUniqueID.h"
#include "mc/world/phys/AABB.h"
#include "mc/world/phys/HitResult.h"
#include "mc/world/phys/HitResultType.h"
#include "mc/network/MinecraftPacketIds.h"
#include "mc/network/MinecraftPackets.h"
#include "mc/network/ServerNetworkHandler.h"
#include "mc/network/packet/ActorPickRequestPacket.h"
#include "mc/network/packet/InventorySlotPacket.h"
#include "mc/network/packet/InventorySlotPacketPayload.h"
#include "mc/network/packet/PlaySoundPacket.h"
#include "mc/network/packet/PlayerHotbarPacket.h"
#include "mc/network/packet/PlayerHotbarPacketPayload.h"
#include "mc/safety/RedactableString.h"
#include "mc/server/ServerPlayer.h"
#include "mc/server/commands/CommandUtils.h"
#include "mc/world/Container.h"
#include "mc/world/ContainerID.h"
#include "mc/world/PlayerUIContainer.h"
#include "mc/world/containers/ContainerEnumName.h"
#include "mc/world/containers/models/ContainerModel.h"
#include "mc/world/containers/managers/models/ContainerManagerModel.h"
#include "mc/world/actor/Actor.h"
#include "mc/world/actor/ActorDamageSource.h"
#include "mc/world/actor/ActorDataIDs.h"
#include "mc/world/actor/ActorDefinitionIdentifier.h"
#include "mc/world/actor/ActorEvent.h"
#include "mc/world/actor/ActorFactory.h"
#include "mc/world/actor/CalculateAttackDamageSettings.h"
#include "mc/world/actor/DataItem.h"
#include "mc/world/actor/Hopper.h"
#include "mc/world/actor/Mob.h"
#include "mc/world/actor/SynchedActorDataEntityWrapper.h"
#include "mc/world/actor/player/Inventory.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/actor/player/PlayerUISlot.h"
#include "mc/world/item/HandSlot.h"
#include "mc/world/item/Item.h"
#include "mc/world/item/ItemStack.h"
#include "mc/world/item/ItemTag.h"
#include "mc/world/level/BlockDestroySound.h"
#include "mc/world/level/BlockPos.h"
#include "mc/world/level/BlockSource.h"
#include "mc/world/level/IBlockSource.h"
#include "mc/world/level/GameType.h"
#include "mc/world/level/Level.h"
#include "mc/world/level/Spawner.h"
#include "mc/world/level/Tick.h"
#include "mc/world/level/block/Block.h"
#include "mc/world/level/block/BlockChangeContext.h"
#include "mc/world/level/block/BlockType.h"
#include "mc/world/level/block/CauldronBlock.h"
#include "mc/world/level/block/CauldronLiquidType.h"
#include "mc/world/level/block/RailDirection.h"
#include "mc/world/level/block/ResourceDrops.h"
#include "mc/world/level/block/ResourceDropsContext.h"
#include "mc/world/level/block/actor/BlockActor.h"
#include "mc/world/level/block/actor/BlockActorType.h"
#include "mc/world/level/block/actor/DecoratedPotBlockActor.h"
#include "mc/world/level/block/actor/VanillaBlockActor.h"
#include "mc/world/level/block/components/BlockCollisionBoxComponent.h"
#include "mc/world/level/block/components/BlockComponentDirectData.h"
#include "mc/world/level/block/components/BlockSelectionBoxComponent.h"
#include "mc/world/level/block/registry/BlockTypeRegistry.h"
#include "mc/world/level/dimension/Dimension.h"
#include "mc/world/level/material/Material.h"
#include "mc/world/level/storage/GameRuleId.h"
#include "mc/world/level/storage/GameRules.h"

#include "block/WorkbenchBlock.h"
#include "debug/InventoryWatch.h"
#include "gun/AttachmentRules.h"
#include "gun/WorkbenchCraft.h"
#include "mod/TaczMod.h"
#include "model/AmmoBox.h"
#include "model/AmmoStorage.h"
#include "model/TaczBlocks.h"
#include "nbt/AmmoBoxItem.h"
#include "nbt/AmmoItem.h"
#include "nbt/GunItem.h"
#include "nbt/GunNbt.h"
#include "nbt/InventorySync.h"
#include "nbt/PackItem.h"
#include "net/AmmoStoragePackets.h"
#include "net/HudToastPacket.h"
#include "server/Workbench.h"
#include "sound/SoundConcurrency.h"

namespace tacz::server::blocks {
namespace {

using Clock = std::chrono::steady_clock;
using Cause = SharedTypes::Legacy::ActorDamageCause;
namespace mb = tacz::model::blocks;
namespace wb = tacz::gun::workbench;
namespace as = tacz::model::ammostorage;

inline constexpr std::string_view AmmoStorageSherdPrefix  = "tacz_ammo:";
inline constexpr std::string_view TargetResetSherdPrefix  = "tacz_target_reset:";

struct DecoBlockState {
    std::string cardinal = "north";
    int         part     = 0;
    bool        stand    = true;
    int         power    = 0;
};

struct PegboardBlockState {
    std::string       cardinal = "north";
    bool              dyed     = false;
    mb::PegboardShape shape    = mb::PegboardShape::Straight;
};

struct DisplayCaseBlockState {
    std::string cardinal = "north";
    bool        locked   = true;
    bool        left     = false;
    bool        right    = false;
    bool        up       = false;
    bool        down     = false;
};

struct PendingTargetReset {
    uint64_t resetAtTick = 0;
};

struct PendingPegboardPlace {
    int                dimId          = 0;
    BlockPos           pos{};
    std::string        blockName;
    std::string        cardinal       = "north";
    mb::PegboardShape  shape          = mb::PegboardShape::Straight;
    std::optional<int> color;
    bool               inheritedColor = false;
    Clock::time_point  at{};
};

struct PendingAmmoStoragePlace {
    int               dimId = 0;
    BlockPos          pos{};
    std::string       blockName;
    std::string       stateJson;
    Clock::time_point at{};
};

struct AmmoStorageSession {
    int         dimId             = 0;
    BlockPos    pos{};
    std::string blockName;
    int32_t     containerId       = 0;
    ItemStack   cursor;
    bool        nativeContainer   = false;
    ContainerID nativeContainerId = ContainerID::None;
};

struct AmmoPickFeedbackState {
    uint64_t    lastTick         = 0;
    std::string lastAmmoId;
    int64_t     accumulatedCount = 0;
};

struct MinecartHurtState {
    float   accumDamage = 0.0f;
    int64_t lastTick    = 0;
    int     hurtDir     = -1;
};

using ResetKey = std::tuple<int, int, int, int>; // dim, x, y, z

struct LoadedTargetReset {
    BlockPos pos{};
    uint64_t resetAtTick = 0;
};

std::mutex                                              mutex;
std::map<ResetKey, PendingTargetReset>                  pendingResets;
std::vector<LoadedTargetReset>                          pendingLoadedTargetResets;
std::unordered_map<int64_t, Clock::time_point>          statueInteractTimes;
std::unordered_map<int64_t, Clock::time_point>          lockToggleTimes;
std::unordered_map<int64_t, Clock::time_point>          upgradeInteractTimes;
std::unordered_map<int64_t, uint64_t>                   ammoInteractLastTicks;
std::unordered_map<int64_t, AmmoPickFeedbackState>      ammoPickFeedback;
std::unordered_map<int64_t, PendingPegboardPlace>       pendingPegboardPlaces;
std::unordered_map<int64_t, PendingAmmoStoragePlace>    pendingAmmoStoragePlaces;
std::unordered_map<int64_t, AmmoStorageSession>         ammoStorageSessions;
std::unordered_set<int64_t>                             ammoStorageHybridFallbackPlayers;
struct RecentMinecartPlace {
    BlockPos          pos;
    Clock::time_point at;
};

std::unordered_map<int64_t, MinecartHurtState>          minecartHurtStates;
std::unordered_map<int64_t, RecentMinecartPlace>        minecartPlaceTimes;
std::unordered_map<int64_t, int>                        targetMinecartTrackedIntegrity;
int32_t                                                 nextAmmoContainerId = 1;
std::array<ll::event::ListenerPtr, 9>                   listeners;

std::optional<int> getSynchedActorInt(Actor const& actor, ActorDataIDs id) {
    auto const  key   = static_cast<ushort>(id);
    auto const& items = *actor.mEntityData->mData->mData->mItemsArray;
    for (auto const& item : items) {
        if (item && item->getId() == key) {
            if (auto data = item->getData<int>()) return *data;
            break;
        }
    }
    return std::nullopt;
}

void setSynchedActorInt(Actor& actor, ActorDataIDs id, int value) {
    auto const key   = static_cast<ushort>(id);
    auto&      items = *actor.mEntityData->mData->mData->mItemsArray;
    for (auto const& item : items) {
        if (item && item->getId() == key && item->setData(int{value})) {
            if (key < 142) {
                actor.mEntityData->mData->mData->mDirtyFlags->set(key);
                actor.mEntityData->mDirtyFlags->mDirtyFlags->set(key);
            }
            break;
        }
    }
}

void applyTargetMinecartHitbox(Actor& actor) {
    auto& ctx = actor.getEntityContext();
    if (auto off = ctx.tryGetComponent<OffsetsComponent>()) {
        off->mHeightOffset = 0.35f;
    }
    if (auto box = ctx.tryGetComponent<AABBShapeComponent>()) {
        auto const& bb  = box->mAABB.get();
        float const h   = bb.max.y - bb.min.y;
        auto const& dim = box->mBBDim.get();
        if (std::abs(dim.x - 0.75f) > 1e-3f || std::abs(dim.y - 2.4f) > 1e-3f || std::abs(h - 2.4f) > 1e-2f) {
            box->mBBDim     = Vec2{0.75f, 2.4f};
            Vec3 const& pos = actor.getPosition();
            box->mAABB      = AABB{
                Vec3{pos.x - 0.375f, pos.y - 0.35f, pos.z - 0.375f},
                Vec3{pos.x + 0.375f, pos.y - 0.35f + 2.4f, pos.z + 0.375f}
            };
        }
    }
}

float railYawForDirection(int railDir) {
    switch (static_cast<RailDirection>(railDir)) {
    case RailDirection::NorthSouth:
    case RailDirection::AscendingNorth:
    case RailDirection::AscendingSouth:
        return 90.0f;
    case RailDirection::SouthEast:
    case RailDirection::NorthWest:
        return -45.0f;
    case RailDirection::SouthWest:
    case RailDirection::NorthEast:
        return 45.0f;
    case RailDirection::EastWest:
    case RailDirection::AscendingEast:
    case RailDirection::AscendingWest:
    default:
        return 0.0f;
    }
}

ll::io::Logger& logger() { return TaczMod::getInstance().getSelf().getLogger(); }

bool isServerSidePlayer(Player& player) {
    if (player.isClientSide() || !ll::service::getLevel()) return false;
    return ServerPlayer::tryGetFromEntity(player.getEntityContext(), false) != nullptr;
}

Player* senderOf(NetworkIdentifier const& netId, SubClientId subId) {
    auto handler = ll::service::getServerNetworkHandler();
    return handler ? handler->_getServerPlayer(netId, subId) : nullptr;
}

bool isWithinHeightAndLoaded(BlockSource const& region, BlockPos const& pos) {
    if (pos.y < region.getMinHeight() || pos.y >= region.getMaxHeight()) return false;
    return region.hasChunksAt(pos, 0, false);
}

bool isReplaceable(BlockSource const& region, BlockPos const& pos, Block const& block) {
    if (block.isAir() || block.getMaterial().mLiquid) return true;
    return block.getBlockType().canBeBuiltOver(block, region, pos);
}

void broadcastSound(
    Level&             level,
    int                dimId,
    BlockPos const&    pos,
    std::string const& soundName,
    float              volume  = 1.0f,
    float              pitch   = 1.0f,
    float              maxDist = 16.0f
) {
    PlaySoundPacket soundPkt;
    soundPkt.mName                     = soundName;
    soundPkt.mPos                      = BlockPos{pos.x * 8 + 4, pos.y * 8 + 4, pos.z * 8 + 4};
    soundPkt.mVolume                   = volume;
    soundPkt.mPitch                    = pitch;
    soundPkt.mLoopCount                = 0;
    soundPkt.mBypassListenerRangeCheck = (maxDist > 16.0f);

    glm::dvec3 const center{pos.x + 0.5, pos.y + 0.5, pos.z + 0.5};
    double const     maxDistSq = static_cast<double>(maxDist) * static_cast<double>(maxDist);
    level.forEachPlayer([&](Player& viewer) {
        if (static_cast<int>(viewer.getDimensionId()) != dimId) return true;
        auto const       vp = viewer.getPosition();
        glm::dvec3 const d{vp.x - center.x, vp.y - center.y, vp.z - center.z};
        if (glm::dot(d, d) <= maxDistSq) {
            soundPkt.sendTo(viewer);
        }
        return true;
    });
}

std::string_view facingFaceToCardinal(uint8_t face) {
    switch (face) {
    case 2: return "north";
    case 3: return "south";
    case 4: return "west";
    case 5: return "east";
    default: return "north";
    }
}

BlockPos offsetByCardinal(BlockPos const& pos, std::string_view cardinal) {
    auto const step = mb::cardinalStep(cardinal);
    return BlockPos{pos.x + step.dx, pos.y, pos.z + step.dz};
}

DecoBlockState readDecoState(Block const& block) {
    DecoBlockState out;
    auto const&    ser = block.mSerializationId.get();
    if (!ser.contains("states", Tag::Compound)) return out;
    auto const& states = ser["states"].get<CompoundTag>();
    if (states.contains("minecraft:cardinal_direction", Tag::String)) {
        out.cardinal = static_cast<std::string const&>(states["minecraft:cardinal_direction"]);
    }
    auto readIntState = [&](std::string_view key, int fallback) {
        if (states.contains(key, Tag::Int)) return static_cast<int>(states[key]);
        if (states.contains(key, Tag::Byte)) return static_cast<int>(states[key]);
        return fallback;
    };
    out.part  = readIntState("tacz:part", 0);
    out.power = readIntState("tacz:power", 0);
    if (states.contains("tacz:stand", Tag::Byte)) {
        out.stand = static_cast<int>(states["tacz:stand"]) != 0;
    } else if (states.contains("tacz:stand", Tag::Int)) {
        out.stand = static_cast<int>(states["tacz:stand"]) != 0;
    }
    return out;
}

PegboardBlockState readPegboardState(Block const& block) {
    PegboardBlockState out;
    auto const&        ser = block.mSerializationId.get();
    if (!ser.contains("states", Tag::Compound)) return out;
    auto const& states = ser["states"].get<CompoundTag>();
    if (states.contains("minecraft:cardinal_direction", Tag::String)) {
        out.cardinal = std::string(mb::normalizeCardinal(static_cast<std::string const&>(states["minecraft:cardinal_direction"])));
    }
    if (states.contains("tacz:dyed", Tag::Byte)) {
        out.dyed = static_cast<int>(states["tacz:dyed"]) != 0;
    } else if (states.contains("tacz:dyed", Tag::Int)) {
        out.dyed = static_cast<int>(states["tacz:dyed"]) != 0;
    }
    if (states.contains("tacz:shape", Tag::String)) {
        out.shape = mb::parsePegboardShape(static_cast<std::string const&>(states["tacz:shape"]));
    }
    return out;
}

DisplayCaseBlockState readDisplayCaseState(Block const& block) {
    DisplayCaseBlockState out;
    auto const&           ser = block.mSerializationId.get();
    if (!ser.contains("states", Tag::Compound)) return out;
    auto const& states = ser["states"].get<CompoundTag>();
    if (states.contains("minecraft:cardinal_direction", Tag::String)) {
        out.cardinal = std::string(mb::normalizeCardinal(static_cast<std::string const&>(states["minecraft:cardinal_direction"])));
    }
    auto readBool = [&](std::string_view key, bool fallback) {
        if (states.contains(key, Tag::Byte)) return static_cast<int>(states[key]) != 0;
        if (states.contains(key, Tag::Int)) return static_cast<int>(states[key]) != 0;
        return fallback;
    };
    out.locked = readBool("tacz:locked", true);
    out.left   = readBool("tacz:left", false);
    out.right  = readBool("tacz:right", false);
    out.up     = readBool("tacz:up", false);
    out.down   = readBool("tacz:down", false);
    return out;
}

optional_ref<Block const> makeTargetPerm(
    std::string_view cardinal,
    int              part,
    bool             stand,
    int              power
) {
    int const clampedPower = std::clamp(power, 0, 15);
    if (auto const* blockType = BlockTypeRegistry::get().lookupByName(HashedString{mb::TargetBlockName})) {
        Block const* matched = nullptr;
        blockType->forEachBlockPermutation([&](Block const& perm) {
            auto const st = readDecoState(perm);
            if (st.cardinal == cardinal && st.part == part && st.stand == stand && st.power == clampedPower) {
                matched = &perm;
                return false;
            }
            return true;
        });
        if (matched) return *matched;
    }
    Block::BlockStatesType states;
    states.emplace_back("minecraft:cardinal_direction", std::string(cardinal));
    states.emplace_back("tacz:part", part);
    states.emplace_back("tacz:stand", stand);
    states.emplace_back("tacz:power", clampedPower);
    return Block::tryGetFromRegistry(HashedString{mb::TargetBlockName}, states);
}

optional_ref<Block const> makeStatuePerm(std::string_view cardinal, int part) {
    if (auto const* blockType = BlockTypeRegistry::get().lookupByName(HashedString{mb::StatueBlockName})) {
        Block const* matched = nullptr;
        blockType->forEachBlockPermutation([&](Block const& perm) {
            auto const st = readDecoState(perm);
            if (st.cardinal == cardinal && st.part == part) {
                matched = &perm;
                return false;
            }
            return true;
        });
        if (matched) return *matched;
    }
    Block::BlockStatesType states;
    states.emplace_back("minecraft:cardinal_direction", std::string(cardinal));
    states.emplace_back("tacz:part", part);
    return Block::tryGetFromRegistry(HashedString{mb::StatueBlockName}, states);
}

optional_ref<Block const> makePegboardPerm(
    std::string_view  blockName,
    std::string_view  cardinal,
    bool              dyed,
    mb::PegboardShape shape
) {
    auto const normDir = mb::normalizeCardinal(cardinal);
    if (auto const* blockType = BlockTypeRegistry::get().lookupByName(HashedString{blockName})) {
        Block const* matched = nullptr;
        blockType->forEachBlockPermutation([&](Block const& perm) {
            auto const st = readPegboardState(perm);
            if (st.cardinal == normDir && st.dyed == dyed && st.shape == shape) {
                matched = &perm;
                return false;
            }
            return true;
        });
        if (matched) return *matched;
    }
    Block::BlockStatesType states;
    states.emplace_back("minecraft:cardinal_direction", std::string(normDir));
    states.emplace_back("tacz:dyed", dyed);
    states.emplace_back("tacz:shape", std::string(mb::pegboardShapeToString(shape)));
    return Block::tryGetFromRegistry(HashedString{blockName}, states);
}

optional_ref<Block const> makeDisplayCasePerm(DisplayCaseBlockState const& target) {
    auto const normDir = mb::normalizeCardinal(target.cardinal);
    if (auto const* blockType = BlockTypeRegistry::get().lookupByName(HashedString{mb::GunDisplayCaseBlockName})) {
        Block const* matched = nullptr;
        blockType->forEachBlockPermutation([&](Block const& perm) {
            auto const st = readDisplayCaseState(perm);
            if (st.cardinal == normDir && st.locked == target.locked && st.left == target.left
                && st.right == target.right && st.up == target.up && st.down == target.down) {
                matched = &perm;
                return false;
            }
            return true;
        });
        if (matched) return *matched;
    }
    Block::BlockStatesType states;
    states.emplace_back("minecraft:cardinal_direction", std::string(normDir));
    states.emplace_back("tacz:locked", target.locked);
    states.emplace_back("tacz:left", target.left);
    states.emplace_back("tacz:right", target.right);
    states.emplace_back("tacz:up", target.up);
    states.emplace_back("tacz:down", target.down);
    return Block::tryGetFromRegistry(HashedString{mb::GunDisplayCaseBlockName}, states);
}

optional_ref<Block const> makeAmmoStoragePerm(std::string_view blockName, std::string_view cardinal) {
    auto const normDir = mb::normalizeCardinal(cardinal);
    Block::BlockStatesType states;
    states.emplace_back("minecraft:cardinal_direction", std::string(normDir));
    return Block::tryGetFromRegistry(HashedString{blockName}, states);
}

std::pair<bool, size_t> boxSummary(Block const& perm) {
    bool const   selEnabled = perm.mDirectData->mBlockSelectionBoxComponent
                           && perm.mDirectData->mBlockSelectionBoxComponent->mEnabled;
    size_t const colCount = (perm.mDirectData->mBlockCollisionBoxComponent
                             && perm.mDirectData->mBlockCollisionBoxComponent->mEnabled)
                              ? perm.mDirectData->mBlockCollisionBoxComponent->mOriginalAABBs->size()
                              : 0;
    return {selEnabled, colCount};
}

BlockPos lowerOf(BlockPos const& pos, DecoBlockState const& state) {
    return state.part == 0 ? pos : BlockPos{pos.x, pos.y - 1, pos.z};
}

BlockPos partnerOf(BlockPos const& pos, DecoBlockState const& state) {
    return state.part == 0 ? BlockPos{pos.x, pos.y + 1, pos.z} : BlockPos{pos.x, pos.y - 1, pos.z};
}

std::optional<std::string> readCustomNameFromItem(ItemStackBase const& item) {
    if (item.isNull()) return std::nullopt;
    std::string name = item.getCustomName();
    if (!name.empty()) return name;
    if (item.mUserData && item.mUserData->contains("display", Tag::Compound)) {
        auto const& disp = (*item.mUserData)["display"].get<CompoundTag>();
        if (disp.contains("Name", Tag::String)) {
            std::string const& dispName = static_cast<std::string const&>(disp["Name"]);
            if (!dispName.empty()) return dispName;
        }
    }
    return std::nullopt;
}

void stampTargetCustomName(BlockSource& region, BlockPos const& lowerPos, std::string_view customName) {
    if (customName.empty()) return;
    if (auto* actor = region.getBlockEntity(lowerPos); actor && actor->getType() == BlockActorType::DecoratedPot) {
        auto& pot     = static_cast<DecoratedPotBlockActor&>(*actor);
        auto& vanilla = static_cast<VanillaBlockActor&>(*actor);
        pot.mSherdItemNames->at(0) = mb::encodeTargetName(customName);
        vanilla.setCustomName(Bedrock::Safety::RedactableString{std::string(customName)});
        vanilla._setCustomNameSaved(true);
        vanilla._setCanRenderCustomName(false);
        vanilla.setChanged();
        region.fireBlockEntityChanged(vanilla);
        vanilla.refresh(region);
    }
}

std::optional<std::string> readTargetCustomNameFromActor(IConstBlockSource const& region, BlockPos const& lowerPos) {
    auto const* actor = region.getBlockEntity(lowerPos);
    if (!actor || actor->getType() != BlockActorType::DecoratedPot) return std::nullopt;
    auto const& pot     = static_cast<DecoratedPotBlockActor const&>(*actor);
    auto const& vanilla = static_cast<VanillaBlockActor const&>(*actor);
    if (auto decoded = mb::decodeTargetName(pot.mSherdItemNames->at(0))) {
        return decoded;
    }
    if (vanilla.hasCustomName() && !vanilla.getCustomName().mUnredactedString.empty()) {
        return vanilla.getCustomName().mUnredactedString;
    }
    return std::nullopt;
}

void writeTargetResetTick(BlockSource& region, BlockPos const& lowerPos, std::optional<uint64_t> resetAtTick) {
    auto* actor = region.getBlockEntity(lowerPos);
    if (!actor || actor->getType() != BlockActorType::DecoratedPot) return;
    auto& pot     = static_cast<DecoratedPotBlockActor&>(*actor);
    auto& vanilla = static_cast<VanillaBlockActor&>(*actor);
    std::string const next =
        resetAtTick ? (std::string(TargetResetSherdPrefix) + std::to_string(*resetAtTick)) : std::string{};
    if (pot.mSherdItemNames->at(1) == next) return;
    pot.mSherdItemNames->at(1) = next;
    vanilla.setChanged();
    region.fireBlockEntityChanged(vanilla);
}

std::optional<uint64_t> parseTargetResetTick(BlockActor const& actor) {
    if (actor.getType() != BlockActorType::DecoratedPot) return std::nullopt;
    auto const& pot = static_cast<DecoratedPotBlockActor const&>(actor);
    auto const& s1  = pot.mSherdItemNames->at(1);
    if (!s1.starts_with(TargetResetSherdPrefix)) return std::nullopt;
    uint64_t parsed = 0;
    try {
        parsed = std::stoull(s1.substr(TargetResetSherdPrefix.size()));
    } catch (...) {
        return std::nullopt;
    }
    return parsed;
}

void handleTargetActorLoaded(BlockPos const& pos, BlockActor const& actor) {
    if (auto resetAt = parseTargetResetTick(actor)) {
        std::lock_guard lock(mutex);
        if (pendingLoadedTargetResets.size() < 4096) {
            pendingLoadedTargetResets.push_back({pos, *resetAt});
        }
    }
}

mb::StatueGunVisual buildStatueGunVisual(ItemStack const& gunStack, nbt::GunItemState const& state) {
    mb::StatueGunVisual vis;
    vis.gunId = state.gunId.toString();
    if (state.displayId) vis.displayId = state.displayId->toString();
    for (size_t slot = 0; slot < state.attachments.size() && slot < gun::AttachmentTypes.size(); ++slot) {
        if (state.attachments[slot].empty() || state.attachments[slot] == gun::EmptyAttachment) continue;
        std::string const key(gun::AttachmentTypes[slot].serialized);
        vis.attachments.emplace(key, state.attachments[slot]);
        if (auto color = nbt::readNbt(
                gunStack.mUserData.get(),
                {"Attachment" + std::string(gun::AttachmentTypes[slot].constant), "tag"},
                std::string(nbt::LaserColor),
                1
            );
            color.is_number_integer()) {
            vis.attachmentLaserColors.emplace(key, color.get<int>());
        }
    }
    if (auto color = nbt::readNbt(gunStack.mUserData.get(), {}, std::string(nbt::LaserColor), 1);
        color.is_number_integer()) {
        vis.gunLaserColor = color.get<int>();
    }
    return vis;
}

void dropStatueGun(BlockSource& region, BlockPos const& lowerPos, std::string_view cardinal) {
    auto* actor = region.getBlockEntity(lowerPos);
    if (!actor || actor->getType() != BlockActorType::DecoratedPot) return;
    auto& pot     = static_cast<DecoratedPotBlockActor&>(*actor);
    auto& vanilla = static_cast<VanillaBlockActor&>(*actor);
    ItemStack stored(pot.mContainedItem.get());
    if (stored.isNull()) return;

    auto const step = mb::cardinalStep(cardinal);
    Vec3 const dropPos{
        static_cast<float>(lowerPos.x + step.dx) + 0.5f,
        static_cast<float>(lowerPos.y) + 1.5f,
        static_cast<float>(lowerPos.z + step.dz) + 0.5f,
    };
    region.getLevel().getSpawner().spawnItem(region, stored, nullptr, dropPos, 10);

    ItemStack empty;
    pot.setItem(0, empty);
    pot.mSherdItemNames->at(0).clear();
    vanilla.setChanged();
    region.fireBlockEntityChanged(vanilla);
    vanilla.refresh(region);
}

void recordBlockInteract(Player const& player) {
    auto const uid = const_cast<Player&>(player).getOrCreateUniqueID().rawID;
    std::lock_guard lock(mutex);
    statueInteractTimes[uid] = Clock::now();
}

void consumeHandCount(Player& player, HandSlot handSlot, int count, char const* reason) {
    if (player.isCreative() || count <= 0) return;
    if (handSlot == HandSlot::Offhand) {
        ItemStack next(player.getOffhandSlot());
        if (next.isNull()) return;
        next.remove(std::min<int>(count, static_cast<int>(next.mCount)));
        debug::invwatch::ModWriteScope modWrite{reason, -1, nullptr};
        player.setOffhandSlot(next);
        return;
    }
    auto&            inventory = player.getInventory();
    int const        slot      = player.getSelectedItemSlot();
    ItemStack const& cur       = inventory.getItem(slot);
    if (cur.isNull()) return;
    int const before = static_cast<int>(cur.mCount);
    ItemStack next(cur);
    next.remove(std::min<int>(count, before));
    {
        debug::invwatch::ModWriteScope modWrite{reason, slot, &inventory};
        inventory.setItemWithForceBalance(slot, next, true);
    }
    nbt::sendTrackedInventorySlot(player, slot, before, reason);
}

// ---------------------------------------------------------------------------
// DecoratedPotBlockActor sherd storage helpers
// ---------------------------------------------------------------------------

mb::PegboardData readPegboardData(IConstBlockSource const& region, BlockPos const& pos) {
    auto const* actor = region.getBlockEntity(pos);
    if (!actor || actor->getType() != BlockActorType::DecoratedPot) return {};
    auto const& pot     = static_cast<DecoratedPotBlockActor const&>(*actor);
    auto const  encoded = mb::unpackSherdSlots(*pot.mSherdItemNames, mb::PegboardDataPrefix);
    if (!encoded) return {};
    return mb::decodePegboardData(*encoded).value_or(mb::PegboardData{});
}

bool writePegboardData(BlockSource& region, BlockPos const& pos, mb::PegboardData const& data) {
    auto* actor = region.getBlockEntity(pos);
    if (!actor || actor->getType() != BlockActorType::DecoratedPot) return false;
    auto& pot     = static_cast<DecoratedPotBlockActor&>(*actor);
    auto& vanilla = static_cast<VanillaBlockActor&>(*actor);
    auto const packed = mb::packSherdSlots(mb::PegboardDataPrefix, mb::encodePegboardData(data));
    *pot.mSherdItemNames = packed;
    vanilla.setChanged();
    region.fireBlockEntityChanged(vanilla);
    vanilla.refresh(region);
    return true;
}

mb::DisplayCaseData readDisplayCaseData(BlockSource const& region, BlockPos const& pos) {
    auto const* actor = region.getBlockEntity(pos);
    if (!actor || actor->getType() != BlockActorType::DecoratedPot) return {};
    auto const& pot     = static_cast<DecoratedPotBlockActor const&>(*actor);
    auto const  encoded = mb::unpackSherdSlots(*pot.mSherdItemNames, mb::DisplayCaseDataPrefix);
    if (!encoded) return {};
    return mb::decodeDisplayCaseData(*encoded).value_or(mb::DisplayCaseData{});
}

bool writeDisplayCaseData(BlockSource& region, BlockPos const& pos, mb::DisplayCaseData const& data) {
    auto* actor = region.getBlockEntity(pos);
    if (!actor || actor->getType() != BlockActorType::DecoratedPot) return false;
    auto& pot     = static_cast<DecoratedPotBlockActor&>(*actor);
    auto& vanilla = static_cast<VanillaBlockActor&>(*actor);
    auto const packed = mb::packSherdSlots(mb::DisplayCaseDataPrefix, mb::encodeDisplayCaseData(data));
    *pot.mSherdItemNames = packed;
    vanilla.setChanged();
    region.fireBlockEntityChanged(vanilla);
    vanilla.refresh(region);
    return true;
}

as::AmmoStorageState readAmmoStorageState(IConstBlockSource const& region, BlockPos const& pos, std::string_view blockName) {
    int const cap = mb::ammoStorageCapacityStacks(blockName);
    as::AmmoStorageState fallback;
    fallback.capacityStacks = cap;
    auto const* actor       = region.getBlockEntity(pos);
    if (!actor || actor->getType() != BlockActorType::DecoratedPot) return fallback;
    auto const& pot     = static_cast<DecoratedPotBlockActor const&>(*actor);
    auto const  encoded = mb::unpackSherdSlots(*pot.mSherdItemNames, AmmoStorageSherdPrefix);
    if (!encoded) return fallback;
    std::string_view const jsonView = std::string_view(*encoded).substr(AmmoStorageSherdPrefix.size());
    return as::decodeJson(jsonView, cap).value_or(fallback);
}

bool writeAmmoStorageState(BlockSource& region, BlockPos const& pos, as::AmmoStorageState const& state) {
    auto* actor = region.getBlockEntity(pos);
    if (!actor || actor->getType() != BlockActorType::DecoratedPot) return false;
    auto& pot     = static_cast<DecoratedPotBlockActor&>(*actor);
    auto& vanilla = static_cast<VanillaBlockActor&>(*actor);
    auto const packed = mb::packSherdSlots(AmmoStorageSherdPrefix, as::encodeJson(state));
    *pot.mSherdItemNames = packed;
    // Persist silently without broadcasting chunk/block-actor packets on every ammo transaction.
    vanilla.setChanged();
    return true;
}

void notifyAmmoStorageComparators(BlockSource& region, BlockPos const& pos) {
    constexpr std::array<std::pair<int, int>, 4> kDirs{{{0, -1}, {0, 1}, {-1, 0}, {1, 0}}};
    for (auto const& [dx, dz] : kDirs) {
        for (int dist = 1; dist <= 2; ++dist) {
            BlockPos const npos{pos.x + dx * dist, pos.y, pos.z + dz * dist};
            if (!isWithinHeightAndLoaded(region, npos)) break;
            auto const& nb = region.getBlock(npos);
            std::string const& name = nb.getTypeName();
            if (name == "minecraft:unpowered_comparator" || name == "minecraft:powered_comparator") {
                nb.neighborChanged(region, npos, pos);
                break;
            }
            if (dist == 1 && !nb.mDirectData->mIsOpaqueFullBlock) {
                break;
            }
        }
    }
}

bool canPlaceItemOnDisplay(ItemStackBase const& item) {
    if (item.isNull()) return false;
    bool const isGun  = nbt::readGun(item).has_value();
    bool const isAtt  = nbt::readAttachmentId(item).has_value();
    bool const isAmmo = nbt::readAmmoId(item).has_value();
    auto const cfg    = config::serverConfig();
    Item const* ptr   = item.mItem.get();
    return mb::canPlaceOnPegboard(
        item.getTypeName(),
        isGun,
        isAtt,
        isAmmo,
        cfg.gunPegboardWhitelistItems,
        cfg.gunPegboardBlacklistItems,
        [&](std::string_view tag) { return ptr && ptr->hasTag(ItemTag{HashedString{tag}}); }
    );
}

mb::StoredDisplaySlot itemStackToStoredSlot(ItemStack const& stack) {
    mb::StoredDisplaySlot slot;
    slot.itemName = stack.getTypeName();
    if (stack.mUserData && !stack.mUserData->empty()) {
        slot.nbtJson = stack.mUserData->toSnbt(SnbtFormat::Minimize);
    }
    slot.rot = 0;
    return slot;
}

ItemStack storedSlotToItemStack(mb::StoredDisplaySlot const& slot) {
    ItemStack out;
    out.reinit(slot.itemName, 1, 0);
    if (out.isNull()) return out;
    if (!slot.nbtJson.empty()) {
        if (auto parsed = CompoundTag::fromSnbt(slot.nbtJson)) {
            out.setUserData(std::make_unique<CompoundTag>(std::move(*parsed)));
        }
    }
    return out;
}

// ---------------------------------------------------------------------------
// GunPegboard & GlowGunPegboard logic
// ---------------------------------------------------------------------------

bool hasStraightPegboardConnection(BlockSource const& region, BlockPos const& pos, std::string_view facing) {
    if (!isWithinHeightAndLoaded(region, pos)) return false;
    auto const& block = region.getBlock(pos);
    if (!mb::isPegboardBlockName(block.getTypeName())) return false;
    return readPegboardState(block).cardinal == facing;
}

mb::PegboardShape computePegboardConnectedShape(
    BlockSource const& region,
    BlockPos const&    pos,
    std::string_view   facing
) {
    BlockPos const frontPos = offsetByCardinal(pos, facing);
    if (isWithinHeightAndLoaded(region, frontPos)) {
        auto const& front = region.getBlock(frontPos);
        if (mb::isPegboardBlockName(front.getTypeName())) {
            auto const otherFacing = readPegboardState(front).cardinal;
            if (otherFacing == mb::counterClockwiseCardinal(facing)
                && !hasStraightPegboardConnection(region, offsetByCardinal(pos, mb::clockwiseCardinal(facing)), facing)) {
                return mb::PegboardShape::CornerLeft;
            }
            if (otherFacing == mb::clockwiseCardinal(facing)
                && !hasStraightPegboardConnection(
                    region, offsetByCardinal(pos, mb::counterClockwiseCardinal(facing)), facing
                )) {
                return mb::PegboardShape::CornerRight;
            }
        }
    }
    return mb::PegboardShape::Straight;
}

void dropPegboardSlotItem(
    BlockSource&                 region,
    BlockPos const&              pos,
    std::string_view             cardinal,
    mb::PegboardShape            shape,
    int                          slot,
    mb::StoredDisplaySlot const& item
) {
    ItemStack stack = storedSlotToItemStack(item);
    if (stack.isNull()) return;
    auto const facing = mb::displaySlotFacing(cardinal, shape, slot);
    auto const step   = mb::cardinalStep(facing);
    Vec3 const dropPos{
        static_cast<float>(pos.x + step.dx) + 0.5f,
        static_cast<float>(pos.y) + 0.5f,
        static_cast<float>(pos.z + step.dz) + 0.5f,
    };
    region.getLevel().getSpawner().spawnItem(region, stack, nullptr, dropPos, 10);
}

void dropAllPegboardItems(
    BlockSource&       region,
    BlockPos const&    pos,
    PegboardBlockState const& st,
    mb::PegboardData&  data
) {
    bool any = false;
    for (int slot = 0; slot < 32; ++slot) {
        if (!data.slots[static_cast<size_t>(slot)]) continue;
        dropPegboardSlotItem(region, pos, st.cardinal, st.shape, slot, *data.slots[static_cast<size_t>(slot)]);
        data.slots[static_cast<size_t>(slot)].reset();
        any = true;
    }
    if (any) {
        writePegboardData(region, pos, data);
    }
}

void updatePegboardNeighborShape(BlockSource& region, BlockPos const& pos) {
    if (!isWithinHeightAndLoaded(region, pos)) return;
    auto const&       block     = region.getBlock(pos);
    std::string const blockName = block.getTypeName();
    if (!mb::isPegboardBlockName(blockName)) return;

    auto const st       = readPegboardState(block);
    auto const newShape = computePegboardConnectedShape(region, pos, st.cardinal);
    if (newShape == st.shape) return;

    auto data      = readPegboardData(region, pos);
    bool dataDirty = (data.slotShape != newShape);
    for (int slot = 0; slot < 32; ++slot) {
        auto& entry = data.slots[static_cast<size_t>(slot)];
        if (!entry) continue;
        bool const removedFace = (slot >= 16 && st.shape != newShape);
        if (!mb::isPegboardSlotActive(newShape, slot) || removedFace) {
            dropPegboardSlotItem(region, pos, st.cardinal, st.shape, slot, *entry);
            entry.reset();
            dataDirty = true;
        }
    }
    data.slotShape = newShape;

    if (auto perm = makePegboardPerm(blockName, st.cardinal, st.dyed, newShape)) {
        region.setBlock(pos, *perm, 3, nullptr, BlockChangeContext{});
    }
    if (dataDirty) {
        writePegboardData(region, pos, data);
    }
}

void applyPlacedPegboard(BlockSource& region, PendingPegboardPlace const& pending) {
    if (!isWithinHeightAndLoaded(region, pending.pos)) return;
    auto const& cur = region.getBlock(pending.pos);
    if (cur.getTypeName() != pending.blockName) return;

    auto const finalShape = computePegboardConnectedShape(region, pending.pos, pending.cardinal);
    if (auto perm = makePegboardPerm(pending.blockName, pending.cardinal, pending.color.has_value(), finalShape)) {
        region.setBlock(pending.pos, *perm, 3, nullptr, BlockChangeContext{});
    }

    auto data           = readPegboardData(region, pending.pos);
    data.color          = pending.color;
    data.inheritedColor = pending.color.has_value() && pending.inheritedColor;
    data.slotShape      = finalShape;
    writePegboardData(region, pending.pos, data);

    for (std::string_view dir : {"north", "south", "west", "east"}) {
        updatePegboardNeighborShape(region, offsetByCardinal(pending.pos, dir));
    }
}

bool isServerSidePlayer(Player const& player);
bool isWithinHeightAndLoaded(BlockSource const& region, BlockPos const& pos);

bool handleServerPegboardDestroy(
    Player&         player,
    BlockPos const& pos,
    Block const&    block,
    int             slot,
    bool            shiftHeldOverride
);
bool handleServerDisplayCaseDestroy(
    Player&         player,
    BlockPos const& pos,
    Block const&    block,
    int             slot,
    bool            shiftHeldOverride
);

void handleServerPegboardUse(
    Player&            player,
    BlockPos const&    pos,
    Block const&       block,
    std::optional<int> slot,
    HandSlot           handSlot
) {
    if (!isServerSidePlayer(player)) return;
    if (block::workbench::isShiftInputHeld(player) || !player.isAlive() || player.isDead() || player.isSpectator()) return;
    std::string const blockName = block.getTypeName();
    if (!mb::isPegboardBlockName(blockName)) return;

    recordBlockInteract(player);
    player.stopUsingItem();

    auto& region = player.getDimensionBlockSource();
    if (!isWithinHeightAndLoaded(region, pos)) return;

    ItemStack const& held = (handSlot == HandSlot::Offhand) ? player.getOffhandSlot() : player.getSelectedItem();
    auto const       st   = readPegboardState(block);
    auto             data = readPegboardData(region, pos);

    if (!slot || !mb::isPegboardSlotActive(st.shape, *slot)) return;
    auto& entry = data.slots[static_cast<size_t>(*slot)];
    if (!entry) {
        if (!held.isNull() && canPlaceItemOnDisplay(held)) {
            entry          = itemStackToStoredSlot(held);
            data.slotShape = st.shape;
            writePegboardData(region, pos, data);
            consumeHandCount(player, handSlot, 1, "pegboard/add-item");
            broadcastSound(
                region.getLevel(), static_cast<int>(region.getDimensionId()), pos, "block.itemframe.add_item"
            );
        }
        return;
    }

    entry->rot = (entry->rot + 1) & 7;
    writePegboardData(region, pos, data);
    broadcastSound(region.getLevel(), static_cast<int>(region.getDimensionId()), pos, "block.itemframe.rotate_item");
}

bool handleServerPegboardDestroy(
    Player&         player,
    BlockPos const& pos,
    Block const&    block,
    int             slot,
    bool            shiftHeldOverride
) {
    if (!isServerSidePlayer(player)) return false;
    if (!player.isAlive() || player.isDead() || player.isSpectator()) return false;
    if (!mb::isPegboardBlockName(block.getTypeName())) return false;
    auto const st = readPegboardState(block);
    if (!mb::isPegboardSlotActive(st.shape, slot)) return false;

    auto& region = player.getDimensionBlockSource();
    if (!isWithinHeightAndLoaded(region, pos)) return false;

    auto  data  = readPegboardData(region, pos);
    auto& entry = data.slots[static_cast<size_t>(slot)];
    if (!entry) return false;

    if (!player.isCreative() || shiftHeldOverride || block::workbench::isShiftInputHeld(player)) {
        dropPegboardSlotItem(region, pos, st.cardinal, st.shape, slot, *entry);
    }
    entry.reset();
    writePegboardData(region, pos, data);
    broadcastSound(region.getLevel(), static_cast<int>(region.getDimensionId()), pos, "block.itemframe.remove_item");
    return true;
}

bool handleServerPegboardDestroyCompat(Player& player, BlockPos const& pos, Block const& block, int slot) {
    return handleServerPegboardDestroy(player, pos, block, slot, false);
}

// ---------------------------------------------------------------------------
// GunDisplayCase logic
// ---------------------------------------------------------------------------

bool* displayCaseFlagForDir(DisplayCaseBlockState& st, std::string_view dir) {
    if (dir == "up") return &st.up;
    if (dir == "down") return &st.down;
    if (dir == mb::counterClockwiseCardinal(st.cardinal)) return &st.left;
    if (dir == mb::clockwiseCardinal(st.cardinal)) return &st.right;
    return nullptr;
}

bool displayCaseFlagForDirConst(DisplayCaseBlockState const& st, std::string_view dir) {
    if (dir == "up") return st.up;
    if (dir == "down") return st.down;
    if (dir == mb::counterClockwiseCardinal(st.cardinal)) return st.left;
    if (dir == mb::clockwiseCardinal(st.cardinal)) return st.right;
    return false;
}

BlockPos offsetByDir6(BlockPos const& pos, std::string_view dir) {
    if (dir == "up") return BlockPos{pos.x, pos.y + 1, pos.z};
    if (dir == "down") return BlockPos{pos.x, pos.y - 1, pos.z};
    return offsetByCardinal(pos, dir);
}

std::string_view oppositeDir6(std::string_view dir) {
    if (dir == "up") return "down";
    if (dir == "down") return "up";
    return mb::oppositeCardinal(dir);
}

void queueConnectedDisplayCases(
    std::deque<BlockPos>&        queue,
    BlockPos const&              pos,
    DisplayCaseBlockState const& st
) {
    if (st.left) queue.push_back(offsetByDir6(pos, mb::counterClockwiseCardinal(st.cardinal)));
    if (st.right) queue.push_back(offsetByDir6(pos, mb::clockwiseCardinal(st.cardinal)));
    if (st.up) queue.push_back(BlockPos{pos.x, pos.y + 1, pos.z});
    if (st.down) queue.push_back(BlockPos{pos.x, pos.y - 1, pos.z});
}

struct BlockPosLess {
    bool operator()(BlockPos const& a, BlockPos const& b) const {
        return std::tie(a.x, a.y, a.z) < std::tie(b.x, b.y, b.z);
    }
};

void toggleDisplayCaseLock(Player& player, BlockSource& region, BlockPos const& startPos) {
    if (!isWithinHeightAndLoaded(region, startPos)) return;
    auto const& startBlock = region.getBlock(startPos);
    if (!mb::isDisplayCaseBlockName(startBlock.getTypeName())) return;

    auto const uid = player.getOrCreateUniqueID().rawID;
    auto const now = Clock::now();
    {
        std::lock_guard lock(mutex);
        auto it = lockToggleTimes.find(uid);
        if (it != lockToggleTimes.end() && now - it->second < std::chrono::milliseconds(150)) {
            return;
        }
        lockToggleTimes[uid] = now;
    }

    auto const startState  = readDisplayCaseState(startBlock);
    bool const targetLock  = !startState.locked;
    constexpr size_t kMaxGroupToggle = 512;

    std::deque<BlockPos>             queue;
    std::set<BlockPos, BlockPosLess> visited;
    queue.push_back(startPos);
    while (!queue.empty() && visited.size() < kMaxGroupToggle) {
        BlockPos const pos = queue.front();
        queue.pop_front();
        if (!visited.insert(pos).second) continue;
        if (!isWithinHeightAndLoaded(region, pos)) continue;
        auto const& block = region.getBlock(pos);
        if (!mb::isDisplayCaseBlockName(block.getTypeName())) continue;
        auto st = readDisplayCaseState(block);
        if (st.cardinal != startState.cardinal) continue;
        if (st.locked != targetLock) {
            st.locked = targetLock;
            if (auto perm = makeDisplayCasePerm(st)) {
                region.setBlock(pos, *perm, 3, nullptr, BlockChangeContext{});
            }
        }
        queueConnectedDisplayCases(queue, pos, st);
    }
    broadcastSound(
        region.getLevel(),
        static_cast<int>(region.getDimensionId()),
        startPos,
        "open.iron_door",
        0.8f,
        startState.locked ? 1.1f : 0.9f
    );
}

void dropAllDisplayCaseItems(
    BlockSource&                 region,
    BlockPos const&              pos,
    DisplayCaseBlockState const& st,
    mb::DisplayCaseData&         data
) {
    bool any = false;
    auto const step = mb::cardinalStep(st.cardinal);
    Vec3 const dropPos{
        static_cast<float>(pos.x + step.dx) + 0.5f,
        static_cast<float>(pos.y) + 0.5f,
        static_cast<float>(pos.z + step.dz) + 0.5f,
    };
    for (int slot = 0; slot < 16; ++slot) {
        auto& entry = data.slots[static_cast<size_t>(slot)];
        if (!entry) continue;
        ItemStack stack = storedSlotToItemStack(*entry);
        if (!stack.isNull()) {
            region.getLevel().getSpawner().spawnItem(region, stack, nullptr, dropPos, 10);
        }
        entry.reset();
        any = true;
    }
    if (any) {
        writeDisplayCaseData(region, pos, data);
    }
}

void handleServerDisplayCaseUse(
    Player&            player,
    BlockPos const&    pos,
    Block const&       block,
    std::optional<int> slot,
    HandSlot           handSlot
) {
    if (!isServerSidePlayer(player)) return;
    if (!player.isAlive() || player.isDead() || player.isSpectator()) return;
    if (!mb::isDisplayCaseBlockName(block.getTypeName())) return;

    auto& region = player.getDimensionBlockSource();
    if (!isWithinHeightAndLoaded(region, pos)) return;

    recordBlockInteract(player);
    player.stopUsingItem();

    if (block::workbench::isShiftInputHeld(player)) {
        if (!nbt::readGun(player.getSelectedItem())) {
            toggleDisplayCaseLock(player, region, pos);
        }
        return;
    }

    auto const st = readDisplayCaseState(block);
    if (st.locked || !slot || *slot < 0 || *slot >= 16) return;

    ItemStack const& held  = (handSlot == HandSlot::Offhand) ? player.getOffhandSlot() : player.getSelectedItem();
    auto             data  = readDisplayCaseData(region, pos);
    auto&            entry = data.slots[static_cast<size_t>(*slot)];
    if (!entry) {
        if (!held.isNull() && canPlaceItemOnDisplay(held)) {
            entry = itemStackToStoredSlot(held);
            writeDisplayCaseData(region, pos, data);
            consumeHandCount(player, handSlot, 1, "displaycase/add-item");
            broadcastSound(
                region.getLevel(), static_cast<int>(region.getDimensionId()), pos, "block.itemframe.add_item"
            );
        }
        return;
    }

    entry->rot = (entry->rot + 1) & 7;
    writeDisplayCaseData(region, pos, data);
    broadcastSound(region.getLevel(), static_cast<int>(region.getDimensionId()), pos, "block.itemframe.rotate_item");
}

bool handleServerDisplayCaseDestroy(
    Player&         player,
    BlockPos const& pos,
    Block const&    block,
    int             slot,
    bool            shiftHeldOverride
) {
    if (!isServerSidePlayer(player)) return false;
    if (!player.isAlive() || player.isDead() || player.isSpectator()) return false;
    if (!mb::isDisplayCaseBlockName(block.getTypeName())) return false;
    auto const st = readDisplayCaseState(block);
    if (st.locked || slot < 0 || slot >= 16) return false;

    auto& region = player.getDimensionBlockSource();
    if (!isWithinHeightAndLoaded(region, pos)) return false;

    auto  data  = readDisplayCaseData(region, pos);
    auto& entry = data.slots[static_cast<size_t>(slot)];
    if (!entry) return false;

    if (!player.isCreative() || shiftHeldOverride || block::workbench::isShiftInputHeld(player)) {
        ItemStack stack = storedSlotToItemStack(*entry);
        if (!stack.isNull()) {
            auto const step = mb::cardinalStep(st.cardinal);
            Vec3 const dropPos{
                static_cast<float>(pos.x + step.dx) + 0.5f,
                static_cast<float>(pos.y) + 0.5f,
                static_cast<float>(pos.z + step.dz) + 0.5f,
            };
            region.getLevel().getSpawner().spawnItem(region, stack, nullptr, dropPos, 10);
        }
    }
    entry.reset();
    writeDisplayCaseData(region, pos, data);
    broadcastSound(region.getLevel(), static_cast<int>(region.getDimensionId()), pos, "block.itemframe.remove_item");
    return true;
}

bool handleServerDisplayCaseDestroyCompat(Player& player, BlockPos const& pos, Block const& block, int slot) {
    return handleServerDisplayCaseDestroy(player, pos, block, slot, false);
}

// ---------------------------------------------------------------------------
// AmmoStorage logic
// ---------------------------------------------------------------------------

std::vector<net::AmmoStorageWireEntry> buildWireEntries(as::AmmoStorageState const& state) {
    std::vector<net::AmmoStorageWireEntry> out;
    out.reserve(state.entries.size());
    for (auto const& e : state.entries) {
        out.push_back(net::AmmoStorageWireEntry{
            e.id,
            e.key.ammoId,
            e.key.userDataJson,
            e.count,
            e.stackSize,
            state.remainingCapacity(e.key, e.stackSize),
        });
    }
    return out;
}

ItemStack makeAmmoStack(std::string_view ammoId, std::string_view userDataJson, int count) {
    ItemStack stack;
    stack.reinit(std::string(pack::itemType(pack::ItemKind::Ammo)), std::max(1, count), 0);
    if (stack.isNull()) return stack;
    std::unique_ptr<CompoundTag> tag;
    if (!userDataJson.empty()) {
        if (auto parsed = CompoundTag::fromSnbt(userDataJson)) {
            tag = std::make_unique<CompoundTag>(std::move(*parsed));
        }
    }
    if (!tag) tag = std::make_unique<CompoundTag>();
    (*tag)[nbt::AmmoId] = StringTag{std::string(ammoId)};
    stack.setUserData(std::move(tag));
    stack.serverInitNetId();
    return stack;
}

bool sameAmmoStackForMerge(ItemStack const& a, ItemStack const& b) {
    return a.getTypeName() == b.getTypeName() && a.getAuxValue() == b.getAuxValue() && a.hasSameUserData(b);
}

int maxStackLimitFor(ItemStack const& st, pack::GunPackRegistry const& packs) {
    if (st.isNull()) return 64;
    if (auto ammoId = nbt::readAmmoId(st)) {
        if (auto const* entry = packs.ammo(*ammoId)) {
            return pack::ammoStackLimit(entry->index.stackSize);
        }
        return as::MaxStackSizeDefault;
    }
    return std::clamp(static_cast<int>(st.getMaxStackSize()), 1, 64);
}

template <class Fn>
void forEachPlayerSlotMainFirst(int invSize, Fn&& fn) {
    int const mainEnd = std::min(invSize, 36);
    for (int slot = 9; slot < mainEnd; ++slot) {
        if (!fn(slot)) return;
    }
    int const hotbarEnd = std::min(invSize, 9);
    for (int slot = 0; slot < hotbarEnd; ++slot) {
        if (!fn(slot)) return;
    }
}

int insertStackMainInvFirst(
    Player&     player,
    ItemStack&  source,
    int         stackLimit,
    bool        dropOverflow,
    char const* reason
) {
    if (source.isNull() || source.mCount <= 0) return 0;
    auto&     inventory = player.getInventory();
    int const invSize   = inventory.getContainerSize();
    int const limit     = std::clamp(stackLimit, 1, 64);

    int remaining = static_cast<int>(source.mCount);
    int inserted  = 0;

    // Pass 1: merge into existing compatible stacks (main inventory 9..35, then hotbar 0..8).
    forEachPlayerSlotMainFirst(invSize, [&](int slot) {
        if (remaining <= 0) return false;
        auto const& cur = inventory.getItem(slot);
        if (cur.isNull() || !sameAmmoStackForMerge(cur, source)) return true;
        int const curCount = static_cast<int>(cur.mCount);
        int const add      = std::min(remaining, std::max(0, limit - curCount));
        if (add <= 0) return true;
        ItemStack next(cur);
        next.set(curCount + add);
        next.serverInitNetId();
        {
            debug::invwatch::ModWriteScope modWrite{reason, slot, &inventory};
            inventory.setItemWithForceBalance(slot, next, true);
        }
        nbt::sendTrackedInventorySlot(player, slot, curCount, reason);
        remaining -= add;
        inserted += add;
        return true;
    });

    // Pass 2: fill empty slots (main inventory 9..35, then hotbar 0..8).
    forEachPlayerSlotMainFirst(invSize, [&](int slot) {
        if (remaining <= 0) return false;
        auto const& cur = inventory.getItem(slot);
        if (!cur.isNull()) return true;
        int const add = std::min(remaining, limit);
        ItemStack next(source);
        next.set(add);
        next.serverInitNetId();
        {
            debug::invwatch::ModWriteScope modWrite{reason, slot, &inventory};
            inventory.setItemWithForceBalance(slot, next, true);
        }
        nbt::sendTrackedInventorySlot(player, slot, 0, reason);
        remaining -= add;
        inserted += add;
        return true;
    });

    source.set(remaining);
    if (dropOverflow && remaining > 0) {
        while (remaining > 0) {
            int const chunk = std::min(remaining, limit);
            ItemStack dropStack(source);
            dropStack.set(chunk);
            player.drop(dropStack, false);
            remaining -= chunk;
            inserted += chunk;
        }
        source.setNull(std::nullopt);
    }
    return inserted;
}

int insertAmmoIntoPlayerInventory(
    Player&          player,
    std::string_view ammoId,
    std::string_view userDataJson,
    int              amount,
    int              stackLimit,
    bool             dropOverflow,
    char const*      reason
) {
    if (amount <= 0) return 0;
    int const limit  = std::clamp(stackLimit, 1, 64);
    int       left   = amount;
    int       total  = 0;
    while (left > 0) {
        int const chunk = std::min(left, limit);
        ItemStack stack = makeAmmoStack(ammoId, userDataJson, chunk);
        if (stack.isNull()) break;
        int const moved = insertStackMainInvFirst(player, stack, limit, dropOverflow, reason);
        total += moved;
        left -= chunk;
        if (!dropOverflow && !stack.isNull()) break;
    }
    return total;
}

net::AmmoStorageCursorWire cursorToWire(ItemStack const& cursor) {
    if (cursor.isNull() || cursor.mCount <= 0) return {};
    net::AmmoStorageCursorWire out;
    out.empty    = false;
    out.itemName = cursor.getTypeName();
    out.count    = static_cast<int32_t>(cursor.mCount);
    out.aux      = cursor.getAuxValue();
    if (cursor.mUserData && !cursor.mUserData->empty()) {
        out.userDataSnbt = cursor.mUserData->toSnbt(SnbtFormat::Minimize);
    }
    return out;
}

void returnSessionCursorToPlayer(Player& player, ItemStack& cursor) {
    if (cursor.isNull() || cursor.mCount <= 0) {
        cursor.setNull(std::nullopt);
        return;
    }
    auto const packs = TaczMod::getInstance().gunPacksSnapshot();
    int const  limit = maxStackLimitFor(cursor, *packs);
    insertStackMainInvFirst(player, cursor, limit, true, "ammo-storage/cursor-return");
    cursor.setNull(std::nullopt);
}

void broadcastAmmoStorageContents(
    BlockSource const&        region,
    BlockPos const&           pos,
    as::AmmoStorageState const& state,
    int64_t                   skipPlayerUid = 0
) {
    int const dimId = static_cast<int>(region.getDimensionId());
    struct ViewerTarget {
        int64_t                    uid         = 0;
        int32_t                    containerId = 0;
        net::AmmoStorageCursorWire cursor;
    };
    std::vector<ViewerTarget> targets;
    {
        std::lock_guard lock(mutex);
        for (auto const& [uid, sess] : ammoStorageSessions) {
            if (uid == skipPlayerUid) continue;
            if (sess.dimId == dimId && sess.pos == pos) {
                targets.push_back({uid, sess.containerId, cursorToWire(sess.cursor)});
            }
        }
    }
    if (targets.empty()) return;

    auto const wireEntries = buildWireEntries(state);
    int64_t const used     = state.usedStacks();
    auto&         level    = const_cast<BlockSource&>(region).getLevel();
    for (auto const& t : targets) {
        if (auto* actor = level.fetchEntity(ActorUniqueID{t.uid}, false); actor && actor->isPlayer()) {
            net::AmmoStorageContentsPacket{t.containerId, state.capacityStacks, used, wireEntries, t.cursor}
                .sendTo(*static_cast<Player*>(actor));
        }
    }
}

void closeSessionsAtBlock(Level& level, int dimId, BlockPos const& pos) {
    struct ClosingSession {
        int64_t   uid = 0;
        bool      wasNative = false;
        ItemStack cursor;
    };
    std::vector<ClosingSession> toClose;
    {
        std::lock_guard lock(mutex);
        for (auto it = ammoStorageSessions.begin(); it != ammoStorageSessions.end();) {
            if (it->second.dimId == dimId && it->second.pos == pos) {
                toClose.push_back({it->first, it->second.nativeContainer, std::move(it->second.cursor)});
                it = ammoStorageSessions.erase(it);
            } else {
                ++it;
            }
        }
    }
    for (auto& c : toClose) {
        if (auto* actor = level.fetchEntity(ActorUniqueID{c.uid}, false); actor && actor->isPlayer()) {
            if (c.wasNative) {
                if (auto* sp = ServerPlayer::tryGetFromEntity(actor->getEntityContext(), false)) {
                    sp->initiateContainerClose();
                }
            }
            if (!c.cursor.isNull()) {
                returnSessionCursorToPlayer(*static_cast<Player*>(actor), c.cursor);
            }
        }
    }
}

std::string buildAmmoVariantTagJson(ItemStack const& src) {
    if (!src.mUserData || src.mUserData->empty()) return {};
    if (src.mUserData->size() == 1 && src.mUserData->contains(nbt::AmmoId, Tag::String)) {
        return {};
    }
    return src.mUserData->toSnbt(SnbtFormat::Minimize);
}

BlockPos offsetByFacingId(BlockPos const& pos, int face) {
    switch (face) {
    case 0: return BlockPos{pos.x, pos.y - 1, pos.z};
    case 1: return BlockPos{pos.x, pos.y + 1, pos.z};
    case 2: return BlockPos{pos.x, pos.y, pos.z - 1};
    case 3: return BlockPos{pos.x, pos.y, pos.z + 1};
    case 4: return BlockPos{pos.x - 1, pos.y, pos.z};
    case 5: return BlockPos{pos.x + 1, pos.y, pos.z};
    default: return pos;
    }
}

bool insertOneAmmoIntoHopperContainer(Container& container, ItemStack const& one, int stackLimit) {
    int const limit = std::clamp(std::min(stackLimit, container.getMaxStackSize()), 1, 64);
    int const size  = container.getContainerSize();
    for (int slot = 0; slot < size; ++slot) {
        ItemStack const& cur = container.getItem(slot);
        if (cur.isNull() || !sameAmmoStackForMerge(cur, one)) continue;
        if (static_cast<int>(cur.mCount) >= limit) continue;
        ItemStack next(cur);
        next.set(static_cast<int>(cur.mCount) + 1);
        container.setItem(slot, next);
        container.setContainerChanged(slot);
        return true;
    }
    for (int slot = 0; slot < size; ++slot) {
        ItemStack const& cur = container.getItem(slot);
        if (!cur.isNull()) continue;
        container.setItem(slot, one);
        container.setContainerChanged(slot);
        return true;
    }
    return false;
}

using HopperPushOutFn  = bool (Hopper::*)(BlockSource&, Container&, Vec3 const&, int);
using HopperPullAboveFn = bool (Hopper::*)(BlockSource&, Container&, Vec3 const&);
static_assert(std::is_same_v<decltype(&Hopper::_pushOutItems), HopperPushOutFn>);
static_assert(std::is_same_v<decltype(&Hopper::_tryPullInItemsFromAboveContainer), HopperPullAboveFn>);

LL_TYPE_INSTANCE_HOOK(
    AmmoStorageHopperPushHook,
    ll::memory::HookPriority::Normal,
    Hopper,
    &Hopper::_pushOutItems,
    bool,
    BlockSource& region,
    Container&   fromContainer,
    Vec3 const&  position,
    int          attachedFace
) {
    if (region.getLevel().isClientSide()) {
        return origin(region, fromContainer, position, attachedFace);
    }
    BlockPos const hopperPos{
        static_cast<int>(std::floor(position.x)),
        static_cast<int>(std::floor(position.y)),
        static_cast<int>(std::floor(position.z)),
    };
    BlockPos const targetPos = offsetByFacingId(hopperPos, attachedFace);
    if (!isWithinHeightAndLoaded(region, targetPos)) {
        return origin(region, fromContainer, position, attachedFace);
    }
    std::string const targetName = region.getBlock(targetPos).getTypeName();
    if (mb::isAmmoStorageBlockName(targetName)) {
        auto       state     = readAmmoStorageState(region, targetPos, targetName);
        int const  oldSignal = state.comparatorSignal();
        auto const packs     = TaczMod::getInstance().gunPacksSnapshot();
        int const  size      = fromContainer.getContainerSize();
        for (int slot = 0; slot < size; ++slot) {
            ItemStack const& src = fromContainer.getItem(slot);
            if (src.isNull()) continue;
            auto ammoId = nbt::readAmmoId(src);
            if (!ammoId) continue;

            auto const* ammoEntry  = packs->ammo(*ammoId);
            int const   stackLimit = ammoEntry ? pack::ammoStackLimit(ammoEntry->index.stackSize) : as::MaxStackSizeDefault;
            int const   sort       = ammoEntry ? ammoEntry->index.sort : std::numeric_limits<int>::max();

            as::AmmoVariantKey const key{ammoId->toString(), buildAmmoVariantTagJson(src)};
            if (state.insert(key, 1, stackLimit, sort) != 1) continue;

            ItemStack next(src);
            next.remove(1);
            fromContainer.setItem(slot, next);
            fromContainer.setContainerChanged(slot);

            writeAmmoStorageState(region, targetPos, state);
            if (state.comparatorSignal() != oldSignal) {
                notifyAmmoStorageComparators(region, targetPos);
            }
            broadcastAmmoStorageContents(region, targetPos, state);
            return true;
        }
        return false;
    }
    if (mb::isAnyTaczBlockName(targetName)) {
        // Never allow vanilla hoppers to touch DecoratedPotBlockActor::mContainedItem on TaCZ blocks.
        return false;
    }
    return origin(region, fromContainer, position, attachedFace);
}

LL_TYPE_INSTANCE_HOOK(
    AmmoStorageHopperPullAboveHook,
    ll::memory::HookPriority::Normal,
    Hopper,
    &Hopper::_tryPullInItemsFromAboveContainer,
    bool,
    BlockSource& region,
    Container&   toContainer,
    Vec3 const&  pos
) {
    if (region.getLevel().isClientSide()) {
        return origin(region, toContainer, pos);
    }
    BlockPos const abovePos{
        static_cast<int>(std::floor(pos.x)),
        static_cast<int>(std::floor(pos.y)) + 1,
        static_cast<int>(std::floor(pos.z)),
    };
    if (!isWithinHeightAndLoaded(region, abovePos)) {
        return origin(region, toContainer, pos);
    }
    std::string const aboveName = region.getBlock(abovePos).getTypeName();
    if (mb::isAmmoStorageBlockName(aboveName)) {
        auto       state     = readAmmoStorageState(region, abovePos, aboveName);
        int const  oldSignal = state.comparatorSignal();
        auto const packs     = TaczMod::getInstance().gunPacksSnapshot();

        for (auto const& entry : state.entries) {
            if (entry.count <= 0) continue;
            int stackLimit = std::clamp(entry.stackSize, 1, 64);
            if (auto parsedId = pack::ResourceId::parse(entry.key.ammoId)) {
                if (auto const* ammoEntry = packs->ammo(*parsedId)) {
                    stackLimit = pack::ammoStackLimit(ammoEntry->index.stackSize);
                }
            }
            ItemStack one = makeAmmoStack(entry.key.ammoId, entry.key.userDataJson, 1);
            if (one.isNull()) continue;
            if (!insertOneAmmoIntoHopperContainer(toContainer, one, stackLimit)) continue;

            state.extractEntry(entry.id, 1);
            writeAmmoStorageState(region, abovePos, state);
            if (state.comparatorSignal() != oldSignal) {
                notifyAmmoStorageComparators(region, abovePos);
            }
            broadcastAmmoStorageContents(region, abovePos, state);
            return true;
        }
        return false;
    }
    if (mb::isAnyTaczBlockName(aboveName)) {
        // Never allow vanilla hoppers to pull DecoratedPotBlockActor::mContainedItem from TaCZ blocks.
        return false;
    }
    return origin(region, toContainer, pos);
}

bool hopperPushHooked      = false;
bool hopperPullAboveHooked = false;

bool tryUpgradeAmmoStorageInWorld(
    Player&          player,
    BlockSource&     region,
    BlockPos const&  pos,
    Block const&     block,
    HandSlot         handSlot
) {
    std::string const curName = block.getTypeName();
    ItemStack const&  held    = (handSlot == HandSlot::Offhand) ? player.getOffhandSlot() : player.getSelectedItem();
    if (held.isNull()) return false;

    std::string_view nextBlockName;
    if (curName == mb::AmmoStorageBlockName && held.getTypeName() == "minecraft:gold_ingot") {
        nextBlockName = mb::AmmoStorageGoldBlockName;
    } else if (curName == mb::AmmoStorageGoldBlockName && held.getTypeName() == "minecraft:diamond") {
        nextBlockName = mb::AmmoStorageDiamondBlockName;
    } else {
        return false;
    }

    constexpr int kUpgradeCost = 8;
    if (!player.isCreative() && static_cast<int>(held.mCount) < kUpgradeCost) {
        return false;
    }

    auto const uid = player.getOrCreateUniqueID().rawID;
    auto const now = Clock::now();
    {
        std::lock_guard lock(mutex);
        auto it = upgradeInteractTimes.find(uid);
        if (it != upgradeInteractTimes.end() && now - it->second < std::chrono::milliseconds(150)) {
            return true;
        }
        upgradeInteractTimes[uid] = now;
    }

    std::string cardinal = "north";
    if (auto const& ser = block.mSerializationId.get(); ser.contains("states", Tag::Compound)) {
        auto const& states = ser["states"].get<CompoundTag>();
        if (states.contains("minecraft:cardinal_direction", Tag::String)) {
            cardinal = static_cast<std::string const&>(states["minecraft:cardinal_direction"]);
        }
    }

    auto state           = readAmmoStorageState(region, pos, curName);
    state.capacityStacks = mb::ammoStorageCapacityStacks(nextBlockName);
    if (auto perm = makeAmmoStoragePerm(nextBlockName, cardinal)) {
        region.setBlock(pos, *perm, 3, nullptr, BlockChangeContext{});
        writeAmmoStorageState(region, pos, state);
        if (auto* actor = region.getBlockEntity(pos); actor && actor->getType() == BlockActorType::DecoratedPot) {
            auto& vanilla = static_cast<VanillaBlockActor&>(*actor);
            region.fireBlockEntityChanged(vanilla);
            vanilla.refresh(region);
        }
        notifyAmmoStorageComparators(region, pos);
        broadcastAmmoStorageContents(region, pos, state);
        consumeHandCount(player, handSlot, kUpgradeCost, "ammo-storage/upgrade");
        broadcastSound(region.getLevel(), static_cast<int>(region.getDimensionId()), pos, "armor.equip_iron", 0.8f, 1.0f);
        return true;
    }
    return false;
}

void updateAmmoBoxHandSlot(Player& player, HandSlot handSlot, ItemStack const& updated, char const* reason) {
    if (handSlot == HandSlot::Offhand) {
        debug::invwatch::ModWriteScope modWrite{reason, -1, nullptr};
        player.setOffhandSlot(updated);
        return;
    }
    auto&     inventory = player.getInventory();
    int const slot      = player.getSelectedItemSlot();
    int const before    = static_cast<int>(inventory.getItem(slot).mCount);
    {
        debug::invwatch::ModWriteScope modWrite{reason, slot, &inventory};
        inventory.setItemWithForceBalance(slot, updated, true);
    }
    nbt::sendTrackedInventorySlot(player, slot, before, reason);
}

void openAmmoStorageScreen(Player& player, BlockSource const& region, BlockPos const& pos, std::string_view blockName) {
    auto const  state     = readAmmoStorageState(region, pos, blockName);
    int32_t     cid       = 0;
    ContainerID nativeCid = ContainerID::None;
    bool        useNative = false;
    bool        eligibleNative = false;
    auto*       sp        = ServerPlayer::tryGetFromEntity(player.getEntityContext(), false);
    {
        std::lock_guard lock(mutex);
        auto const      uid = player.getOrCreateUniqueID().rawID;
        if (auto it = ammoStorageSessions.find(uid); it != ammoStorageSessions.end()) {
            ItemStack leftover = std::move(it->second.cursor);
            ammoStorageSessions.erase(it);
            if (!leftover.isNull()) {
                returnSessionCursorToPlayer(player, leftover);
            }
        }
        cid = nextAmmoContainerId++;
        if (nextAmmoContainerId <= 0) nextAmmoContainerId = 1;
        eligibleNative = !ammoStorageHybridFallbackPlayers.contains(uid)
                      && sp != nullptr && sp->mContainerManager.get() == nullptr && !sp->isSleeping();
        ammoStorageSessions[uid] = AmmoStorageSession{
            static_cast<int>(region.getDimensionId()),
            pos,
            std::string(blockName),
            cid,
            ItemStack{},
            false,
            ContainerID::None,
        };
    }
    net::AmmoStorageOpenPacket{
        pos.x,
        pos.y,
        pos.z,
        std::string(blockName),
        cid,
        state.capacityStacks,
        state.usedStacks(),
        buildWireEntries(state),
        net::AmmoStorageCursorWire{},
    }
        .sendTo(player);
    if (eligibleNative && sp) {
        uint8_t const prevCounter = static_cast<uint8_t>(sp->mContainerCounter);
        sp->openInventory();
        if (static_cast<uint8_t>(sp->mContainerCounter) != prevCounter) {
            nativeCid = sp->mContainerCounter;
            useNative = true;
            std::lock_guard lock(mutex);
            auto const      uid = player.getOrCreateUniqueID().rawID;
            if (auto it = ammoStorageSessions.find(uid);
                it != ammoStorageSessions.end() && it->second.containerId == cid) {
                it->second.nativeContainer   = true;
                it->second.nativeContainerId = nativeCid;
            }
        }
    }
    logger().info(
        "[ammo-storage] open cid={} native={} nativeCid={} pos=({},{},{})",
        cid,
        useNative,
        static_cast<int>(nativeCid),
        pos.x,
        pos.y,
        pos.z
    );
}

void handleServerAmmoStorageUse(Player& player, BlockPos const& pos, Block const& block, HandSlot handSlot) {
    if (!isServerSidePlayer(player)) return;
    if (!player.isAlive() || player.isDead() || player.isSpectator()) return;
    std::string const blockName = block.getTypeName();
    if (!mb::isAmmoStorageBlockName(blockName)) return;

    auto& region = player.getDimensionBlockSource();
    if (!isWithinHeightAndLoaded(region, pos)) return;

    auto const   pPos = player.getPosition();
    double const dx   = static_cast<double>(pPos.x) - (pos.x + 0.5);
    double const dy   = static_cast<double>(pPos.y) - (pos.y + 0.5);
    double const dz   = static_cast<double>(pPos.z) - (pos.z + 0.5);
    if (dx * dx + dy * dy + dz * dz > 64.0) return;

    recordBlockInteract(player);
    player.stopUsingItem();

    ItemStack const& held = (handSlot == HandSlot::Offhand) ? player.getOffhandSlot() : player.getSelectedItem();
    if (auto box = nbt::readAmmoBox(held)) {
        auto const packs = TaczMod::getInstance().gunPacksSnapshot();
        auto       state = readAmmoStorageState(region, pos, blockName);
        int const  oldSignal = state.comparatorSignal();

        if (player.isSneaking()) {
            if (box->allTypeCreative || box->creative || model::ammobox::isEmptyAmmoId(box->ammoId)
                || box->ammoCount <= 0) {
                return;
            }
            int stackLimit = as::MaxStackSizeDefault;
            int sort       = std::numeric_limits<int>::max();
            if (auto parsedId = pack::ResourceId::parse(box->ammoId)) {
                if (auto const* ammoEntry = packs->ammo(*parsedId)) {
                    stackLimit = pack::ammoStackLimit(ammoEntry->index.stackSize);
                    sort       = ammoEntry->index.sort;
                }
            }
            std::string const       savedAmmoId = box->ammoId;
            as::AmmoVariantKey const key{savedAmmoId, ""};
            int64_t const            inserted = state.insert(key, box->ammoCount, stackLimit, sort);
            if (inserted <= 0) return;

            box->ammoCount -= static_cast<int32_t>(inserted);
            if (box->ammoCount <= 0) {
                box->ammoCount = 0;
                box->ammoId.clear();
            }
            ItemStack updated(held);
            nbt::writeAmmoBox(updated, *box);
            updateAmmoBoxHandSlot(player, handSlot, updated, "ammo-storage/unload-box");

            writeAmmoStorageState(region, pos, state);
            if (state.comparatorSignal() != oldSignal) notifyAmmoStorageComparators(region, pos);
            broadcastAmmoStorageContents(region, pos, state);

            std::string ammoDisplay = savedAmmoId;
            if (auto parsedId = pack::ResourceId::parse(savedAmmoId)) {
                std::string name = pack::itemName(*packs, {pack::ItemKind::Ammo, *parsedId}, "en_us");
                if (!name.empty()) ammoDisplay = std::move(name);
            }
            net::HudToastPacket{
                "message.tacz.ammo_storage.unloaded",
                {ammoDisplay, std::to_string(inserted)},
                savedAmmoId
            }
                .sendTo(player);
            broadcastSound(
                region.getLevel(), static_cast<int>(region.getDimensionId()), BlockPos{pPos}, "bundle.remove_one", 0.8f, 1.0f
            );
            return;
        }

        if (box->allTypeCreative || box->creative) return;
        if (model::ammobox::isEmptyAmmoId(box->ammoId)) {
            net::HudToastPacket{"message.tacz.ammo_storage.ammo_box_empty", {}}.sendTo(player);
            return;
        }
        int stackLimit = as::MaxStackSizeDefault;
        if (auto parsedId = pack::ResourceId::parse(box->ammoId)) {
            if (auto const* ammoEntry = packs->ammo(*parsedId)) {
                stackLimit = pack::ammoStackLimit(ammoEntry->index.stackSize);
            }
        }
        int32_t const maxCap = model::ammobox::maxCapacity(stackLimit, box->level, config::serverConfig().ammoBoxStackSize);
        int32_t const need   = std::max<int32_t>(0, maxCap - box->ammoCount);
        if (need <= 0) return;

        auto const extracted = state.extractByAmmoId(box->ammoId, need);
        if (extracted.count <= 0) {
            net::HudToastPacket{"message.tacz.ammo_storage.no_ammo_box_stock", {}}.sendTo(player);
            return;
        }

        box->ammoCount += static_cast<int32_t>(extracted.count);
        ItemStack updated(held);
        nbt::writeAmmoBox(updated, *box);
        updateAmmoBoxHandSlot(player, handSlot, updated, "ammo-storage/fill-box");

        writeAmmoStorageState(region, pos, state);
        if (state.comparatorSignal() != oldSignal) notifyAmmoStorageComparators(region, pos);
        broadcastAmmoStorageContents(region, pos, state);

        std::string ammoDisplay = box->ammoId;
        if (auto parsedId = pack::ResourceId::parse(box->ammoId)) {
            std::string name = pack::itemName(*packs, {pack::ItemKind::Ammo, *parsedId}, "en_us");
            if (!name.empty()) ammoDisplay = std::move(name);
        }
        net::HudToastPacket{
            "message.tacz.ammo_storage.picked",
            {ammoDisplay, std::to_string(extracted.count)},
            box->ammoId
        }
            .sendTo(player);
        broadcastSound(
            region.getLevel(), static_cast<int>(region.getDimensionId()), BlockPos{pPos}, "armor.equip_iron", 0.8f, 1.0f
        );
        return;
    }

    if (player.isSneaking()) {
        tryUpgradeAmmoStorageInWorld(player, region, pos, block, handSlot);
        return;
    }

    openAmmoStorageScreen(player, region, pos, blockName);
}

std::optional<int> handleServerAmmoStorageComparator(BlockSource& region, BlockPos const& pos, Block const& block) {
    if (!mb::isAmmoStorageBlockName(block.getTypeName())) return std::nullopt;
    auto const state = readAmmoStorageState(region, pos, block.getTypeName());
    return state.comparatorSignal();
}

void handleAmmoStorageClick(Player& player, net::AmmoStorageClickPacket const& packet) {
    if (!isServerSidePlayer(player) || !player.isAlive() || player.isDead() || player.isSpectator()) return;

    int64_t const      uid = player.getOrCreateUniqueID().rawID;
    AmmoStorageSession session;
    {
        std::lock_guard lock(mutex);
        auto it = ammoStorageSessions.find(uid);
        if (it == ammoStorageSessions.end()) return;
        if (it->second.containerId != packet.containerId
            || static_cast<int>(player.getDimensionId()) != it->second.dimId) {
            return;
        }
        session = it->second;
    }

    auto const   pPos = player.getPosition();
    double const dx   = static_cast<double>(pPos.x) - (session.pos.x + 0.5);
    double const dy   = static_cast<double>(pPos.y) - (session.pos.y + 0.5);
    double const dz   = static_cast<double>(pPos.z) - (session.pos.z + 0.5);
    auto& region = player.getDimensionBlockSource();
    if (dx * dx + dy * dy + dz * dz > 64.0
        || !isWithinHeightAndLoaded(region, session.pos)
        || !mb::isAmmoStorageBlockName(region.getBlock(session.pos).getTypeName())) {
        if (session.nativeContainer) {
            if (auto* sp = ServerPlayer::tryGetFromEntity(player.getEntityContext(), false)) {
                sp->initiateContainerClose();
            }
        }
        ItemStack leftoverCursor;
        {
            std::lock_guard lock(mutex);
            if (auto it = ammoStorageSessions.find(uid);
                it != ammoStorageSessions.end() && it->second.containerId == session.containerId) {
                leftoverCursor = std::move(it->second.cursor);
                ammoStorageSessions.erase(it);
            }
        }
        if (!leftoverCursor.isNull()) {
            returnSessionCursorToPlayer(player, leftoverCursor);
        }
        return;
    }
    auto const& block     = region.getBlock(session.pos);
    std::string blockName = block.getTypeName();

    auto       state          = readAmmoStorageState(region, session.pos, blockName);
    int const  oldSignal      = state.comparatorSignal();
    auto const packs          = TaczMod::getInstance().gunPacksSnapshot();
    auto&      inventory      = player.getInventory();
    int const  invSize        = std::min(inventory.getContainerSize(), 36);
    bool       storageChanged = false;

    bool const useNativeCursor = session.nativeContainer;
    ItemStack nativeCursor;
    ItemStack initialNativeCursor;
    if (useNativeCursor) {
        nativeCursor        = ItemStack(player.mPlayerUIContainer->getItem(static_cast<int>(PlayerUISlot::CursorSelected)));
        initialNativeCursor = ItemStack(nativeCursor);
    }
    ItemStack& activeCursor = useNativeCursor ? nativeCursor : session.cursor;

    auto setPlayerSlot = [&](int slot, ItemStack const& next, char const* reason) {
        int const before = static_cast<int>(inventory.getItem(slot).mCount);
        ItemStack st(next);
        if (!st.isNull() && st.mCount > 0) {
            st.serverInitNetId();
        }
        {
            debug::invwatch::ModWriteScope modWrite{reason, slot, &inventory};
            inventory.setItemWithForceBalance(slot, st, true);
        }
        nbt::sendTrackedInventorySlot(player, slot, before, reason);
    };

    auto depositStackIntoStorage = [&](ItemStack& src, int maxCount) -> int {
        if (src.isNull() || src.mCount <= 0) return 0;
        auto ammoId = nbt::readAmmoId(src);
        if (!ammoId) return 0;
        auto const* ammoEntry  = packs->ammo(*ammoId);
        int const   stackLimit = ammoEntry ? pack::ammoStackLimit(ammoEntry->index.stackSize) : as::MaxStackSizeDefault;
        int const   sort       = ammoEntry ? ammoEntry->index.sort : std::numeric_limits<int>::max();

        as::AmmoVariantKey const key{ammoId->toString(), buildAmmoVariantTagJson(src)};
        int const                want     = std::min(static_cast<int>(src.mCount), std::max(1, maxCount));
        int64_t const            inserted = state.insert(key, want, stackLimit, sort);
        if (inserted <= 0) return 0;
        src.remove(static_cast<int>(inserted));
        storageChanged = true;
        return static_cast<int>(inserted);
    };

    auto entryLimit = [&](as::AmmoStorageEntry const& entry) {
        int limit = std::clamp(entry.stackSize, 1, 64);
        if (auto parsedId = pack::ResourceId::parse(entry.key.ammoId)) {
            if (auto const* ammoEntry = packs->ammo(*parsedId)) {
                limit = pack::ammoStackLimit(ammoEntry->index.stackSize);
            }
        }
        return limit;
    };

    auto withdrawToCursor = [&](int entryId, bool halfStack) {
        if (!activeCursor.isNull()) return;
        int const idx = state.findIndexById(entryId);
        if (idx < 0) return;
        auto const&   entry       = state.entries[static_cast<size_t>(idx)];
        int const     limit       = entryLimit(entry);
        int64_t const maxOneStack = std::min<int64_t>(entry.count, static_cast<int64_t>(limit));
        int64_t const want        = halfStack ? (maxOneStack / 2 + maxOneStack % 2) : maxOneStack;
        if (want <= 0) return;

        std::string const ammoIdStr = entry.key.ammoId;
        std::string const tagStr    = entry.key.userDataJson;
        int64_t const     got       = state.extractEntry(entryId, want);
        if (got <= 0) return;
        activeCursor   = makeAmmoStack(ammoIdStr, tagStr, static_cast<int>(got));
        storageChanged = true;
    };

    auto withdrawToInventory = [&](int entryId) {
        int const idx = state.findIndexById(entryId);
        if (idx < 0) return;
        auto const&   entry       = state.entries[static_cast<size_t>(idx)];
        int const     limit       = entryLimit(entry);
        int64_t const maxOneStack = std::min<int64_t>(entry.count, static_cast<int64_t>(limit));
        if (maxOneStack <= 0) return;
        int const moved = insertAmmoIntoPlayerInventory(
            player,
            entry.key.ammoId,
            entry.key.userDataJson,
            static_cast<int>(maxOneStack),
            limit,
            false,
            "ammo-storage/withdraw"
        );
        if (moved > 0) {
            state.extractEntry(entryId, moved);
            storageChanged = true;
        }
    };

    auto moveBetweenInvAndHotbar = [&](int srcSlot) {
        ItemStack moving(inventory.getItem(srcSlot));
        if (moving.isNull()) return;
        int const limit   = maxStackLimitFor(moving, *packs);
        int const dstBeg  = srcSlot < 9 ? 9 : 0;
        int const dstEnd  = srcSlot < 9 ? invSize : std::min(invSize, 9);
        int       rem     = static_cast<int>(moving.mCount);
        bool      changed = false;

        for (int s = dstBeg; s < dstEnd && rem > 0; ++s) {
            auto const& cur = inventory.getItem(s);
            if (cur.isNull() || !sameAmmoStackForMerge(cur, moving)) continue;
            int const add = std::min(rem, std::max(0, limit - static_cast<int>(cur.mCount)));
            if (add <= 0) continue;
            ItemStack next(cur);
            next.set(static_cast<int>(cur.mCount) + add);
            setPlayerSlot(s, next, "ammo-storage/shift-move");
            rem -= add;
            changed = true;
        }
        for (int s = dstBeg; s < dstEnd && rem > 0; ++s) {
            if (!inventory.getItem(s).isNull()) continue;
            int const add = std::min(rem, limit);
            ItemStack next(moving);
            next.set(add);
            setPlayerSlot(s, next, "ammo-storage/shift-move");
            rem -= add;
            changed = true;
        }
        if (changed) {
            moving.set(rem);
            setPlayerSlot(srcSlot, moving, "ammo-storage/shift-move");
        }
    };

    auto const action = static_cast<net::AmmoStorageClickAction>(packet.action);
    switch (action) {
    case net::AmmoStorageClickAction::Pickup:
    case net::AmmoStorageClickAction::PickupHalf: {
        bool const isRight = (action == net::AmmoStorageClickAction::PickupHalf);
        if (packet.playerSlot >= 0 && packet.playerSlot < invSize) {
            int const        pSlot = packet.playerSlot;
            ItemStack const& cur   = inventory.getItem(pSlot);

            if (isRight) {
                auto playBundleSound = [&](char const* soundName) {
                    thread_local std::mt19937            rng{std::random_device{}()};
                    std::uniform_real_distribution<float> pitchDist(0.8f, 1.2f);
                    broadcastSound(
                        region.getLevel(),
                        static_cast<int>(region.getDimensionId()),
                        BlockPos{pPos},
                        soundName,
                        0.8f,
                        pitchDist(rng)
                    );
                };
                if (!activeCursor.isNull()) {
                    if (auto cursorBox = nbt::readAmmoBox(activeCursor)) {
                        if (cur.isNull()) {
                            if (model::ammobox::canExtractToEmptySlot(*cursorBox)) {
                                std::string const savedAmmoId = cursorBox->ammoId;
                                int               stackLimit  = as::MaxStackSizeDefault;
                                if (auto parsedId = pack::ResourceId::parse(savedAmmoId)) {
                                    if (auto const* ammoEntry = packs->ammo(*parsedId)) {
                                        stackLimit = pack::ammoStackLimit(ammoEntry->index.stackSize);
                                    }
                                }
                                auto const res = model::ammobox::applyRightClickEmptySlot(*cursorBox, stackLimit);
                                if (res.applied && res.extractedToSlot > 0) {
                                    ItemStack extractedStack = makeAmmoStack(savedAmmoId, "", res.extractedToSlot);
                                    if (!extractedStack.isNull()) {
                                        setPlayerSlot(pSlot, extractedStack, "ammo-storage/ammo-box-extract");
                                        nbt::writeAmmoBox(activeCursor, *cursorBox);
                                        playBundleSound("bundle.remove_one");
                                        break;
                                    }
                                }
                            }
                        } else if (auto const slotAmmoId = nbt::readAmmoId(cur);
                                   slotAmmoId && cur.getTypeName() == pack::itemType(pack::ItemKind::Ammo)
                                   && !cursorBox->allTypeCreative) {
                            int stackLimit = as::MaxStackSizeDefault;
                            if (auto const* ammoEntry = packs->ammo(*slotAmmoId)) {
                                stackLimit = pack::ammoStackLimit(ammoEntry->index.stackSize);
                            }
                            auto const res = model::ammobox::applyRightClickAmmoSlot(
                                *cursorBox, slotAmmoId->toString(), static_cast<int32_t>(cur.mCount), stackLimit, config::serverConfig().ammoBoxStackSize
                            );
                            if (res.applied && res.consumedFromSlot > 0) {
                                ItemStack rem(cur);
                                rem.remove(res.consumedFromSlot);
                                setPlayerSlot(pSlot, rem, "ammo-storage/ammo-box-deposit");
                                nbt::writeAmmoBox(activeCursor, *cursorBox);
                                playBundleSound("bundle.insert");
                                break;
                            }
                        }
                    } else if (!cur.isNull()) {
                        if (auto slotBox = nbt::readAmmoBox(cur)) {
                            if (auto const cursorAmmoId = nbt::readAmmoId(activeCursor);
                                cursorAmmoId && activeCursor.getTypeName() == pack::itemType(pack::ItemKind::Ammo)
                                && !slotBox->allTypeCreative) {
                                int stackLimit = as::MaxStackSizeDefault;
                                if (auto const* ammoEntry = packs->ammo(*cursorAmmoId)) {
                                    stackLimit = pack::ammoStackLimit(ammoEntry->index.stackSize);
                                }
                                auto const res = model::ammobox::applyRightClickAmmoSlot(
                                    *slotBox,
                                    cursorAmmoId->toString(),
                                    static_cast<int32_t>(activeCursor.mCount),
                                    stackLimit,
                                    config::serverConfig().ammoBoxStackSize
                                );
                                if (res.applied && res.consumedFromSlot > 0) {
                                    ItemStack updatedBox(cur);
                                    nbt::writeAmmoBox(updatedBox, *slotBox);
                                    setPlayerSlot(pSlot, updatedBox, "ammo-storage/ammo-box-deposit");
                                    activeCursor.remove(res.consumedFromSlot);
                                    playBundleSound("bundle.insert");
                                    break;
                                }
                            }
                        }
                    }
                }
            }

            if (activeCursor.isNull()) {
                if (!cur.isNull()) {
                    int const total = static_cast<int>(cur.mCount);
                    int const take  = isRight ? (total / 2 + total % 2) : total;
                    activeCursor    = ItemStack(cur);
                    activeCursor.set(take);
                    ItemStack rem(cur);
                    rem.remove(take);
                    setPlayerSlot(pSlot, rem, "ammo-storage/pickup");
                }
            } else if (cur.isNull()) {
                int const place = isRight ? 1 : static_cast<int>(activeCursor.mCount);
                ItemStack placed(activeCursor);
                placed.set(place);
                setPlayerSlot(pSlot, placed, "ammo-storage/place");
                activeCursor.remove(place);
            } else if (sameAmmoStackForMerge(cur, activeCursor)) {
                int const limit    = maxStackLimitFor(cur, *packs);
                int const headroom = std::max(0, limit - static_cast<int>(cur.mCount));
                int const want     = isRight ? 1 : static_cast<int>(activeCursor.mCount);
                int const add      = std::min(headroom, want);
                if (add > 0) {
                    ItemStack next(cur);
                    next.set(static_cast<int>(cur.mCount) + add);
                    setPlayerSlot(pSlot, next, "ammo-storage/merge");
                    activeCursor.remove(add);
                }
            } else {
                ItemStack swapped(cur);
                setPlayerSlot(pSlot, activeCursor, "ammo-storage/swap");
                activeCursor = std::move(swapped);
            }
        } else {
            if (!activeCursor.isNull()) {
                int const req = isRight ? 1 : static_cast<int>(activeCursor.mCount);
                depositStackIntoStorage(activeCursor, req);
            } else if (packet.entryId >= 0) {
                withdrawToCursor(packet.entryId, isRight);
            }
        }
        break;
    }

    case net::AmmoStorageClickAction::QuickMove:
        if (packet.entryId >= 0) {
            withdrawToInventory(packet.entryId);
        }
        break;

    case net::AmmoStorageClickAction::PlayerQuickMove:
        if (packet.playerSlot >= 0 && packet.playerSlot < invSize) {
            ItemStack src(inventory.getItem(packet.playerSlot));
            if (!src.isNull()) {
                if (nbt::readAmmoId(src)) {
                    if (depositStackIntoStorage(src, static_cast<int>(src.mCount)) > 0) {
                        setPlayerSlot(packet.playerSlot, src, "ammo-storage/deposit");
                    }
                } else {
                    moveBetweenInvAndHotbar(packet.playerSlot);
                }
            }
        }
        break;

    case net::AmmoStorageClickAction::DoubleClickGather:
        if (!activeCursor.isNull()) {
            int const limit = maxStackLimitFor(activeCursor, *packs);
            for (int pass = 0; pass < 2; ++pass) {
                forEachPlayerSlotMainFirst(invSize, [&](int slot) {
                    int const curCount = static_cast<int>(activeCursor.mCount);
                    if (curCount >= limit) return false;
                    ItemStack const& st = inventory.getItem(slot);
                    if (st.isNull() || !sameAmmoStackForMerge(st, activeCursor)) return true;
                    int const stCount = static_cast<int>(st.mCount);
                    if (pass == 0 && stCount >= limit) return true;
                    int const take = std::min(stCount, limit - curCount);
                    if (take <= 0) return true;
                    activeCursor.set(curCount + take);
                    ItemStack rem(st);
                    rem.remove(take);
                    setPlayerSlot(slot, rem, "ammo-storage/gather");
                    return true;
                });
            }
        }
        break;

    case net::AmmoStorageClickAction::HotbarSwap: {
        int const hotbarSlot = packet.auxParam;
        if (hotbarSlot < 0 || hotbarSlot >= 9 || hotbarSlot >= invSize) break;
        if (packet.playerSlot >= 0 && packet.playerSlot < invSize) {
            if (packet.playerSlot != hotbarSlot && activeCursor.isNull()) {
                ItemStack a(inventory.getItem(packet.playerSlot));
                ItemStack b(inventory.getItem(hotbarSlot));
                setPlayerSlot(packet.playerSlot, b, "ammo-storage/hotbar-swap");
                setPlayerSlot(hotbarSlot, a, "ammo-storage/hotbar-swap");
            }
        } else if (activeCursor.isNull()) {
            ItemStack const& hb = inventory.getItem(hotbarSlot);
            if (hb.isNull() && packet.entryId >= 0) {
                int const idx = state.findIndexById(packet.entryId);
                if (idx >= 0) {
                    auto const& entry = state.entries[static_cast<size_t>(idx)];
                    int const   limit = entryLimit(entry);
                    int64_t const want = std::min<int64_t>(entry.count, static_cast<int64_t>(limit));
                    std::string const ammoIdStr = entry.key.ammoId;
                    std::string const tagStr    = entry.key.userDataJson;
                    int64_t const     got       = state.extractEntry(packet.entryId, want);
                    if (got > 0) {
                        setPlayerSlot(
                            hotbarSlot, makeAmmoStack(ammoIdStr, tagStr, static_cast<int>(got)), "ammo-storage/hotbar-pull"
                        );
                        storageChanged = true;
                    }
                }
            } else if (!hb.isNull() && nbt::readAmmoId(hb)) {
                ItemStack hbCopy(hb);
                if (depositStackIntoStorage(hbCopy, static_cast<int>(hbCopy.mCount)) > 0) {
                    setPlayerSlot(hotbarSlot, hbCopy, "ammo-storage/hotbar-push");
                }
            }
        }
        break;
    }

    case net::AmmoStorageClickAction::DropOne:
    case net::AmmoStorageClickAction::DropAll: {
        bool const all = (action == net::AmmoStorageClickAction::DropAll);
        if (packet.playerSlot >= 0 && packet.playerSlot < invSize) {
            ItemStack const& st = inventory.getItem(packet.playerSlot);
            if (!st.isNull()) {
                int const dropCount = all ? static_cast<int>(st.mCount) : 1;
                ItemStack dropped(st);
                dropped.set(dropCount);
                ItemStack rem(st);
                rem.remove(dropCount);
                setPlayerSlot(packet.playerSlot, rem, "ammo-storage/drop");
                player.drop(dropped, false);
            }
        } else if (packet.entryId >= 0) {
            int const idx = state.findIndexById(packet.entryId);
            if (idx >= 0) {
                auto const&   entry     = state.entries[static_cast<size_t>(idx)];
                int const     limit     = entryLimit(entry);
                int64_t const want      = all ? std::min<int64_t>(entry.count, static_cast<int64_t>(limit)) : 1;
                std::string const ammoIdStr = entry.key.ammoId;
                std::string const tagStr    = entry.key.userDataJson;
                int64_t const     got       = state.extractEntry(packet.entryId, want);
                if (got > 0) {
                    player.drop(makeAmmoStack(ammoIdStr, tagStr, static_cast<int>(got)), false);
                    storageChanged = true;
                }
            }
        }
        break;
    }

    case net::AmmoStorageClickAction::DropCursorOne:
    case net::AmmoStorageClickAction::DropCursorAll:
        if (!activeCursor.isNull()) {
            int const dropCount =
                (action == net::AmmoStorageClickAction::DropCursorAll) ? static_cast<int>(activeCursor.mCount) : 1;
            ItemStack dropped(activeCursor);
            dropped.set(dropCount);
            activeCursor.remove(dropCount);
            player.drop(dropped, false);
        }
        break;

    case net::AmmoStorageClickAction::DragSplit:
        if (!activeCursor.isNull() && !packet.dragSlots.empty()) {
            int const        limit = maxStackLimitFor(activeCursor, *packs);
            std::vector<int> validSlots;
            validSlots.reserve(packet.dragSlots.size());
            for (int s : packet.dragSlots) {
                if (s < 0 || s >= invSize) continue;
                if (std::find(validSlots.begin(), validSlots.end(), s) != validSlots.end()) continue;
                ItemStack const& cur = inventory.getItem(s);
                if (!cur.isNull() && (!sameAmmoStackForMerge(cur, activeCursor) || static_cast<int>(cur.mCount) >= limit)) {
                    continue;
                }
                validSlots.push_back(s);
            }
            if (validSlots.empty()) break;

            bool const singlePerSlot = (packet.auxParam == 1);
            int const  perSlot =
                singlePerSlot ? 1 : (static_cast<int>(activeCursor.mCount) / static_cast<int>(validSlots.size()));
            if (perSlot <= 0) break;

            for (int s : validSlots) {
                if (activeCursor.isNull() || activeCursor.mCount <= 0) break;
                ItemStack const& cur      = inventory.getItem(s);
                int const        curCount = cur.isNull() ? 0 : static_cast<int>(cur.mCount);
                int const        headroom = std::max(0, limit - curCount);
                int const        add =
                    std::min({headroom, perSlot, static_cast<int>(activeCursor.mCount)});
                if (add <= 0) continue;
                ItemStack next = cur.isNull() ? ItemStack(activeCursor) : ItemStack(cur);
                next.set(curCount + add);
                setPlayerSlot(s, next, "ammo-storage/drag-split");
                activeCursor.remove(add);
            }
        }
        break;
    }

    if (storageChanged) {
        writeAmmoStorageState(region, session.pos, state);
        if (state.comparatorSignal() != oldSignal) {
            notifyAmmoStorageComparators(region, session.pos);
        }
    }

    bool activeSession = false;
    {
        std::lock_guard lock(mutex);
        if (auto it = ammoStorageSessions.find(uid);
            it != ammoStorageSessions.end() && it->second.containerId == session.containerId) {
            it->second.cursor = useNativeCursor ? ItemStack{} : activeCursor;
            activeSession     = true;
        }
    }
    if (!activeSession) {
        if (!activeCursor.isNull()) {
            returnSessionCursorToPlayer(player, activeCursor);
        }
        return;
    }

    if (useNativeCursor) {
        bool const sameStack = activeCursor.isNull() == initialNativeCursor.isNull()
                            && activeCursor.mCount == initialNativeCursor.mCount
                            && (activeCursor.isNull()
                                || (activeCursor.sameItemAndAuxAndBlockData(initialNativeCursor)
                                    && activeCursor.hasSameUserData(initialNativeCursor)));
        if (!sameStack) {
            if (!activeCursor.isNull() && activeCursor.mCount > 0) {
                activeCursor.serverInitNetId();
                player.setPlayerUIItem(PlayerUISlot::CursorSelected, activeCursor, true);
            } else {
                player.setPlayerUIItem(PlayerUISlot::CursorSelected, ItemStack::EMPTY_ITEM(), true);
            }
            InventorySlotPacket cursorPkt{InventorySlotPacketPayload{
                ContainerID::PlayerOnlyUi,
                static_cast<int>(PlayerUISlot::CursorSelected),
                player.mPlayerUIContainer->getItem(static_cast<int>(PlayerUISlot::CursorSelected)),
            }};
            player.sendNetworkPacket(cursorPkt);
        }
    }

    net::AmmoStorageContentsPacket{
        session.containerId,
        state.capacityStacks,
        state.usedStacks(),
        buildWireEntries(state),
        useNativeCursor ? net::AmmoStorageCursorWire{} : cursorToWire(session.cursor),
    }
        .sendTo(player);

    if (storageChanged) {
        broadcastAmmoStorageContents(region, session.pos, state, uid);
    }
}

void handleAmmoStorageClose(Player& player, net::AmmoStorageClosePacket const& packet) {
    if (!isServerSidePlayer(player)) return;
    if (packet.containerId == -2) {
        logger().info("[ammo-storage] fallback (-2) received from player {}", player.getRealName());
        bool wasNative = false;
        {
            std::lock_guard lock(mutex);
            int64_t const   uid = player.getOrCreateUniqueID().rawID;
            ammoStorageHybridFallbackPlayers.insert(uid);
            if (auto it = ammoStorageSessions.find(uid); it != ammoStorageSessions.end()) {
                wasNative                    = it->second.nativeContainer;
                it->second.nativeContainer   = false;
                it->second.nativeContainerId = ContainerID::None;
            }
        }
        if (wasNative) {
            if (auto* sp = ServerPlayer::tryGetFromEntity(player.getEntityContext(), false)) {
                sp->initiateContainerClose();
            }
        }
        return;
    }
    ItemStack cursor;
    bool      wasNative = false;
    bool      found     = false;
    {
        std::lock_guard lock(mutex);
        int64_t const   uid = player.getOrCreateUniqueID().rawID;
        if (auto it = ammoStorageSessions.find(uid); it != ammoStorageSessions.end()) {
            if (packet.containerId <= 0 || it->second.containerId == packet.containerId) {
                cursor    = std::move(it->second.cursor);
                wasNative = it->second.nativeContainer;
                ammoStorageSessions.erase(it);
                found = true;
            }
        }
    }
    if (wasNative) {
        if (auto* sp = ServerPlayer::tryGetFromEntity(player.getEntityContext(), false)) {
            sp->initiateContainerClose();
        }
    }
    if (found && !wasNative && !cursor.isNull()) {
        returnSessionCursorToPlayer(player, cursor);
    }
}

void handleAmmoBoxSlotAction(Player& player, net::AmmoBoxSlotActionPacket const& packet) {
    if (!isServerSidePlayer(player) || !player.isAlive() || player.isDead() || player.isSpectator()) return;

    ItemStack cursor(player.mPlayerUIContainer->getItem(static_cast<int>(PlayerUISlot::CursorSelected)));
    auto      box = nbt::readAmmoBox(cursor);
    if (!box) return;

    auto const packs  = TaczMod::getInstance().gunPacksSnapshot();
    auto&      region = player.getDimensionBlockSource();
    auto const pPos   = player.getPosition();

    auto syncCursor = [&](ItemStack const& nextCursor) {
        ItemStack st(nextCursor);
        if (!st.isNull() && st.mCount > 0) {
            st.serverInitNetId();
            player.setPlayerUIItem(PlayerUISlot::CursorSelected, st, true);
        } else {
            player.setPlayerUIItem(PlayerUISlot::CursorSelected, ItemStack::EMPTY_ITEM(), true);
        }
        InventorySlotPacket cursorPkt{InventorySlotPacketPayload{
            ContainerID::PlayerOnlyUi,
            static_cast<int>(PlayerUISlot::CursorSelected),
            player.mPlayerUIContainer->getItem(static_cast<int>(PlayerUISlot::CursorSelected)),
        }};
        player.sendNetworkPacket(cursorPkt);
    };

    auto applyMutation = [&](ItemStack const& slotItem, auto&& writeSlot) {
        if (slotItem.isNull()) {
            if (!model::ammobox::canExtractToEmptySlot(*box)) return;
            std::string const savedAmmoId = box->ammoId;
            int               stackLimit  = as::MaxStackSizeDefault;
            if (auto parsedId = pack::ResourceId::parse(savedAmmoId)) {
                if (auto const* ammoEntry = packs->ammo(*parsedId)) {
                    stackLimit = pack::ammoStackLimit(ammoEntry->index.stackSize);
                }
            }
            auto const res = model::ammobox::applyRightClickEmptySlot(*box, stackLimit);
            if (!res.applied || res.extractedToSlot <= 0) return;

            ItemStack extractedStack = makeAmmoStack(savedAmmoId, "", res.extractedToSlot);
            if (extractedStack.isNull()) return;
            writeSlot(extractedStack, 0, "ammo-box/extract");

            nbt::writeAmmoBox(cursor, *box);
            syncCursor(cursor);

            thread_local std::mt19937            rng{std::random_device{}()};
            std::uniform_real_distribution<float> pitchDist(0.8f, 1.2f);
            broadcastSound(
                region.getLevel(), static_cast<int>(region.getDimensionId()), BlockPos{pPos}, "bundle.remove_one", 0.8f, pitchDist(rng)
            );
            return;
        }

        auto const slotAmmoId = nbt::readAmmoId(slotItem);
        if (!slotAmmoId || slotItem.getTypeName() != pack::itemType(pack::ItemKind::Ammo)) return;
        int stackLimit = as::MaxStackSizeDefault;
        if (auto const* ammoEntry = packs->ammo(*slotAmmoId)) {
            stackLimit = pack::ammoStackLimit(ammoEntry->index.stackSize);
        }

        auto const res = model::ammobox::applyRightClickAmmoSlot(
            *box, slotAmmoId->toString(), static_cast<int32_t>(slotItem.mCount), stackLimit, config::serverConfig().ammoBoxStackSize
        );
        if (!res.applied) return;

        if (res.consumedFromSlot > 0) {
            int const before = static_cast<int>(slotItem.mCount);
            ItemStack rem(slotItem);
            rem.remove(res.consumedFromSlot);
            if (!rem.isNull() && rem.mCount > 0) {
                rem.serverInitNetId();
            }
            writeSlot(rem, before, "ammo-box/deposit");
        }

        nbt::writeAmmoBox(cursor, *box);
        syncCursor(cursor);

        thread_local std::mt19937            rng{std::random_device{}()};
        std::uniform_real_distribution<float> pitchDist(0.8f, 1.2f);
        broadcastSound(
            region.getLevel(), static_cast<int>(region.getDimensionId()), BlockPos{pPos}, "bundle.insert", 0.8f, pitchDist(rng)
        );
    };

    if (packet.containerEnum == 0) {
        auto&     inventory = player.getInventory();
        int const invSize   = std::min(inventory.getContainerSize(), 36);
        if (packet.playerSlot < 0 || packet.playerSlot >= invSize) return;
        ItemStack const& slotItem = inventory.getItem(packet.playerSlot);
        applyMutation(slotItem, [&](ItemStack const& nextSlot, int before, char const* reason) {
            {
                debug::invwatch::ModWriteScope modWrite{reason, packet.playerSlot, &inventory};
                inventory.setItemWithForceBalance(packet.playerSlot, nextSlot, true);
            }
            nbt::sendTrackedInventorySlot(player, packet.playerSlot, before, reason);
        });
        return;
    }

    auto const enumName = static_cast<ContainerEnumName>(packet.containerEnum);
    if (enumName != ContainerEnumName::LevelEntityContainer
        && enumName != ContainerEnumName::ShulkerBoxContainer
        && enumName != ContainerEnumName::BarrelContainer
        && enumName != ContainerEnumName::CrafterLevelEntityContainer) {
        return;
    }
    auto mgr = player.mContainerManager.get();
    if (!mgr || !mgr->isValid(8.0f)) return;
    auto const cid = mgr->getContainerId();
    if (cid == ContainerID::None || cid == ContainerID::Inventory) return;
    auto model = mgr->_getContainer(enumName);
    if (!model || !model->isValid() || model->mFullContainerName->mDynamicId->has_value()
        || model->mFullContainerName->mName != enumName) {
        return;
    }
    if (packet.playerSlot < 0 || packet.playerSlot >= model->getContainerSize()
        || model->isSlotDisabled(packet.playerSlot)) {
        return;
    }
    ItemStack const& slotItem = model->getItemStack(packet.playerSlot);
    applyMutation(slotItem, [&](ItemStack const& nextSlot, int, char const*) {
        ItemStack toWrite(nextSlot);
        if (!toWrite.isNull() && toWrite.mCount > 0) {
            toWrite.serverInitNetId();
        }
        model->setItem(packet.playerSlot, toWrite);
        mgr->broadcastChanges();
    });
}

void handleAmmoStorageInteract(Player& player, net::AmmoStorageInteractPacket const& packet) {
    if (!isServerSidePlayer(player) || !player.isAlive() || player.isDead() || player.isSpectator()) return;

    BlockPos const pos{packet.x, packet.y, packet.z};
    auto const     pPos = player.getPosition();
    double const   dx   = static_cast<double>(pPos.x) - (pos.x + 0.5);
    double const   dy   = static_cast<double>(pPos.y) - (pos.y + 0.5);
    double const   dz   = static_cast<double>(pPos.z) - (pos.z + 0.5);
    if (dx * dx + dy * dy + dz * dz > 36.0) return;

    auto&          region      = player.getDimensionBlockSource();
    uint64_t const currentTick = region.getLevel().getCurrentTick().tickID;
    int64_t const  uid         = player.getOrCreateUniqueID().rawID;
    {
        std::lock_guard lock(mutex);
        auto it = ammoInteractLastTicks.find(uid);
        if (it != ammoInteractLastTicks.end() && currentTick - it->second < 5) {
            return;
        }
        ammoInteractLastTicks[uid] = currentTick;
    }

    if (!isWithinHeightAndLoaded(region, pos)) return;
    auto const&       block     = region.getBlock(pos);
    std::string const blockName = block.getTypeName();
    if (!mb::isAmmoStorageBlockName(blockName)) return;

    auto const gunState = nbt::readGun(player.getSelectedItem());
    if (!gunState) return;
    auto const  packs    = TaczMod::getInstance().gunPacksSnapshot();
    auto const* gunEntry = packs->gun(gunState->gunId);
    if (!gunEntry || !gunEntry->data.ammoId) return;
    pack::ResourceId const ammoId = *gunEntry->data.ammoId;

    auto      state     = readAmmoStorageState(region, pos, blockName);
    int const oldSignal = state.comparatorSignal();

    auto const* ammoEntry  = packs->ammo(ammoId);
    int const   stackLimit = ammoEntry ? pack::ammoStackLimit(ammoEntry->index.stackSize) : as::MaxStackSizeDefault;
    auto const  extracted  = state.extractByAmmoId(ammoId.toString(), stackLimit);
    if (extracted.count <= 0) {
        net::HudToastPacket{"message.tacz.ammo_storage.no_gun_stock", {}}.sendTo(player);
        return;
    }

    insertAmmoIntoPlayerInventory(
        player,
        ammoId.toString(),
        extracted.userDataJson,
        static_cast<int>(extracted.count),
        stackLimit,
        true,
        "ammo-storage/quick-pick"
    );
    writeAmmoStorageState(region, pos, state);
    if (state.comparatorSignal() != oldSignal) {
        notifyAmmoStorageComparators(region, pos);
    }
    broadcastAmmoStorageContents(region, pos, state);

    int64_t accumulated = extracted.count;
    {
        std::lock_guard lock(mutex);
        auto&           fb = ammoPickFeedback[uid];
        if (currentTick - fb.lastTick <= 20 && fb.lastAmmoId == ammoId.toString()) {
            accumulated = fb.accumulatedCount + extracted.count;
        }
        fb.lastTick         = currentTick;
        fb.lastAmmoId       = ammoId.toString();
        fb.accumulatedCount = accumulated;
    }

    std::string ammoDisplay = pack::itemName(*packs, {pack::ItemKind::Ammo, ammoId}, "en_us");
    if (ammoDisplay.empty()) ammoDisplay = ammoId.toString();
    net::HudToastPacket{
        "message.tacz.ammo_storage.picked",
        {ammoDisplay, std::to_string(accumulated)},
        ammoId.toString()
    }
        .sendTo(player);

    broadcastSound(
        region.getLevel(), static_cast<int>(region.getDimensionId()), BlockPos{pPos}, "armor.equip_iron", 0.8f, 1.0f
    );
}

class AmmoStorageClickHandler final
: public ll::network::PacketHandlerBase<AmmoStorageClickHandler, net::AmmoStorageClickPacket> {
public:
    void handlePacket(
        NetworkIdentifier const&             id,
        NetEventCallback&,
        ll::network::PacketSide,
        net::AmmoStorageClickPacket const&   packet
    ) const {
        if (auto* player = senderOf(id, packet.mSenderSubId)) {
            handleAmmoStorageClick(*player, packet);
        }
    }
};

class AmmoStorageCloseHandler final
: public ll::network::PacketHandlerBase<AmmoStorageCloseHandler, net::AmmoStorageClosePacket> {
public:
    void handlePacket(
        NetworkIdentifier const&             id,
        NetEventCallback&,
        ll::network::PacketSide,
        net::AmmoStorageClosePacket const&   packet
    ) const {
        if (auto* player = senderOf(id, packet.mSenderSubId)) {
            handleAmmoStorageClose(*player, packet);
        }
    }
};

class AmmoStorageInteractHandler final
: public ll::network::PacketHandlerBase<AmmoStorageInteractHandler, net::AmmoStorageInteractPacket> {
public:
    void handlePacket(
        NetworkIdentifier const&              id,
        NetEventCallback&,
        ll::network::PacketSide,
        net::AmmoStorageInteractPacket const& packet
    ) const {
        if (auto* player = senderOf(id, packet.mSenderSubId)) {
            handleAmmoStorageInteract(*player, packet);
        }
    }
};

class AmmoBoxSlotActionHandler final
: public ll::network::PacketHandlerBase<AmmoBoxSlotActionHandler, net::AmmoBoxSlotActionPacket> {
public:
    void handlePacket(
        NetworkIdentifier const&             id,
        NetEventCallback&,
        ll::network::PacketSide,
        net::AmmoBoxSlotActionPacket const&  packet
    ) const {
        if (auto* player = senderOf(id, packet.mSenderSubId)) {
            handleAmmoBoxSlotAction(*player, packet);
        }
    }
};

class DisplaySlotRemoveHandler final
: public ll::network::PacketHandlerBase<DisplaySlotRemoveHandler, net::DisplaySlotRemovePacket> {
public:
    void handlePacket(
        NetworkIdentifier const&           id,
        NetEventCallback&,
        ll::network::PacketSide,
        net::DisplaySlotRemovePacket const& packet
    ) const {
        auto* player = senderOf(id, packet.mSenderSubId);
        if (!player || !isServerSidePlayer(*player)) return;
        if (!player->isAlive() || player->isDead() || player->isSpectator()) return;
        if (nbt::readGun(player->getSelectedItem())) return;

        BlockPos const pos{packet.x, packet.y, packet.z};
        auto const&    eye = player->getEyePos();
        double const   dx  = static_cast<double>(eye.x) - (static_cast<double>(pos.x) + 0.5);
        double const   dy  = static_cast<double>(eye.y) - (static_cast<double>(pos.y) + 0.5);
        double const   dz  = static_cast<double>(eye.z) - (static_cast<double>(pos.z) + 0.5);
        if (dx * dx + dy * dy + dz * dz > 7.5 * 7.5) return;

        auto& region = player->getDimensionBlockSource();
        if (!isWithinHeightAndLoaded(region, pos)) return;
        auto const&        block = region.getBlock(pos);
        std::string const& name  = block.getTypeName();
        if (mb::isPegboardBlockName(name)) {
            handleServerPegboardDestroy(*player, pos, block, packet.slot, packet.shiftHeld);
        } else if (mb::isDisplayCaseBlockName(name)) {
            handleServerDisplayCaseDestroy(*player, pos, block, packet.slot, packet.shiftHeld);
        }
    }
};

// ---------------------------------------------------------------------------
// Target helpers
// ---------------------------------------------------------------------------

void setTargetPairState(
    BlockSource&     region,
    BlockPos const&  lowerPos,
    std::string_view cardinal,
    bool             stand,
    int              power
) {
    if (auto lowerPerm = makeTargetPerm(cardinal, 0, stand, power)) {
        if (isWithinHeightAndLoaded(region, lowerPos)
            && mb::isTargetBlockName(region.getBlock(lowerPos).getTypeName())) {
            region.setBlock(lowerPos, *lowerPerm, 3, nullptr, BlockChangeContext{});
        }
    }
    BlockPos const upperPos{lowerPos.x, lowerPos.y + 1, lowerPos.z};
    if (auto upperPerm = makeTargetPerm(cardinal, 1, stand, power)) {
        if (isWithinHeightAndLoaded(region, upperPos)
            && mb::isTargetBlockName(region.getBlock(upperPos).getTypeName())) {
            region.setBlock(upperPos, *upperPerm, 3, nullptr, BlockChangeContext{});
        }
    }
    if (stand && isWithinHeightAndLoaded(region, lowerPos)) {
        writeTargetResetTick(region, lowerPos, std::nullopt);
    }
}

void handleServerStatueUse(Player& player, BlockPos const& pos, Block const& block, HandSlot handSlot) {
    if (!isServerSidePlayer(player)) return;
    if (block::workbench::isShiftInputHeld(player) || !player.isAlive() || player.isDead() || player.isSpectator()) return;
    if (!mb::isStatueBlockName(block.getTypeName())) return;

    recordBlockInteract(player);
    player.stopUsingItem();

    auto&          region   = player.getDimensionBlockSource();
    auto const     state    = readDecoState(block);
    BlockPos const lowerPos = lowerOf(pos, state);
    if (!isWithinHeightAndLoaded(region, lowerPos)) return;

    auto* actor = region.getBlockEntity(lowerPos);
    if (!actor || actor->getType() != BlockActorType::DecoratedPot) return;
    auto& pot     = static_cast<DecoratedPotBlockActor&>(*actor);
    auto& vanilla = static_cast<VanillaBlockActor&>(*actor);

    ItemStack const& held = (handSlot == HandSlot::Offhand) ? player.getOffhandSlot() : player.getSelectedItem();
    if (!held.isNull()) {
        if (auto gunState = nbt::readGun(held)) {
            dropStatueGun(region, lowerPos, state.cardinal);

            ItemStack copy(held);
            copy.set(1);
            pot.setItem(0, copy);
            pot.mSherdItemNames->at(0) = mb::encodeStatueGunVisual(buildStatueGunVisual(copy, *gunState));
            vanilla.setChanged();
            region.fireBlockEntityChanged(vanilla);
            vanilla.refresh(region);

            consumeHandCount(player, handSlot, 1, "statue/mount");
            logger().info(
                "[statue] {} mounted {} at ({},{},{})",
                player.getRealName(),
                gunState->gunId.toString(),
                lowerPos.x,
                lowerPos.y,
                lowerPos.z
            );
            return;
        }
        return;
    }

    dropStatueGun(region, lowerPos, state.cardinal);
}

} // namespace

bool shouldSuppressUseItem(Player const& player) {
    if (player.isClientSide() || !ll::service::getLevel()) return false;
    auto const uid = const_cast<Player&>(player).getOrCreateUniqueID().rawID;
    auto const now = Clock::now();
    std::lock_guard lock(mutex);
    auto it = statueInteractTimes.find(uid);
    if (it == statueInteractTimes.end()) return false;
    return now - it->second < std::chrono::milliseconds(450);
}

bool placeDebugPegboardWithGuns(
    BlockSource&                                                           region,
    BlockPos const&                                                        pos,
    std::string_view                                                       cardinal,
    std::array<std::optional<mb::StoredDisplaySlot>, 32> const&            slots
) {
    if (!isWithinHeightAndLoaded(region, pos)) return false;
    auto perm = makePegboardPerm(mb::GunPegboardBlockName, cardinal, false, mb::PegboardShape::Straight);
    if (!perm) return false;
    if (!region.setBlock(pos, *perm, 3, nullptr, BlockChangeContext{})) return false;

    mb::PegboardData data;
    data.slotShape = mb::PegboardShape::Straight;
    data.slots     = slots;
    return writePegboardData(region, pos, data);
}

void broadcastTargetHitSound(Level& level, int dimId, BlockPos const& pos) {
    int const dist = config::serverConfig().targetSoundDistance;
    if (dist <= 0) return;
    thread_local std::mt19937            rng{std::random_device{}()};
    std::uniform_real_distribution<float> pitchDist(0.9f, 1.0f);
    float const                           pitch = pitchDist(rng);
    double const                          cx    = pos.x + 0.5;
    double const                          cy    = pos.y + 0.5;
    double const                          cz    = pos.z + 0.5;
    BlockPos const                        wirePos{pos.x * 8 + 4, pos.y * 8 + 4, pos.z * 8 + 4};
    level.forEachPlayer([&](Player& viewer) {
        if (static_cast<int>(viewer.getDimensionId()) != dimId) return true;
        auto const       hp = viewer.getHeadPos();
        glm::dvec3 const delta{hp.x - cx, hp.y - cy, hp.z - cz};
        float const      gain = tacz::sound::targetHitLinearGain(glm::length(delta), dist);
        if (gain <= 1.0e-4f) return true;
        PlaySoundPacket soundPkt;
        soundPkt.mName                     = "tacz.target_block_hit";
        soundPkt.mPos                      = wirePos;
        soundPkt.mVolume                   = gain;
        soundPkt.mPitch                    = pitch;
        soundPkt.mLoopCount                = 0;
        soundPkt.mBypassListenerRangeCheck = true;
        soundPkt.sendTo(viewer);
        return true;
    });
}

void trackTargetMinecartHurt(Actor& target, int initialIntegrity) {
    int64_t const uid = target.getOrCreateUniqueID().rawID;
    std::lock_guard lock(mutex);
    targetMinecartTrackedIntegrity[uid] = std::clamp(initialIntegrity, 1, 39);
}

void knockTargetDown(
    Level&                level,
    BlockSource&          region,
    BlockPos const&       hitBlockPos,
    Block const&          struckBlock,
    uint8_t               hitFace,
    glm::dvec3 const&     hitPos,
    std::optional<float>  bulletDamage,
    Actor*                shooter
) {
    if (!mb::isTargetBlockName(struckBlock.getTypeName())) return;
    auto const state = readDecoState(struckBlock);
    if (!state.stand || !mb::isTargetFrontFace(state.cardinal, hitFace)) return;

    bool const     isUpper  = (state.part == 1);
    BlockPos const lowerPos = lowerOf(hitBlockPos, state);
    if (!isWithinHeightAndLoaded(region, lowerPos)) return;

    int const score = mb::targetRedstoneStrength(hitPos, hitFace, isUpper);
    setTargetPairState(region, lowerPos, state.cardinal, false, score);

    uint64_t const currentTick = level.getCurrentTick().tickID;
    uint64_t const resetAtTick = currentTick + static_cast<uint64_t>(mb::TargetResetTicks);
    int const      dimId       = static_cast<int>(region.getDimensionId());
    writeTargetResetTick(region, lowerPos, resetAtTick);
    {
        std::lock_guard lock(mutex);
        pendingResets[{dimId, lowerPos.x, lowerPos.y, lowerPos.z}] = PendingTargetReset{resetAtTick};
    }

    if (bulletDamage && shooter && shooter->isPlayer()) {
        auto&        sp   = static_cast<Player&>(*shooter);
        auto const   sPos = sp.getPosition();
        double const dist = glm::length(hitPos - glm::dvec3{sPos.x, sPos.y, sPos.z});
        net::HudToastPacket{
            "message.tacz.target_minecart.hit",
            {fmt::format("{:.1f}", *bulletDamage), fmt::format("{:.2f}", dist)}
        }
            .sendTo(sp);
    }

    broadcastTargetHitSound(level, dimId, lowerPos);
}

void onTargetBulletHit(
    Level&            level,
    BlockSource&      region,
    BlockPos const&   hitBlockPos,
    Block const&      struckBlock,
    uint8_t           hitFace,
    glm::dvec3 const& hitPos,
    float             totalDamage,
    Actor*            shooter
) {
    knockTargetDown(level, region, hitBlockPos, struckBlock, hitFace, hitPos, totalDamage, shooter);
}

void tick(Level& level) {
    uint64_t const        currentTick = level.getCurrentTick().tickID;
    std::vector<LoadedTargetReset> loadedToAttach;
    std::vector<ResetKey> due;
    struct SessionCheck {
        int64_t  uid   = 0;
        int      dimId = 0;
        BlockPos pos{};
    };
    std::vector<SessionCheck> activeSessions;
    {
        std::lock_guard lock(mutex);
        if (!pendingLoadedTargetResets.empty()) {
            loadedToAttach = std::move(pendingLoadedTargetResets);
            pendingLoadedTargetResets.clear();
        }
        activeSessions.reserve(ammoStorageSessions.size());
        for (auto const& [uid, sess] : ammoStorageSessions) {
            activeSessions.push_back({uid, sess.dimId, sess.pos});
        }
    }
    if (!loadedToAttach.empty()) {
        std::vector<std::pair<ResetKey, PendingTargetReset>> restored;
        for (auto const& item : loadedToAttach) {
            for (int dimId : {0, 1, 2}) {
                auto dim = level.getDimension(dimId).lock();
                if (!dim) continue;
                auto& region = dim->getBlockSourceFromMainChunkSource();
                if (!isWithinHeightAndLoaded(region, item.pos)) continue;
                auto const& block = region.getBlock(item.pos);
                if (!mb::isTargetBlockName(block.getTypeName())) continue;
                auto const* actor = region.getBlockEntity(item.pos);
                if (!actor) continue;
                if (auto tickVal = parseTargetResetTick(*actor); tickVal && *tickVal == item.resetAtTick) {
                    restored.push_back({{dimId, item.pos.x, item.pos.y, item.pos.z}, PendingTargetReset{*tickVal}});
                    break;
                }
            }
        }
        if (!restored.empty()) {
            std::lock_guard lock(mutex);
            for (auto const& [k, v] : restored) {
                pendingResets.try_emplace(k, v);
            }
        }
    }
    {
        std::lock_guard lock(mutex);
        for (auto it = pendingResets.begin(); it != pendingResets.end();) {
            if (currentTick >= it->second.resetAtTick) {
                due.push_back(it->first);
                it = pendingResets.erase(it);
            } else {
                ++it;
            }
        }
    }
    for (auto const& [dimId, x, y, z] : due) {
        auto dim = level.getDimension(dimId).lock();
        if (!dim) continue;
        auto&          region   = dim->getBlockSourceFromMainChunkSource();
        BlockPos const lowerPos{x, y, z};
        if (!isWithinHeightAndLoaded(region, lowerPos)) continue;
        auto const& block = region.getBlock(lowerPos);
        if (!mb::isTargetBlockName(block.getTypeName())) continue;
        auto const state = readDecoState(block);
        if (state.part == 0 && !state.stand) {
            setTargetPairState(region, lowerPos, state.cardinal, true, 0);
        }
    }
    for (auto const& sc : activeSessions) {
        auto* actor = level.fetchEntity(ActorUniqueID{sc.uid}, false);
        auto* player = (actor && actor->isPlayer()) ? static_cast<Player*>(actor) : nullptr;
        bool  valid  = player && player->isAlive() && !player->isDead() && !player->isSpectator()
                    && static_cast<int>(player->getDimensionId()) == sc.dimId;
        if (valid) {
            auto const   pPos = player->getPosition();
            double const dx   = static_cast<double>(pPos.x) - (sc.pos.x + 0.5);
            double const dy   = static_cast<double>(pPos.y) - (sc.pos.y + 0.5);
            double const dz   = static_cast<double>(pPos.z) - (sc.pos.z + 0.5);
            if (dx * dx + dy * dy + dz * dz > 64.0) {
                valid = false;
            } else {
                auto& region = player->getDimensionBlockSource();
                if (!isWithinHeightAndLoaded(region, sc.pos)
                    || !mb::isAmmoStorageBlockName(region.getBlock(sc.pos).getTypeName())) {
                    valid = false;
                }
            }
        }
        if (valid) continue;
        ItemStack cursor;
        bool      wasNative = false;
        bool      erased    = false;
        {
            std::lock_guard lock(mutex);
            if (auto it = ammoStorageSessions.find(sc.uid);
                it != ammoStorageSessions.end() && it->second.dimId == sc.dimId && it->second.pos == sc.pos) {
                wasNative = it->second.nativeContainer;
                cursor    = std::move(it->second.cursor);
                ammoStorageSessions.erase(it);
                erased = true;
            }
        }
        if (erased && player) {
            if (wasNative) {
                if (auto* sp = ServerPlayer::tryGetFromEntity(player->getEntityContext(), false)) {
                    sp->initiateContainerClose();
                }
            } else if (!cursor.isNull()) {
                returnSessionCursorToPlayer(*player, cursor);
            }
        }
    }

    for (Actor* actor : level.getRuntimeActorList()) {
        if (actor && !actor->mRemoved && actor->getTypeName() == "tacz:target_minecart") {
            applyTargetMinecartHitbox(*actor);
        }
    }

    std::vector<int64_t> trackedIds;
    {
        std::lock_guard lock(mutex);
        if (!targetMinecartTrackedIntegrity.empty()) {
            trackedIds.reserve(targetMinecartTrackedIntegrity.size());
            for (auto const& [uid, si] : targetMinecartTrackedIntegrity) {
                (void)si;
                trackedIds.push_back(uid);
            }
        }
    }
    if (!trackedIds.empty()) {
        std::vector<int64_t> eraseIds;
        for (int64_t uid : trackedIds) {
            Actor* a = level.fetchEntity(ActorUniqueID{uid}, false);
            if (!a || a->mRemoved || a->getTypeName() != "tacz:target_minecart") {
                eraseIds.push_back(uid);
                continue;
            }
            auto curSI = getSynchedActorInt(*a, ActorDataIDs::StructuralIntegrity);
            if (!curSI) {
                eraseIds.push_back(uid);
                continue;
            }
            if (*curSI >= 40) {
                eraseIds.push_back(uid);
            } else if (*curSI >= 20) {
                // Vanilla Minecart::preNormalTick stops healing StructuralIntegrity at 20.
                int const nextSI = std::min(40, *curSI + 1);
                setSynchedActorInt(*a, ActorDataIDs::StructuralIntegrity, nextSI);
                a->_sendDirtyActorData();
                if (nextSI >= 40) eraseIds.push_back(uid);
            }
        }
        if (!eraseIds.empty()) {
            std::lock_guard lock(mutex);
            for (int64_t uid : eraseIds) {
                targetMinecartTrackedIntegrity.erase(uid);
            }
        }
    }
}

bool targetMinecartPickHooked    = false;
bool blockSourceSetBlock5Hooked    = false;
bool blockSourceSetBlock6Hooked    = false;
bool blockSourceRemoveBlockHooked  = false;
bool getResourceDropsHooked        = false;
bool projectileOnHitHooked         = false;

thread_local bool          inTaczRemovalCleanup        = false;
thread_local ActorUniqueID taczHandledMinecartHurtProj{};
thread_local bool          taczHandledMinecartHurtFlag = false;

std::optional<ItemStack> buildTaczBlockDropStack(
    IConstBlockSource const& region,
    BlockPos const&          pos,
    Block const&             block
) {
    std::string const blockName = block.getTypeName();
    if (wb::isWorkbenchBlockName(blockName)) {
        return workbench::buildDropStack(region, pos, block);
    }
    if (mb::isTaczDecorationBlockName(blockName)) {
        auto const state = readDecoState(block);
        if (state.part != 0) {
            return ItemStack::EMPTY_ITEM();
        }
        ItemStack dropStack;
        dropStack.reinit(blockName, 1, 0);
        if (!dropStack.isNull() && mb::isTargetBlockName(blockName)) {
            if (auto customName = readTargetCustomNameFromActor(region, pos); customName && !customName->empty()) {
                auto        tag = std::make_unique<CompoundTag>();
                CompoundTag disp;
                disp["Name"]      = StringTag{*customName};
                (*tag)["display"] = std::move(disp);
                dropStack.setUserData(std::move(tag));
            }
        }
        return dropStack;
    }
    if (mb::isPegboardBlockName(blockName)) {
        auto const data = readPegboardData(region, pos);
        ItemStack  dropStack;
        dropStack.reinit(blockName, 1, 0);
        if (!dropStack.isNull() && data.color && !data.inheritedColor) {
            auto tag                                      = std::make_unique<CompoundTag>();
            (*tag)[block::workbench::PegboardColorNbtKey] = IntTag{*data.color & 0xFFFFFF};
            dropStack.setUserData(std::move(tag));
        }
        return dropStack;
    }
    if (mb::isDisplayCaseBlockName(blockName)) {
        ItemStack dropStack;
        dropStack.reinit(blockName, 1, 0);
        return dropStack;
    }
    if (mb::isAmmoStorageBlockName(blockName)) {
        auto const state = readAmmoStorageState(region, pos, blockName);
        ItemStack  dropStack;
        dropStack.reinit(blockName, 1, 0);
        if (!dropStack.isNull() && !state.entries.empty()) {
            auto tag                                    = std::make_unique<CompoundTag>();
            (*tag)[block::workbench::AmmoStorageNbtKey] = StringTag{as::encodeJson(state)};
            dropStack.setUserData(std::move(tag));
        }
        return dropStack;
    }
    return std::nullopt;
}

void cleanupTaczBlockBeforeRemoval(BlockSource& region, BlockPos const& pos, Block const& oldBlock) {
    if (inTaczRemovalCleanup || !isWithinHeightAndLoaded(region, pos)) return;
    std::string const blockName = oldBlock.getTypeName();
    if (!blockName.starts_with("tacz:")) return;

    struct CleanupGuard {
        bool& flag;
        explicit CleanupGuard(bool& f) : flag(f) { flag = true; }
        ~CleanupGuard() { flag = false; }
    } const guard{inTaczRemovalCleanup};

    if (mb::isTaczDecorationBlockName(blockName)) {
        auto const     state    = readDecoState(oldBlock);
        BlockPos const lowerPos = lowerOf(pos, state);
        BlockPos const partner  = partnerOf(pos, state);
        if (mb::isStatueBlockName(blockName)) {
            dropStatueGun(region, lowerPos, state.cardinal);
        } else if (mb::isTargetBlockName(blockName)) {
            std::lock_guard lock(mutex);
            pendingResets.erase({static_cast<int>(region.getDimensionId()), lowerPos.x, lowerPos.y, lowerPos.z});
        }
        if (isWithinHeightAndLoaded(region, partner)) {
            auto const& partnerBlock = region.getBlock(partner);
            if (partnerBlock.getTypeName() == blockName && readDecoState(partnerBlock).part != state.part) {
                if (auto air = Block::tryGetFromRegistry(HashedString{"minecraft:air"})) {
                    region.setBlock(partner, *air, 3, nullptr, BlockChangeContext{});
                }
            }
        }
        return;
    }
    if (mb::isPegboardBlockName(blockName)) {
        auto const st   = readPegboardState(oldBlock);
        auto       data = readPegboardData(region, pos);
        dropAllPegboardItems(region, pos, st, data);
        return;
    }
    if (mb::isDisplayCaseBlockName(blockName)) {
        auto const st   = readDisplayCaseState(oldBlock);
        auto       data = readDisplayCaseData(region, pos);
        dropAllDisplayCaseItems(region, pos, st, data);
        return;
    }
    if (mb::isAmmoStorageBlockName(blockName)) {
        closeSessionsAtBlock(region.getLevel(), static_cast<int>(region.getDimensionId()), pos);
        return;
    }
    if (wb::isWorkbenchBlockName(blockName)) {
        workbench::cleanupBeforeRemoval(region, pos, oldBlock);
    }
}

void handleTargetMinecartProjectileHit(Actor& target, Actor* shooter, float damage) {
    if (target.mRemoved || target.getTypeName() != "tacz:target_minecart") return;
    auto& level = target.getLevel();
    setSynchedActorInt(target, ActorDataIDs::Hurt, 10);
    setSynchedActorInt(target, ActorDataIDs::HurtDir, -1);
    setSynchedActorInt(target, ActorDataIDs::StructuralIntegrity, 30);
    trackTargetMinecartHurt(target, 30);
    target._sendDirtyActorData();
    level.broadcastActorEvent(target, ActorEvent::Hurt, 0, std::nullopt);
    broadcastTargetHitSound(level, static_cast<int>(target.getDimensionId()), BlockPos{target.getPosition()});
    if (shooter && shooter->isPlayer()) {
        auto&        sp   = static_cast<Player&>(*shooter);
        auto const   sPos = sp.getPosition();
        double const dist = glm::length(
            glm::dvec3{target.getPosition().x, target.getPosition().y, target.getPosition().z}
            - glm::dvec3{sPos.x, sPos.y, sPos.z}
        );
        net::HudToastPacket{
            "message.tacz.target_minecart.hit",
            {fmt::format("{:.1f}", damage), fmt::format("{:.2f}", dist)}
        }
            .sendTo(sp);
    }
}

void applyTargetMinecartHurtSteps(Actor& target, float baseDamage, bool playHitSound) {
    auto&         level   = target.getLevel();
    auto&         region  = target.getDimensionBlockSource();
    int64_t const uid     = target.getOrCreateUniqueID().rawID;
    int64_t const nowTick = static_cast<int64_t>(level.getCurrentTick().tickID);

    int  hurtDir     = -1;
    int  integrity   = 40;
    bool shouldBreak = false;
    {
        std::lock_guard lock(mutex);
        auto&           st           = minecartHurtStates[uid];
        int64_t const   ticksElapsed = st.lastTick > 0 ? std::max<int64_t>(0, nowTick - st.lastTick) : 0;
        st.accumDamage               = std::max(0.0f, st.accumDamage - static_cast<float>(ticksElapsed));
        st.accumDamage              += 10.0f * baseDamage;
        st.lastTick                  = nowTick;
        st.hurtDir                   = (st.hurtDir <= 0 ? 1 : -1);
        hurtDir                      = st.hurtDir;
        integrity                    = std::clamp(40 - static_cast<int>(std::lround(st.accumDamage)), 1, 40);
        shouldBreak                  = (st.accumDamage > 40.0f);
        if (shouldBreak) {
            minecartHurtStates.erase(uid);
        }
    }

    if (playHitSound) {
        level.playSound(SharedTypes::Legacy::LevelSoundEvent::Hit, target.getPosition(), 1.0f, 1.0f);
    }
    if (!shouldBreak) {
        setSynchedActorInt(target, ActorDataIDs::HurtDir, hurtDir);
        setSynchedActorInt(target, ActorDataIDs::Hurt, 10);
        setSynchedActorInt(target, ActorDataIDs::StructuralIntegrity, integrity);
        trackTargetMinecartHurt(target, integrity);
        target._sendDirtyActorData();
        level.broadcastActorEvent(target, ActorEvent::Hurt, 0, std::nullopt);
        return;
    }

    bool const doEntityDrops = level.getGameRules().getBool(
        GameRuleId{static_cast<int>(GameRules::GameRulesIndex::DoEntityDrops)}, true
    );
    if (doEntityDrops) {
        ItemStack dropStack;
        dropStack.reinit("tacz:target_minecart", 1, 0);
        if (!dropStack.isNull()) {
            std::string const& nameTag = target.getNameTag();
            if (!nameTag.empty()) {
                auto        tag = std::make_unique<CompoundTag>();
                CompoundTag disp;
                disp["Name"]      = StringTag{nameTag};
                (*tag)["display"] = std::move(disp);
                dropStack.setUserData(std::move(tag));
            }
            level.getSpawner().spawnItem(region, dropStack, nullptr, target.getPosition(), 10);
        }
    }
    target.remove();
}

LL_TYPE_INSTANCE_HOOK(
    TaczPreRemovalSetBlock5Hook,
    ll::memory::HookPriority::Normal,
    BlockSource,
    &BlockSource::$setBlock,
    bool,
    BlockPos const&              pos,
    Block const&                 block,
    int                          updateFlags,
    ActorBlockSyncMessage const* syncMsg,
    BlockChangeContext const&    changeSourceContext
) {
    if (!this->getLevel().isClientSide() && !inTaczRemovalCleanup
        && isWithinHeightAndLoaded(*this, pos)) {
        auto const& oldBlock = this->getBlock(pos);
        if (oldBlock.getTypeName().starts_with("tacz:") && oldBlock.getTypeName() != block.getTypeName()) {
            cleanupTaczBlockBeforeRemoval(*this, pos, oldBlock);
        }
    }
    return origin(pos, block, updateFlags, syncMsg, changeSourceContext);
}

using BlockSourceSetBlock6Fn = bool (BlockSource::*)(
    BlockPos const&,
    Block const&,
    int,
    std::shared_ptr<BlockActor>,
    ActorBlockSyncMessage const*,
    BlockChangeContext const&
);

LL_TYPE_INSTANCE_HOOK(
    TaczPreRemovalSetBlock6Hook,
    ll::memory::HookPriority::Normal,
    BlockSource,
    static_cast<BlockSourceSetBlock6Fn>(&BlockSource::setBlock),
    bool,
    BlockPos const&             pos,
    Block const&                block,
    int                         updateFlags,
    std::shared_ptr<BlockActor> blockEntity,
    ActorBlockSyncMessage const* syncMsg,
    BlockChangeContext const&   changeSourceContext
) {
    if (!this->getLevel().isClientSide() && !inTaczRemovalCleanup
        && isWithinHeightAndLoaded(*this, pos)) {
        auto const& oldBlock = this->getBlock(pos);
        if (oldBlock.getTypeName().starts_with("tacz:") && oldBlock.getTypeName() != block.getTypeName()) {
            cleanupTaczBlockBeforeRemoval(*this, pos, oldBlock);
        }
    }
    return origin(pos, block, updateFlags, std::move(blockEntity), syncMsg, changeSourceContext);
}

LL_TYPE_INSTANCE_HOOK(
    TaczPreRemovalRemoveBlockHook,
    ll::memory::HookPriority::Normal,
    BlockSource,
    &BlockSource::$removeBlock,
    bool,
    BlockPos const&           pos,
    BlockChangeContext const& changeSourceContext
) {
    if (!this->getLevel().isClientSide() && !inTaczRemovalCleanup
        && isWithinHeightAndLoaded(*this, pos)) {
        auto const& oldBlock = this->getBlock(pos);
        if (oldBlock.getTypeName().starts_with("tacz:")) {
            cleanupTaczBlockBeforeRemoval(*this, pos, oldBlock);
        }
    }
    return origin(pos, changeSourceContext);
}

LL_TYPE_INSTANCE_HOOK(
    TaczGetResourceDropsHook,
    ll::memory::HookPriority::Normal,
    BlockType,
    &BlockType::getResourceDrops,
    ResourceDrops,
    Block const&                block,
    IRandom&                    random,
    ResourceDropsContext const& resourceDropsContext
) {
    auto drops = origin(block, random, resourceDropsContext);
    if (!block.getTypeName().starts_with("tacz:")) return drops;
    if (auto customDrop = buildTaczBlockDropStack(resourceDropsContext.mBlockSource, resourceDropsContext.mBlockPos, block)) {
        drops.mItems->clear();
        drops.mExperienceCount = 0;
        if (!customDrop->isNull()) {
            drops.mItems->push_back(std::move(*customDrop));
        }
    }
    return drops;
}

LL_TYPE_INSTANCE_HOOK(
    TaczProjectileOnHitHook,
    ll::memory::HookPriority::Normal,
    ProjectileComponent,
    &ProjectileComponent::onHit,
    void,
    Actor&           owner,
    HitResult const& hitResult
) {
    if (owner.isClientSide() || owner.getTypeName() == "tacz:bullet") {
        origin(owner, hitResult);
        return;
    }
    if (hitResult.mType == HitResultType::Tile) {
        auto& region = owner.getDimensionBlockSource();
        if (isWithinHeightAndLoaded(region, hitResult.mBlock)) {
            auto const& struck = region.getBlock(hitResult.mBlock);
            if (mb::isTargetBlockName(struck.getTypeName())) {
                knockTargetDown(
                    owner.getLevel(),
                    region,
                    hitResult.mBlock,
                    struck,
                    hitResult.mFacing,
                    glm::dvec3{hitResult.mPos.x, hitResult.mPos.y, hitResult.mPos.z},
                    std::nullopt,
                    nullptr
                );
            }
        }
        origin(owner, hitResult);
        return;
    }
    if (hitResult.mType == HitResultType::Entity) {
        Actor* hitActor = hitResult.getEntity();
        if (hitActor && hitActor->getTypeName() == "tacz:target_minecart" && !hitActor->mRemoved) {
            ActorUniqueID const targetId = hitActor->getOrCreateUniqueID();
            taczHandledMinecartHurtProj  = owner.getOrCreateUniqueID();
            taczHandledMinecartHurtFlag  = false;
            origin(owner, hitResult);
            bool const alreadyHandled    = taczHandledMinecartHurtFlag;
            taczHandledMinecartHurtProj  = ActorUniqueID::INVALID_ID();
            taczHandledMinecartHurtFlag  = false;
            if (!alreadyHandled) {
                auto& level = owner.getLevel();
                if (Actor* targetNow = level.fetchEntity(targetId, false); targetNow && !targetNow->mRemoved) {
                    handleTargetMinecartProjectileHit(*targetNow, level.fetchEntity(this->mOwnerId, false), 0.0f);
                }
            }
            return;
        }
    }
    origin(owner, hitResult);
}

LL_TYPE_INSTANCE_HOOK(
    TargetMinecartPickActorHook,
    ll::memory::HookPriority::Normal,
    ServerNetworkHandler,
    static_cast<void (ServerNetworkHandler::*)(NetworkIdentifier const&, ActorPickRequestPacket const&)>(
        &ServerNetworkHandler::$handle
    ),
    void,
    NetworkIdentifier const&      source,
    ActorPickRequestPacket const& packet
) {
    if (ServerPlayer* player = thisFor<NetEventCallback>()->_getServerPlayer(source, packet.mSenderSubId);
        player && player->isAlive()) {
        if (auto level = ll::service::getLevel()) {
            if (Actor* target = level->fetchEntity(ActorUniqueID{packet.mID}, false);
                target && !target->mRemoved && target->getTypeName() == "tacz:target_minecart") {
                float const maxDist = player->isCreative() ? 13.0f : 7.0f;
                if (player->getPosition().distanceTo(target->getPosition()) <= maxDist) {
                    ItemStack picked;
                    picked.reinit("tacz:target_minecart", 1, 0);
                    if (!picked.isNull()) {
                        if (packet.mWithData && !target->getNameTag().empty()) {
                            picked.setCustomName(Bedrock::Safety::RedactableString(target->getNameTag()));
                        }
                        if (player->selectItem(picked)) {
                            static_cast<Mob*>(player)->sendInventory(false);
                            PlayerHotbarPacket hotbar;
                            hotbar.mSelectedSlot     = static_cast<uint>(player->getSelectedItemSlot());
                            hotbar.mShouldSelectSlot = true;
                            hotbar.mContainerId      = ContainerID::Inventory;
                            player->sendNetworkPacket(hotbar);
                        }
                    }
                }
                return;
            }
        }
    }
    origin(source, packet);
}

void enable() {
    hopperPushHooked         = AmmoStorageHopperPushHook::hook() == 0;
    hopperPullAboveHooked    = AmmoStorageHopperPullAboveHook::hook() == 0;
    targetMinecartPickHooked = TargetMinecartPickActorHook::hook() == 0;
    blockSourceSetBlock5Hooked   = TaczPreRemovalSetBlock5Hook::hook() == 0;
    blockSourceSetBlock6Hooked   = TaczPreRemovalSetBlock6Hook::hook() == 0;
    blockSourceRemoveBlockHooked = TaczPreRemovalRemoveBlockHook::hook() == 0;
    getResourceDropsHooked       = TaczGetResourceDropsHook::hook() == 0;
    projectileOnHitHooked        = TaczProjectileOnHitHook::hook() == 0;
    logger().info(
        "[ammo-storage] hooks push={} pullAbove={} minecartPick={} setB5={} setB6={} remB={} drops={} projHit={}",
        hopperPushHooked,
        hopperPullAboveHooked,
        targetMinecartPickHooked,
        blockSourceSetBlock5Hooked,
        blockSourceSetBlock6Hooked,
        blockSourceRemoveBlockHooked,
        getResourceDropsHooked,
        projectileOnHitHooked
    );
    block::workbench::setServerTargetActorLoadHandler(&handleTargetActorLoaded);
    block::workbench::setServerStatueInteractHandler(&handleServerStatueUse);
    block::workbench::setServerPegboardHandlers(&handleServerPegboardUse, &handleServerPegboardDestroyCompat);
    block::workbench::setServerDisplayCaseHandlers(&handleServerDisplayCaseUse, &handleServerDisplayCaseDestroyCompat);
    block::workbench::setServerAmmoStorageHandlers(&handleServerAmmoStorageUse, &handleServerAmmoStorageComparator);
    auto& bus = ll::event::EventBus::getInstance();

    listeners[0] = bus.emplaceListener<ll::event::PlayerPlacingBlockEvent>([](ll::event::PlayerPlacingBlockEvent& event) {
        auto& player = event.self();
        if (!isServerSidePlayer(player)) return;
        auto const& held = player.getSelectedItem();
        if (held.isNull()) return;
        std::string const heldName = held.getTypeName();
        auto&             region   = player.getDimensionBlockSource();
        if (!isWithinHeightAndLoaded(region, event.pos())) {
            event.cancel();
            return;
        }
        auto const& clicked         = region.getBlock(event.pos());
        bool const  replacesClicked = isReplaceable(region, event.pos(), clicked);

        if (mb::isTaczDecorationBlockName(heldName)) {
            if (mb::isStatueBlockName(clicked.getTypeName()) && !block::workbench::isShiftInputHeld(player)) {
                event.cancel();
                return;
            }
            auto const     foot = wb::workbenchFootPos(event.pos().x, event.pos().y, event.pos().z, event.face(), replacesClicked);
            BlockPos const footPos{foot.x, foot.y, foot.z};
            BlockPos const upperPos{footPos.x, footPos.y + 1, footPos.z};
            if (!isWithinHeightAndLoaded(region, footPos)
                || !isReplaceable(region, footPos, region.getBlock(footPos))
                || !isWithinHeightAndLoaded(region, upperPos)
                || !isReplaceable(region, upperPos, region.getBlock(upperPos))) {
                event.cancel();
            }
            return;
        }

        if (mb::isPegboardBlockName(heldName)) {
            auto const     placedGrid = wb::workbenchFootPos(event.pos().x, event.pos().y, event.pos().z, event.face(), replacesClicked);
            BlockPos const placedPos{placedGrid.x, placedGrid.y, placedGrid.z};
            if (!isWithinHeightAndLoaded(region, placedPos)
                || !isReplaceable(region, placedPos, region.getBlock(placedPos))) {
                event.cancel();
                return;
            }

            BlockPos const clickedPos = offsetByFacingId(placedPos, static_cast<int>(event.face()) ^ 1);
            bool const     clickedPegboard =
                isWithinHeightAndLoaded(region, clickedPos)
                && mb::isPegboardBlockName(region.getBlock(clickedPos).getTypeName());

            std::string_view const playerOppFacing = wb::cardinalFromYaw(player.getRotation().y);
            std::string_view const faceCardinal    = facingFaceToCardinal(event.face());

            std::string       clickedCardinalStorage;
            mb::PegboardShape clickedShape = mb::PegboardShape::Straight;
            if (clickedPegboard) {
                auto const targetSt    = readPegboardState(region.getBlock(clickedPos));
                clickedCardinalStorage = targetSt.cardinal;
                clickedShape           = targetSt.shape;
            }
            std::string_view const placedFacing = mb::computePegboardPlacementFacing(
                playerOppFacing,
                faceCardinal,
                event.face(),
                clickedPegboard,
                clickedCardinalStorage,
                clickedShape
            );

            auto const shape = computePegboardConnectedShape(region, placedPos, placedFacing);
            std::optional<int> color;
            bool               inheritedColor = false;
            if (held.mUserData && held.mUserData->contains(block::workbench::PegboardColorNbtKey, Tag::Int)) {
                color = static_cast<int>((*held.mUserData)[block::workbench::PegboardColorNbtKey]) & 0xFFFFFF;
            } else if (clickedPegboard && !block::workbench::isShiftInputHeld(player)) {
                auto const targetData = readPegboardData(region, clickedPos);
                if (targetData.color) {
                    color          = *targetData.color & 0xFFFFFF;
                    inheritedColor = true;
                }
            }

            std::lock_guard lock(mutex);
            pendingPegboardPlaces[player.getOrCreateUniqueID().rawID] = PendingPegboardPlace{
                static_cast<int>(player.getDimensionId()),
                placedPos,
                heldName,
                std::string(placedFacing),
                shape,
                color,
                inheritedColor,
                Clock::now(),
            };
            return;
        }

        if (mb::isDisplayCaseBlockName(heldName)) {
            auto const     placedGrid = wb::workbenchFootPos(event.pos().x, event.pos().y, event.pos().z, event.face(), replacesClicked);
            BlockPos const placedPos{placedGrid.x, placedGrid.y, placedGrid.z};
            if (!isWithinHeightAndLoaded(region, placedPos)
                || !isReplaceable(region, placedPos, region.getBlock(placedPos))) {
                event.cancel();
            }
            return;
        }

        if (mb::isAmmoStorageBlockName(heldName)) {
            if (held.mUserData && held.mUserData->contains(block::workbench::AmmoStorageNbtKey, Tag::String)) {
                auto const     placedGrid = wb::workbenchFootPos(event.pos().x, event.pos().y, event.pos().z, event.face(), replacesClicked);
                BlockPos const placedPos{placedGrid.x, placedGrid.y, placedGrid.z};
                std::lock_guard lock(mutex);
                pendingAmmoStoragePlaces[player.getOrCreateUniqueID().rawID] = PendingAmmoStoragePlace{
                    static_cast<int>(player.getDimensionId()),
                    placedPos,
                    heldName,
                    static_cast<std::string const&>((*held.mUserData)[block::workbench::AmmoStorageNbtKey]),
                    Clock::now(),
                };
            }
        }
    });

    listeners[1] = bus.emplaceListener<ll::event::PlayerPlacedBlockEvent>([](ll::event::PlayerPlacedBlockEvent& event) {
        auto& player = event.self();
        if (!isServerSidePlayer(player)) return;
        auto const&       placed    = event.placedBlock();
        std::string const blockName = placed.getTypeName();
        auto&             region    = player.getDimensionBlockSource();
        int const         dimId     = static_cast<int>(player.getDimensionId());
        int64_t const     uid       = player.getOrCreateUniqueID().rawID;

        if (mb::isTaczDecorationBlockName(blockName)) {
            auto const state = readDecoState(placed);
            if (state.part != 0) return;

            BlockPos const upperPos{event.pos().x, event.pos().y + 1, event.pos().z};
            if (isWithinHeightAndLoaded(region, upperPos) && isReplaceable(region, upperPos, region.getBlock(upperPos))) {
                auto upperPerm = mb::isTargetBlockName(blockName)
                                   ? makeTargetPerm(state.cardinal, 1, true, 0)
                                   : makeStatuePerm(state.cardinal, 1);
                if (upperPerm) {
                    region.setBlock(upperPos, *upperPerm, 3, nullptr, BlockChangeContext{});
                    auto const upperState           = readDecoState(*upperPerm);
                    auto const [lowerSel, lowerCol] = boxSummary(placed);
                    auto const [upperSel, upperCol] = boxSummary(*upperPerm);
                    logger().info(
                        "[deco-block] placed {} dir={} foot=({},{},{})[sel={},col={}] upper=({},{},{})[part={},stand={},sel={},col={}]",
                        blockName,
                        state.cardinal,
                        event.pos().x,
                        event.pos().y,
                        event.pos().z,
                        lowerSel,
                        lowerCol,
                        upperPos.x,
                        upperPos.y,
                        upperPos.z,
                        upperState.part,
                        upperState.stand,
                        upperSel,
                        upperCol
                    );
                } else {
                    logger().warn("[deco-block] failed resolving upper perm for {} dir={}", blockName, state.cardinal);
                }
            }

            if (mb::isTargetBlockName(blockName)) {
                if (auto customName = readCustomNameFromItem(player.getSelectedItem())) {
                    std::string const nameCopy = *customName;
                    stampTargetCustomName(region, event.pos(), nameCopy);
                    BlockPos const footPos = event.pos();
                    ll::thread::ServerThreadExecutor::getDefault().execute([dimId, footPos, nameCopy] {
                        auto level = ll::service::getLevel();
                        if (!level) return;
                        auto dim = level->getDimension(dimId).lock();
                        if (!dim) return;
                        auto& dimRegion = dim->getBlockSourceFromMainChunkSource();
                        if (!isWithinHeightAndLoaded(dimRegion, footPos)) return;
                        if (!mb::isTargetBlockName(dimRegion.getBlock(footPos).getTypeName())) return;
                        stampTargetCustomName(dimRegion, footPos, nameCopy);
                    });
                }
            }
            return;
        }

        if (mb::isPegboardBlockName(blockName)) {
            std::optional<PendingPegboardPlace> pending;
            {
                std::lock_guard lock(mutex);
                if (auto it = pendingPegboardPlaces.find(uid); it != pendingPegboardPlaces.end()) {
                    if (it->second.dimId == dimId && it->second.blockName == blockName
                        && Clock::now() - it->second.at <= std::chrono::seconds(2)) {
                        pending = it->second;
                        pending->pos = event.pos();
                    }
                    pendingPegboardPlaces.erase(it);
                }
            }
            if (!pending) {
                auto const st = readPegboardState(placed);
                pending       = PendingPegboardPlace{dimId, event.pos(), blockName, st.cardinal, st.shape, std::nullopt, false, Clock::now()};
            }
            applyPlacedPegboard(region, *pending);
            PendingPegboardPlace copy = *pending;
            ll::thread::ServerThreadExecutor::getDefault().execute([copy] {
                auto level = ll::service::getLevel();
                if (!level) return;
                auto dim = level->getDimension(copy.dimId).lock();
                if (!dim) return;
                applyPlacedPegboard(dim->getBlockSourceFromMainChunkSource(), copy);
            });
            return;
        }

        if (mb::isAmmoStorageBlockName(blockName)) {
            std::optional<PendingAmmoStoragePlace> pending;
            {
                std::lock_guard lock(mutex);
                if (auto it = pendingAmmoStoragePlaces.find(uid); it != pendingAmmoStoragePlaces.end()) {
                    if (it->second.dimId == dimId && it->second.blockName == blockName
                        && Clock::now() - it->second.at <= std::chrono::seconds(2)) {
                        pending = it->second;
                        pending->pos = event.pos();
                    }
                    pendingAmmoStoragePlaces.erase(it);
                }
            }
            if (!pending) {
                auto const& held = player.getSelectedItem();
                if (!held.isNull() && held.getTypeName() == blockName && held.mUserData
                    && held.mUserData->contains(block::workbench::AmmoStorageNbtKey, Tag::String)) {
                    pending = PendingAmmoStoragePlace{
                        dimId,
                        event.pos(),
                        blockName,
                        static_cast<std::string const&>((*held.mUserData)[block::workbench::AmmoStorageNbtKey]),
                        Clock::now(),
                    };
                }
            }
            if (pending) {
                int const cap = mb::ammoStorageCapacityStacks(blockName);
                if (auto decoded = as::decodeJson(pending->stateJson, cap)) {
                    writeAmmoStorageState(region, event.pos(), *decoded);
                    notifyAmmoStorageComparators(region, event.pos());
                    PendingAmmoStoragePlace copy = *pending;
                    ll::thread::ServerThreadExecutor::getDefault().execute([copy, cap] {
                        auto level = ll::service::getLevel();
                        if (!level) return;
                        auto dim = level->getDimension(copy.dimId).lock();
                        if (!dim) return;
                        auto& dimRegion = dim->getBlockSourceFromMainChunkSource();
                        if (!isWithinHeightAndLoaded(dimRegion, copy.pos)) return;
                        if (dimRegion.getBlock(copy.pos).getTypeName() != copy.blockName) return;
                        if (auto state = as::decodeJson(copy.stateJson, cap)) {
                            writeAmmoStorageState(dimRegion, copy.pos, *state);
                            notifyAmmoStorageComparators(dimRegion, copy.pos);
                        }
                    });
                }
            }
        }
    });

    listeners[2] = bus.emplaceListener<ll::event::PlayerDestroyBlockEvent>([](ll::event::PlayerDestroyBlockEvent& event) {
        auto& player = event.self();
        if (!isServerSidePlayer(player)) return;
        if (nbt::readGun(player.getSelectedItem())) {
            event.cancel();
            return;
        }
        auto&             region    = player.getDimensionBlockSource();
        auto const&       block     = region.getBlock(event.pos());
        std::string const blockName = block.getTypeName();

        if (mb::isTaczDecorationBlockName(blockName)) {
            if (player.isCreative()) return;

            auto const     state    = readDecoState(block);
            BlockPos const lowerPos = lowerOf(event.pos(), state);

            std::optional<std::string> targetCustomName;
            if (mb::isTargetBlockName(blockName)) {
                targetCustomName = readTargetCustomNameFromActor(region, lowerPos);
            }

            event.cancel();
            region.getLevel().destroyBlock(region, event.pos(), false, BlockChangeContext{}, BlockDestroySound::Play);
            ItemStack dropStack;
            dropStack.reinit(blockName, 1, 0);
            if (!dropStack.isNull()) {
                if (targetCustomName && !targetCustomName->empty()) {
                    auto        tag = std::make_unique<CompoundTag>();
                    CompoundTag disp;
                    disp["Name"]      = StringTag{*targetCustomName};
                    (*tag)["display"] = std::move(disp);
                    dropStack.setUserData(std::move(tag));
                }
                Vec3 const center{
                    static_cast<float>(event.pos().x) + 0.5f,
                    static_cast<float>(event.pos().y) + 0.5f,
                    static_cast<float>(event.pos().z) + 0.5f
                };
                region.getLevel().getSpawner().spawnItem(region, dropStack, nullptr, center, 10);
            }
            return;
        }

        if (mb::isPegboardBlockName(blockName)) {
            auto const st   = readPegboardState(block);
            auto       data = readPegboardData(region, event.pos());
            dropAllPegboardItems(region, event.pos(), st, data);
            if (!player.isCreative()) {
                event.cancel();
                region.getLevel().destroyBlock(region, event.pos(), false, BlockChangeContext{}, BlockDestroySound::Play);
                ItemStack dropStack;
                dropStack.reinit(blockName, 1, 0);
                if (!dropStack.isNull()) {
                    if (data.color && !data.inheritedColor) {
                        auto tag                                        = std::make_unique<CompoundTag>();
                        (*tag)[block::workbench::PegboardColorNbtKey]   = IntTag{*data.color & 0xFFFFFF};
                        dropStack.setUserData(std::move(tag));
                    }
                    Vec3 const center{
                        static_cast<float>(event.pos().x) + 0.5f,
                        static_cast<float>(event.pos().y) + 0.5f,
                        static_cast<float>(event.pos().z) + 0.5f
                    };
                    region.getLevel().getSpawner().spawnItem(region, dropStack, nullptr, center, 10);
                }
            }
            return;
        }

        if (mb::isDisplayCaseBlockName(blockName)) {
            auto const st   = readDisplayCaseState(block);
            auto       data = readDisplayCaseData(region, event.pos());
            dropAllDisplayCaseItems(region, event.pos(), st, data);
            if (!player.isCreative()) {
                event.cancel();
                region.getLevel().destroyBlock(region, event.pos(), false, BlockChangeContext{}, BlockDestroySound::Play);
                ItemStack dropStack;
                dropStack.reinit(blockName, 1, 0);
                if (!dropStack.isNull()) {
                    Vec3 const center{
                        static_cast<float>(event.pos().x) + 0.5f,
                        static_cast<float>(event.pos().y) + 0.5f,
                        static_cast<float>(event.pos().z) + 0.5f
                    };
                    region.getLevel().getSpawner().spawnItem(region, dropStack, nullptr, center, 10);
                }
            }
            return;
        }

        if (mb::isAmmoStorageBlockName(blockName)) {
            closeSessionsAtBlock(region.getLevel(), static_cast<int>(region.getDimensionId()), event.pos());
            auto const state = readAmmoStorageState(region, event.pos(), blockName);
            if (!player.isCreative()) {
                event.cancel();
                region.getLevel().destroyBlock(region, event.pos(), false, BlockChangeContext{}, BlockDestroySound::Play);
                notifyAmmoStorageComparators(region, event.pos());
                ItemStack dropStack;
                dropStack.reinit(blockName, 1, 0);
                if (!dropStack.isNull()) {
                    if (!state.entries.empty()) {
                        auto tag                                      = std::make_unique<CompoundTag>();
                        (*tag)[block::workbench::AmmoStorageNbtKey]   = StringTag{as::encodeJson(state)};
                        dropStack.setUserData(std::move(tag));
                    }
                    Vec3 const center{
                        static_cast<float>(event.pos().x) + 0.5f,
                        static_cast<float>(event.pos().y) + 0.5f,
                        static_cast<float>(event.pos().z) + 0.5f
                    };
                    region.getLevel().getSpawner().spawnItem(region, dropStack, nullptr, center, 10);
                }
            } else {
                int const      dimId = static_cast<int>(region.getDimensionId());
                BlockPos const pos   = event.pos();
                ll::thread::ServerThreadExecutor::getDefault().execute([dimId, pos] {
                    auto level = ll::service::getLevel();
                    if (!level) return;
                    auto dim = level->getDimension(dimId).lock();
                    if (!dim) return;
                    auto& dimRegion = dim->getBlockSourceFromMainChunkSource();
                    if (!isWithinHeightAndLoaded(dimRegion, pos)) return;
                    notifyAmmoStorageComparators(dimRegion, pos);
                });
            }
        }
    });

    listeners[3] = bus.emplaceListener<ll::event::PlayerDisconnectEvent>([](ll::event::PlayerDisconnectEvent& event) {
        ItemStack leftoverCursor;
        {
            std::lock_guard lock(mutex);
            int64_t const   uid = event.self().getOrCreateUniqueID().rawID;
            statueInteractTimes.erase(uid);
            lockToggleTimes.erase(uid);
            upgradeInteractTimes.erase(uid);
            ammoInteractLastTicks.erase(uid);
            ammoPickFeedback.erase(uid);
            pendingPegboardPlaces.erase(uid);
            pendingAmmoStoragePlaces.erase(uid);
            minecartPlaceTimes.erase(uid);
            ammoStorageHybridFallbackPlayers.erase(uid);
            if (auto it = ammoStorageSessions.find(uid); it != ammoStorageSessions.end()) {
                leftoverCursor = std::move(it->second.cursor);
                ammoStorageSessions.erase(it);
            }
        }
        if (!leftoverCursor.isNull()) {
            returnSessionCursorToPlayer(event.self(), leftoverCursor);
        }
    });

    listeners[4] = bus.emplaceListener<ll::event::PlayerUseItemEvent>([](ll::event::PlayerUseItemEvent& event) {
        auto& player = event.self();
        if (!isServerSidePlayer(player) || !shouldSuppressUseItem(player)) return;
        player.stopUsingItem();
        event.cancel();
    });

    listeners[5] = bus.emplaceListener<ll::event::PlayerInteractBlockEvent>([](ll::event::PlayerInteractBlockEvent& event) {
        auto& player = event.self();
        if (!isServerSidePlayer(player)) return;
        auto& region = player.getDimensionBlockSource();
        if (!isWithinHeightAndLoaded(region, event.blockPos())) return;
        auto const&       block     = event.block() ? *event.block() : region.getBlock(event.blockPos());
        std::string const blockName = block.getTypeName();

        // Rail placement for tacz:target_minecart.
        if (block.getBlockType().isRailBlock()) {
            std::optional<HandSlot> placeHand;
            ItemStack const& mainItem = player.getSelectedItem();
            ItemStack const& offItem  = player.getOffhandSlot();
            if (!mainItem.isNull() && mainItem.getTypeName() == "tacz:target_minecart") {
                placeHand = HandSlot::Mainhand;
            } else if (mainItem.isNull() && !offItem.isNull() && offItem.getTypeName() == "tacz:target_minecart") {
                placeHand = HandSlot::Offhand;
            }
            if (placeHand) {
                event.cancel();
                recordBlockInteract(player);
                player.stopUsingItem();
                if (!player.isAlive() || player.isSpectator()) return;

                ItemStack const& liveItem = (*placeHand == HandSlot::Mainhand) ? mainItem : offItem;
                if (player.getPlayerGameType() == GameType::Adventure
                    && std::find(liveItem.mCanPlaceOn.begin(), liveItem.mCanPlaceOn.end(), &block.getBlockType())
                           == liveItem.mCanPlaceOn.end()) {
                    return;
                }

                AABB const railBox{
                    Vec3{
                        static_cast<float>(event.blockPos().x),
                        static_cast<float>(event.blockPos().y),
                        static_cast<float>(event.blockPos().z),
                    },
                    Vec3{
                        static_cast<float>(event.blockPos().x + 1),
                        static_cast<float>(event.blockPos().y + 1),
                        static_cast<float>(event.blockPos().z + 1),
                    },
                };
                for (Actor* existing : region.fetchEntities(nullptr, railBox, false, false)) {
                    if (existing && !existing->mRemoved && !existing->hasCategory(ActorCategory::Item)) {
                        return;
                    }
                }

                int64_t const puid = player.getOrCreateUniqueID().rawID;
                auto const    now  = Clock::now();
                {
                    std::lock_guard lock(mutex);
                    auto it = minecartPlaceTimes.find(puid);
                    if (it != minecartPlaceTimes.end() && it->second.pos == event.blockPos()
                        && now - it->second.at < std::chrono::milliseconds(50)) {
                        return;
                    }
                    minecartPlaceTimes[puid] = RecentMinecartPlace{event.blockPos(), now};
                }

                auto const customName = readCustomNameFromItem(liveItem);

                float yOffset = 0.0f;
                int   railDir = 0;
                if (auto const& ser = block.mSerializationId.get(); ser.contains("states", Tag::Compound)) {
                    auto const& states = ser["states"].get<CompoundTag>();
                    if (states.contains("rail_direction", Tag::Int)) railDir = static_cast<int>(states["rail_direction"]);
                    else if (states.contains("rail_direction", Tag::Byte)) railDir = static_cast<int>(states["rail_direction"]);
                    if (railDir >= 2 && railDir <= 5) {
                        yOffset = 0.5f;
                    }
                }
                if (!player.isCreative()) {
                    consumeHandCount(player, *placeHand, 1, "target-minecart/place");
                }
                Vec3 const spawnPos{
                    static_cast<float>(event.blockPos().x) + 0.5f,
                    static_cast<float>(event.blockPos().y) + 0.5f + yOffset,
                    static_cast<float>(event.blockPos().z) + 0.5f,
                };
                Vec2 const initRot{0.0f, railYawForDirection(railDir)};
                auto&      level = player.getLevel();
                if (auto entity = level.getActorFactory().createSpawnedActor(
                        ActorDefinitionIdentifier("tacz:target_minecart"), &player, spawnPos, initRot
                    )) {
                    if (Actor* spawned = Actor::tryGetFromEntity(*entity, false)) {
                        if (auto rotComp = spawned->getEntityContext().tryGetComponent<ActorRotationComponent>()) {
                            rotComp->mRot     = initRot;
                            rotComp->mRotPrev = initRot;
                        }
                        applyTargetMinecartHitbox(*spawned);
                        if (customName) {
                            spawned->setNameTag(*customName);
                        }
                    }
                    level.addEntity(region, std::move(entity));
                }
                return;
            }
        }

        // Cauldron washing for dyed pegboard items and dyed tacz:ammo_box items.
        if (blockName == "minecraft:cauldron") {
            auto const& selected = player.getSelectedItem();
            std::string_view colorKey;
            if (!selected.isNull() && selected.mUserData) {
                if (mb::isPegboardBlockName(selected.getTypeName())
                    && selected.mUserData->contains(block::workbench::PegboardColorNbtKey, Tag::Int)) {
                    colorKey = block::workbench::PegboardColorNbtKey;
                } else if (nbt::isAmmoBoxItem(selected)
                           && selected.mUserData->contains(nbt::AmmoBoxColorTag, Tag::Int)) {
                    colorKey = nbt::AmmoBoxColorTag;
                }
            }
            if (!colorKey.empty()) {
                auto const& ser = block.mSerializationId.get();
                if (ser.contains("states", Tag::Compound)) {
                    auto const& states = ser["states"].get<CompoundTag>();
                    int fillLevel = 0;
                    if (states.contains("fill_level", Tag::Int)) fillLevel = static_cast<int>(states["fill_level"]);
                    else if (states.contains("fill_level", Tag::Byte)) fillLevel = static_cast<int>(states["fill_level"]);
                    std::string liquid = "water";
                    if (states.contains("cauldron_liquid", Tag::String)) {
                        liquid = static_cast<std::string const&>(states["cauldron_liquid"]);
                    }
                    if (fillLevel > 0 && liquid == "water") {
                        event.cancel();
                        recordBlockInteract(player);
                        auto&     inventory = player.getInventory();
                        int const slot      = player.getSelectedItemSlot();
                        int const before    = static_cast<int>(selected.mCount);

                        ItemStack washed(selected);
                        washed.set(1);
                        if (washed.mUserData) {
                            auto tag = washed.mUserData->clone();
                            tag->erase(colorKey);
                            washed.setUserData(tag->empty() ? nullptr : std::move(tag));
                        }

                        if (before <= 1) {
                            debug::invwatch::ModWriteScope modWrite{"cauldron/wash", slot, &inventory};
                            inventory.setItemWithForceBalance(slot, washed, true);
                            nbt::sendTrackedInventorySlot(player, slot, before, "cauldron/wash");
                        } else {
                            ItemStack rem(selected);
                            rem.remove(1);
                            {
                                debug::invwatch::ModWriteScope modWrite{"cauldron/wash-dec", slot, &inventory};
                                inventory.setItemWithForceBalance(slot, rem, true);
                            }
                            nbt::sendTrackedInventorySlot(player, slot, before, "cauldron/wash-dec");
                            int const invSize = inventory.getContainerSize();
                            std::vector<int> oldCounts(static_cast<size_t>(invSize), 0);
                            for (int s = 0; s < invSize; ++s) {
                                auto const& cur = inventory.getItem(s);
                                if (!cur.isNull()) oldCounts[static_cast<size_t>(s)] = static_cast<int>(cur.mCount);
                            }
                            bool added = false;
                            {
                                debug::invwatch::ModWriteScope modWrite{"cauldron/wash-add", -1, &inventory};
                                added = inventory.add(washed);
                            }
                            for (int s = 0; s < invSize; ++s) {
                                auto const& cur      = inventory.getItem(s);
                                int const   newCount = cur.isNull() ? 0 : static_cast<int>(cur.mCount);
                                if (newCount != oldCounts[static_cast<size_t>(s)]) {
                                    nbt::sendTrackedInventorySlot(player, s, oldCounts[static_cast<size_t>(s)], "cauldron/wash-add");
                                }
                            }
                            if (!added && !washed.isNull()) {
                                player.drop(washed, false);
                            }
                        }

                        static_cast<CauldronBlock const&>(block.getBlockType())
                            .setLiquidLevel(region, event.blockPos(), fillLevel - 1, CauldronLiquidType::Water);
                        broadcastSound(
                            region.getLevel(), static_cast<int>(region.getDimensionId()), event.blockPos(), "cauldron.cleanarmor"
                        );
                    }
                }
            }
            return;
        }

        // Sneak + right-click lock toggle on gun_display_case when main hand is not a gun or placeable block.
        if (block::workbench::isShiftInputHeld(player) && mb::isDisplayCaseBlockName(blockName)) {
            auto const& mainHand = player.getSelectedItem();
            if (!nbt::readGun(mainHand) && (mainHand.isNull() || !mainHand.mBlock)) {
                event.cancel();
                recordBlockInteract(player);
                player.stopUsingItem();
                toggleDisplayCaseLock(player, region, event.blockPos());
            }
            return;
        }

        // Sneak + right-click in-world upgrade on ammo_storage / ammo_storage_gold.
        if (block::workbench::isShiftInputHeld(player) && mb::isAmmoStorageBlockName(blockName)) {
            if (tryUpgradeAmmoStorageInWorld(player, region, event.blockPos(), block, HandSlot::Mainhand)) {
                event.cancel();
                recordBlockInteract(player);
                player.stopUsingItem();
            }
        }
    });

    listeners[6] = bus.emplaceListener<ll::event::BlockChangedEvent>([](ll::event::BlockChangedEvent& event) {
        if (event.layer() != 0) return;
        auto& region = event.blockSource();
        if (region.getLevel().isClientSide()) return;

        thread_local int recursionDepth = 0;
        if (recursionDepth >= 16) return;
        struct DepthGuard {
            int& depth;
            explicit DepthGuard(int& d) : depth(d) { ++depth; }
            ~DepthGuard() { --depth; }
        } const guard{recursionDepth};

        BlockPos const changedPos = event.pos();
        if (mb::isAmmoStorageBlockName(event.previousBlock().getTypeName())
            && !mb::isAmmoStorageBlockName(event.newBlock().getTypeName())) {
            closeSessionsAtBlock(region.getLevel(), static_cast<int>(region.getDimensionId()), changedPos);
        }

        for (std::string_view dir : {"north", "south", "west", "east"}) {
            updatePegboardNeighborShape(region, offsetByCardinal(changedPos, dir));
        }

        auto const&                 newBlock  = event.newBlock();
        bool const                  newIsCase = mb::isDisplayCaseBlockName(newBlock.getTypeName());
        DisplayCaseBlockState const newSt     = newIsCase ? readDisplayCaseState(newBlock) : DisplayCaseBlockState{};
        constexpr std::array<std::string_view, 6> kDirs6{"north", "south", "west", "east", "up", "down"};
        for (auto dir : kDirs6) {
            BlockPos const npos = offsetByDir6(changedPos, dir);
            if (!isWithinHeightAndLoaded(region, npos)) continue;
            auto const& nb = region.getBlock(npos);
            if (!mb::isDisplayCaseBlockName(nb.getTypeName())) continue;
            auto  nst  = readDisplayCaseState(nb);
            bool* flag = displayCaseFlagForDir(nst, oppositeDir6(dir));
            if (!flag) continue;
            bool const sameFacing    = newIsCase && newSt.cardinal == nst.cardinal;
            bool const shouldConnect = sameFacing && displayCaseFlagForDirConst(newSt, dir);
            if (*flag != shouldConnect) {
                *flag = shouldConnect;
                if (auto perm = makeDisplayCasePerm(nst)) {
                    region.setBlock(npos, *perm, 3, nullptr, BlockChangeContext{});
                }
            }
        }
    });

    listeners[7] = bus.emplaceListener<ll::event::PlayerAttackEvent>([](ll::event::PlayerAttackEvent& event) {
        auto& player = event.self();
        if (!isServerSidePlayer(player)) return;
        auto& target = event.target();
        if (target.getTypeName() != "tacz:target_minecart" || target.mRemoved) return;

        event.cancel();
        auto&         level = target.getLevel();
        int64_t const uid   = target.getOrCreateUniqueID().rawID;

        if (player.isCreative()) {
            {
                std::lock_guard lock(mutex);
                minecartHurtStates.erase(uid);
            }
            level.playSound(SharedTypes::Legacy::LevelSoundEvent::Hit, target.getPosition(), 1.0f, 1.0f);
            target.remove();
            return;
        }

        CalculateAttackDamageSettings dmgSettings{};
        dmgSettings.mBonusDamage                  = 0.0f;
        dmgSettings.mApplyAttributes              = true;
        dmgSettings.mApplyCarriedItemBonus        = true;
        dmgSettings.mApplyCarriedItemEnchantBonus = true;
        dmgSettings.mApplyMobEffects              = true;
        float const baseAttackDamage = std::max(1.0f, player.calculateAttackDamage(target, dmgSettings));
        applyTargetMinecartHurtSteps(target, baseAttackDamage, true);
    });

    listeners[8] = bus.emplaceListener<ll::event::ActorHurtEvent>([](ll::event::ActorHurtEvent& event) {
        auto& target = event.self();
        if (target.isClientSide() || target.getTypeName() != "tacz:target_minecart" || target.mRemoved) return;
        auto const cause = event.source().mCause;
        if (cause == Cause::BlockExplosion || cause == Cause::EntityExplosion || cause == Cause::Fireworks) {
            event.cancel();
            return;
        }
        if (cause == Cause::Void || cause == Cause::SelfDestruct || cause == Cause::Override) {
            return;
        }
        if (cause == Cause::Projectile) {
            event.cancel();
            auto const& src = event.source();
            if (src.getDamagingEntityUniqueID() == taczHandledMinecartHurtProj) {
                taczHandledMinecartHurtFlag = true;
            }
            Actor* shooter = target.getLevel().fetchEntity(src.getEntityUniqueID(), false);
            handleTargetMinecartProjectileHit(target, shooter, std::max(0.0f, event.damage()));
            return;
        }
        event.cancel();
        applyTargetMinecartHurtSteps(target, std::max(1.0f, event.damage()), false);
    });
}

void disable() {
    if (projectileOnHitHooked) {
        TaczProjectileOnHitHook::unhook();
        projectileOnHitHooked = false;
    }
    if (getResourceDropsHooked) {
        TaczGetResourceDropsHook::unhook();
        getResourceDropsHooked = false;
    }
    if (blockSourceRemoveBlockHooked) {
        TaczPreRemovalRemoveBlockHook::unhook();
        blockSourceRemoveBlockHooked = false;
    }
    if (blockSourceSetBlock6Hooked) {
        TaczPreRemovalSetBlock6Hook::unhook();
        blockSourceSetBlock6Hooked = false;
    }
    if (blockSourceSetBlock5Hooked) {
        TaczPreRemovalSetBlock5Hook::unhook();
        blockSourceSetBlock5Hooked = false;
    }
    if (targetMinecartPickHooked) {
        TargetMinecartPickActorHook::unhook();
        targetMinecartPickHooked = false;
    }
    if (hopperPullAboveHooked) {
        AmmoStorageHopperPullAboveHook::unhook();
        hopperPullAboveHooked = false;
    }
    if (hopperPushHooked) {
        AmmoStorageHopperPushHook::unhook();
        hopperPushHooked = false;
    }
    block::workbench::setServerTargetActorLoadHandler(nullptr);
    block::workbench::setServerAmmoStorageHandlers(nullptr, nullptr);
    block::workbench::setServerDisplayCaseHandlers(nullptr, nullptr);
    block::workbench::setServerPegboardHandlers(nullptr, nullptr);
    block::workbench::setServerStatueInteractHandler(nullptr);
    auto& bus = ll::event::EventBus::getInstance();
    for (auto& listener : listeners) {
        if (listener) bus.removeListener(listener);
        listener = nullptr;
    }
    std::vector<std::pair<int64_t, ItemStack>> leftovers;
    {
        std::lock_guard lock(mutex);
        pendingResets.clear();
        pendingLoadedTargetResets.clear();
        statueInteractTimes.clear();
        lockToggleTimes.clear();
        upgradeInteractTimes.clear();
        ammoInteractLastTicks.clear();
        ammoPickFeedback.clear();
        pendingPegboardPlaces.clear();
        pendingAmmoStoragePlaces.clear();
        minecartHurtStates.clear();
        minecartPlaceTimes.clear();
        targetMinecartTrackedIntegrity.clear();
        for (auto& [uid, sess] : ammoStorageSessions) {
            if (!sess.cursor.isNull()) {
                leftovers.emplace_back(uid, std::move(sess.cursor));
            }
        }
        ammoStorageSessions.clear();
        ammoStorageHybridFallbackPlayers.clear();
    }
    if (auto level = ll::service::getLevel()) {
        for (auto& [uid, cursor] : leftovers) {
            if (auto* actor = level->fetchEntity(ActorUniqueID{uid}, false); actor && actor->isPlayer()) {
                returnSessionCursorToPlayer(*static_cast<Player*>(actor), cursor);
            }
        }
    }
}

} // namespace tacz::server::blocks
