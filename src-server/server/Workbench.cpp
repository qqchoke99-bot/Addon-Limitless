#include "server/Workbench.h"
#include "config/RuntimeConfig.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

#include "ll/api/event/EventBus.h"
#include "ll/api/event/ListenerBase.h"
#include "ll/api/event/player/PlayerDestroyBlockEvent.h"
#include "ll/api/event/player/PlayerDisconnectEvent.h"
#include "ll/api/event/player/PlayerPlaceBlockEvent.h"
#include "ll/api/event/player/PlayerUseItemEvent.h"
#include "ll/api/io/Logger.h"
#include "ll/api/memory/Hook.h"
#include "ll/api/network/packet/Packet.h"
#include "ll/api/service/Bedrock.h"
#include "ll/api/thread/ServerThreadExecutor.h"

#include "mc/deps/core/math/Vec3.h"
#include "mc/deps/core/string/HashedString.h"
#include "mc/safety/RedactableString.h"
#include "mc/deps/nbt/ByteTag.h"
#include "mc/deps/nbt/CompoundTag.h"
#include "mc/deps/nbt/CompoundTagVariant.h"
#include "mc/deps/nbt/DoubleTag.h"
#include "mc/deps/nbt/FloatTag.h"
#include "mc/deps/nbt/Int64Tag.h"
#include "mc/deps/nbt/IntTag.h"
#include "mc/deps/nbt/ListTag.h"
#include "mc/deps/nbt/StringTag.h"
#include "mc/legacy/ActorUniqueID.h"
#include "mc/network/ServerNetworkHandler.h"
#include "mc/network/packet/InventorySlotPacket.h"
#include "mc/server/ServerPlayer.h"
#include "mc/world/ContainerID.h"
#include "mc/world/actor/player/Inventory.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/item/Item.h"
#include "mc/world/item/ItemStack.h"
#include "mc/world/item/ItemTag.h"
#include "mc/world/item/SaveContext.h"
#include "mc/world/level/BlockDestroySound.h"
#include "mc/world/level/BlockPos.h"
#include "mc/world/level/BlockSource.h"
#include "mc/world/level/IBlockSource.h"
#include "mc/world/level/Level.h"
#include "mc/world/level/Spawner.h"
#include "mc/world/level/block/Block.h"
#include "mc/world/level/block/BlockChangeContext.h"
#include "mc/world/level/block/actor/BlockActor.h"
#include "mc/world/level/block/actor/BlockActorType.h"
#include "mc/world/level/block/actor/DecoratedPotBlockActor.h"
#include "mc/world/level/block/actor/VanillaBlockActor.h"
#include "mc/world/level/dimension/Dimension.h"
#include "mc/world/level/material/Material.h"

#include "block/WorkbenchBlock.h"
#include "debug/InventoryWatch.h"
#include "gun/WorkbenchCraft.h"
#include "mod/TaczMod.h"
#include "model/AmmoStorage.h"
#include "model/TaczBlocks.h"
#include "nbt/AmmoItem.h"
#include "nbt/GunItem.h"
#include "nbt/GunNbt.h"
#include "nbt/InventorySync.h"
#include "nbt/PackItem.h"
#include "net/WorkbenchPackets.h"
#include "server/TaczBlocks.h"

namespace tacz::server::workbench {
namespace {

using Clock = std::chrono::steady_clock;
namespace wb = tacz::gun::workbench;

constexpr auto OpenDebounce = std::chrono::milliseconds(150);

struct TableBlockState {
    std::string cardinal = "north";
    int         part     = 0;
};

struct Session {
    pack::ResourceId  blockId{"tacz", "gun_smith_table"};
    BlockPos          rootPos{};
    int               dimension          = 0;
    uint64_t          openSequence       = 0;
    uint64_t          lastCraftSequence  = 0;
    bool              tableFilterEnabled = true;
    Clock::time_point lastOpenAt{};
    Clock::time_point lastInteractAt{};
};

struct PendingPlacement {
    int               dimension = 0;
    BlockPos          pos{};
    BlockPos          rawPos{};
    std::string       blockName;
    pack::ResourceId  packBlockId{"tacz", "gun_smith_table"};
    Clock::time_point at{};
};

std::mutex                                    mutex;
std::unordered_map<int64_t, Session>          sessions;
std::unordered_map<int64_t, PendingPlacement> pendingPlacements;
uint64_t                                      nextOpenSequence = 0;
std::array<ll::event::ListenerPtr, 5>         listeners;
std::atomic<bool>                             tableFilterConfig{true};
bool                                          pickBlockHooked = false;

ll::io::Logger& logger() { return TaczMod::getInstance().getSelf().getLogger(); }

bool readWorkbenchConfigFromDisk() {
    bool enabled = true;
    try {
        auto const cfgDir  = TaczMod::getInstance().getSelf().getModDir() / "config";
        auto const cfgPath = cfgDir / "workbench.json";
        std::error_code ec;
        if (!std::filesystem::exists(cfgPath, ec)) {
            std::filesystem::create_directories(cfgDir, ec);
            std::ofstream out(cfgPath);
            if (out) {
                out << "{\n  \"enable_table_filter\": true\n}\n";
            }
            return true;
        }
        std::ifstream in(cfgPath);
        if (in) {
            std::ostringstream ss;
            ss << in.rdbuf();
            auto parsed = nlohmann::json::parse(ss.str(), nullptr, false);
            if (!parsed.is_discarded() && parsed.is_object()) {
                if (auto it = parsed.find("enable_table_filter"); it != parsed.end() && it->is_boolean()) {
                    enabled = it->get<bool>();
                }
            }
        }
    } catch (std::exception const& e) {
        logger().warn("[workbench] failed to load config/workbench.json: {}", e.what());
    }
    return enabled;
}

bool writeBlockActorPackId(BlockSource& region, BlockPos const& pos, pack::ResourceId const& packId) {
    if (auto* actor = region.getBlockEntity(pos); actor && actor->getType() == BlockActorType::DecoratedPot) {
        block::workbench::applyPackIdToWorkbenchActor(*actor, packId);
        auto* vanilla = static_cast<VanillaBlockActor*>(actor);
        vanilla->setChanged();
        region.fireBlockEntityChanged(*vanilla);
        vanilla->refresh(region);
        return true;
    }
    return false;
}

pack::ResourceId readBlockActorPackId(BlockSource const& region, BlockPos const& pos, std::string_view blockName) {
    if (auto const* actor = region.getBlockEntity(pos)) {
        if (auto parsed = block::workbench::readPackIdFromWorkbenchActor(*actor)) {
            return *parsed;
        }
    }
    return wb::defaultPackBlockIdForBlockName(blockName);
}

bool isServerSidePlayer(Player& player) {
    if (player.isClientSide() || !ll::service::getLevel()) return false;
    return ServerPlayer::tryGetFromEntity(player.getEntityContext(), false) != nullptr;
}

Player* senderOf(NetworkIdentifier const& netId, SubClientId subId) {
    auto handler = ll::service::getServerNetworkHandler();
    return handler ? handler->_getServerPlayer(netId, subId) : nullptr;
}

TableBlockState readTableState(Block const& block) {
    TableBlockState out;
    auto const& ser = block.mSerializationId.get();
    if (!ser.contains("states", Tag::Compound)) return out;
    auto const& states = ser["states"].get<CompoundTag>();
    if (states.contains("minecraft:cardinal_direction", Tag::String)) {
        out.cardinal = static_cast<std::string const&>(states["minecraft:cardinal_direction"]);
    }
    if (states.contains("tacz:part", Tag::Int)) {
        out.part = static_cast<int>(states["tacz:part"]);
    } else if (states.contains("tacz:part", Tag::Byte)) {
        out.part = static_cast<int>(states["tacz:part"]);
    }
    return out;
}

optional_ref<Block const> makeTablePartnerBlock(Block const& footBlock, TableBlockState const& state, int targetPart) {
    if (auto clone = footBlock.mSerializationId.get().clone()) {
        if (clone->contains("states", Tag::Compound)) {
            (*clone)["states"].get<CompoundTag>()["tacz:part"] = IntTag{targetPart};
            if (auto resolved = Block::tryGetFromRegistry(*clone)) return resolved;
        }
    }
    Block::BlockStatesType states;
    states.emplace_back("minecraft:cardinal_direction", state.cardinal);
    states.emplace_back("tacz:part", targetPart);
    return Block::tryGetFromRegistry(HashedString{footBlock.getTypeName()}, states);
}

bool isReplaceableForPartner(BlockSource const& region, BlockPos const& pos, Block const& block) {
    if (block.isAir() || block.getMaterial().mLiquid) return true;
    return block.getBlockType().canBeBuiltOver(block, region, pos);
}

bool isWithinHeightAndLoaded(BlockSource const& region, BlockPos const& pos) {
    if (pos.y < region.getMinHeight() || pos.y >= region.getMaxHeight()) return false;
    return region.hasChunksAt(pos, 0, false);
}

std::optional<BlockPos> partnerOf(std::string_view blockName, BlockPos const& pos, TableBlockState const& state) {
    switch (wb::workbenchShapeForBlockName(blockName)) {
    case wb::WorkbenchShape::OneByOne:
        return std::nullopt;
    case wb::WorkbenchShape::OneByTwoVertical:
        return state.part == 0 ? BlockPos{pos.x, pos.y + 1, pos.z} : BlockPos{pos.x, pos.y - 1, pos.z};
    case wb::WorkbenchShape::TwoByOneHorizontal: {
        auto const off = wb::footToHeadOffset(state.cardinal);
        return state.part == 0 ? BlockPos{pos.x + off.dx, pos.y, pos.z + off.dz}
                               : BlockPos{pos.x - off.dx, pos.y, pos.z - off.dz};
    }
    }
    return std::nullopt;
}

BlockPos footOf(std::string_view blockName, BlockPos const& pos, TableBlockState const& state) {
    if (wb::workbenchShapeForBlockName(blockName) == wb::WorkbenchShape::OneByOne || state.part == 0) {
        return pos;
    }
    return partnerOf(blockName, pos, state).value_or(pos);
}

double distanceSqToTable(Vec3 const& playerPos, BlockPos const& pos) {
    double const dx = static_cast<double>(playerPos.x) - (static_cast<double>(pos.x) + 0.5);
    double const dy = static_cast<double>(playerPos.y) - (static_cast<double>(pos.y) + 0.5);
    double const dz = static_cast<double>(playerPos.z) - (static_cast<double>(pos.z) + 0.5);
    return dx * dx + dy * dy + dz * dz;
}

bool playerNearTable(Player const& player, BlockSource const& region, BlockPos const& rootPos) {
    if (!isWithinHeightAndLoaded(region, rootPos)) return false;
    auto const& rootBlock = region.getBlock(rootPos);
    if (!wb::isWorkbenchBlockName(rootBlock.getTypeName())) return false;
    auto const   state     = readTableState(rootBlock);
    auto const   partner   = partnerOf(rootBlock.getTypeName(), rootPos, state);
    double const maxDistSq = wb::MaxInteractDistance * wb::MaxInteractDistance;
    auto const&  pPos      = player.getPosition();
    if (distanceSqToTable(pPos, rootPos) <= maxDistSq) return true;
    return partner && distanceSqToTable(pPos, *partner) <= maxDistSq;
}

std::unique_ptr<Tag> jsonToTag(nlohmann::json const& value) {
    if (value.is_boolean()) return std::make_unique<ByteTag>(value.get<bool>() ? 1 : 0);
    if (value.is_number_integer()) {
        int64_t const v = value.get<int64_t>();
        if (v >= std::numeric_limits<int32_t>::min() && v <= std::numeric_limits<int32_t>::max()) {
            return std::make_unique<IntTag>(static_cast<int32_t>(v));
        }
        return std::make_unique<Int64Tag>(v);
    }
    if (value.is_number_float()) return std::make_unique<FloatTag>(value.get<float>());
    if (value.is_string()) return std::make_unique<StringTag>(value.get<std::string>());
    if (value.is_object()) {
        auto compound = std::make_unique<CompoundTag>();
        for (auto const& [k, v] : value.items()) {
            if (auto child = jsonToTag(v)) {
                compound->put(k, std::move(child));
            }
        }
        return compound;
    }
    if (value.is_array()) {
        auto list = std::make_unique<ListTag>();
        for (auto const& elem : value) {
            if (auto child = jsonToTag(elem)) list->add(std::move(child));
        }
        return list;
    }
    return nullptr;
}

void mergeJsonNbt(CompoundTag& dst, nlohmann::json const& obj) {
    if (!obj.is_object()) return;
    for (auto const& [k, v] : obj.items()) {
        if (auto tag = jsonToTag(v)) {
            dst.put(k, std::move(tag));
        }
    }
}

void giveStackWithSync(Player& player, ItemStack& stack, char const* reason) {
    if (stack.isNull()) return;
    auto& inventory = player.getInventory();
    int const size  = inventory.getContainerSize();
    struct BeforeSlot {
        bool        wasNull = true;
        int         count   = 0;
        std::string typeName;
    };
    std::vector<BeforeSlot> before(static_cast<size_t>(size));
    for (int slot = 0; slot < size; ++slot) {
        auto const& cur = inventory.getItem(slot);
        before[static_cast<size_t>(slot)] = {cur.isNull(), cur.isNull() ? 0 : static_cast<int>(cur.mCount), cur.isNull() ? std::string{} : cur.getTypeName()};
    }
    {
        debug::invwatch::ModWriteScope modWrite{reason, -1, &inventory};
        inventory.add(stack);
    }
    for (int slot = 0; slot < size; ++slot) {
        auto const& cur = inventory.getItem(slot);
        auto const& old = before[static_cast<size_t>(slot)];
        bool const changed = (old.wasNull != cur.isNull())
                          || (!cur.isNull() && (static_cast<int>(cur.mCount) != old.count || cur.getTypeName() != old.typeName));
        if (changed) nbt::sendTrackedInventorySlot(player, slot, old.count, reason);
    }
    if (!stack.isNull()) {
        player.drop(stack, false);
    }
}

bool deliverCraftedOutput(Player& player, pack::GunPackRegistry const& packs, pack::RecipeResult const& res) {
    switch (res.kind) {
    case pack::RecipeResultKind::Gun: {
        auto const* gun = packs.gun(res.id);
        if (!gun) return false;
        for (int i = 0; i < res.count; ++i) {
            ItemStack stack;
            stack.reinit(std::string(pack::itemType(pack::ItemKind::Gun)), 1, 0);
            if (stack.isNull()) return false;
            auto tag                    = std::make_unique<CompoundTag>();
            (*tag)[nbt::GunId]          = StringTag{res.id.toString()};
            auto mode                   = gun->data.fireModes.empty() ? std::nullopt : gun->data.fireModes.front();
            (*tag)[nbt::GunFireMode]    = StringTag{nbt::fireModeName(mode)};
            (*tag)[nbt::GunCurrentAmmoCount] = IntTag{std::max(0, res.ammoCount)};
            (*tag)[nbt::HasBulletInBarrel]   = ByteTag{0};
            if (gun->data.heat) (*tag)["HeatAmount"] = FloatTag{0.0f};
            for (auto const& [slotConst, attId] : res.attachments) {
                if (!packs.attachment(attId)) continue;
                ItemStack attStack;
                attStack.reinit(std::string(pack::itemType(pack::ItemKind::Attachment)), 1, 0);
                if (attStack.isNull()) continue;
                nbt::writeAttachmentId(attStack, attId);
                if (auto saved = attStack.save(SaveContext{})) {
                    (*saved)["id"]    = StringTag{std::string(pack::itemType(pack::ItemKind::Attachment))};
                    (*saved)["Count"] = ByteTag{1};
                    (*tag)["Attachment" + slotConst] = *saved;
                }
            }
            nbt::applyDefaultBuiltInAttachments(*tag, packs, gun->data);
            if (res.nbt) mergeJsonNbt(*tag, *res.nbt);
            stack.setUserData(std::move(tag));
            giveStackWithSync(player, stack, "workbench-craft/gun");
        }
        return true;
    }
    case pack::RecipeResultKind::Ammo: {
        auto const* ammo = packs.ammo(res.id);
        if (!ammo) return false;
        if (!res.nbt) {
            return nbt::giveAmmo(player, res.id, res.count) > 0;
        }
        int const limit = pack::ammoStackLimit(ammo->index.stackSize);
        for (int chunk : pack::splitAmmo(res.count, limit)) {
            ItemStack stack;
            stack.reinit(std::string(pack::itemType(pack::ItemKind::Ammo)), chunk, 0);
            if (stack.isNull()) return false;
            auto tag           = std::make_unique<CompoundTag>();
            (*tag)[nbt::AmmoId] = StringTag{res.id.toString()};
            mergeJsonNbt(*tag, *res.nbt);
            stack.setUserData(std::move(tag));
            giveStackWithSync(player, stack, "workbench-craft/ammo");
        }
        return true;
    }
    case pack::RecipeResultKind::Attachment: {
        if (!packs.attachment(res.id)) return false;
        for (int i = 0; i < res.count; ++i) {
            ItemStack stack;
            stack.reinit(std::string(pack::itemType(pack::ItemKind::Attachment)), 1, 0);
            if (stack.isNull()) return false;
            auto tag               = std::make_unique<CompoundTag>();
            (*tag)["AttachmentId"] = StringTag{res.id.toString()};
            if (res.nbt) mergeJsonNbt(*tag, *res.nbt);
            stack.setUserData(std::move(tag));
            giveStackWithSync(player, stack, "workbench-craft/attachment");
        }
        return true;
    }
    case pack::RecipeResultKind::Custom: {
        std::string const bedrockId = wb::mapJavaItemToBedrock(res.id.toString());
        ItemStack probe;
        probe.reinit(bedrockId, 1, 0);
        if (probe.isNull()) {
            probe.reinit(res.id.toString(), 1, 0);
            if (probe.isNull()) return false;
        }
        std::string const resolvedId = probe.getTypeName();
        int const         maxStack   = std::max(1, static_cast<int>(probe.getMaxStackSize()));
        int               remaining  = std::max(1, res.count);
        while (remaining > 0) {
            int const chunk = std::min(remaining, maxStack);
            ItemStack stack;
            stack.reinit(resolvedId, chunk, 0);
            if (stack.isNull()) return false;
            if (res.nbt) {
                auto tag = stack.mUserData ? stack.mUserData->clone() : std::make_unique<CompoundTag>();
                nlohmann::json resolvedNbt = *res.nbt;
                if (auto disp = resolvedNbt.find("display"); disp != resolvedNbt.end() && disp->is_object()) {
                    if (auto customName = wb::extractCustomNbtDisplayName(packs, res.nbt, "zh_cn");
                        customName && !customName->empty()) {
                        (*disp)["Name"] = *customName;
                    }
                }
                mergeJsonNbt(*tag, resolvedNbt);
                stack.setUserData(std::move(tag));
            }
            if (wb::isWorkbenchBlockName(resolvedId) && !nbt::readBlockId(stack)) {
                nbt::writeBlockId(stack, wb::defaultPackBlockIdForBlockName(resolvedId));
            }
            giveStackWithSync(player, stack, "workbench-craft/custom");
            remaining -= chunk;
        }
        return true;
    }
    }
    return false;
}

void handleCraftRequest(Player& player, wb::wire::CraftRequestMsg const& req) {
    auto reply = [&](bool ok, std::string msg) {
        net::WorkbenchCraftResultPacket{wb::wire::CraftResultMsg{req.sequence, ok, std::move(msg)}}.sendTo(player);
    };

    if (!player.isAlive() || player.isDead() || player.isSpectator()) {
        reply(false, "cannot_craft");
        return;
    }

    int64_t const uid = player.getOrCreateUniqueID().rawID;
    Session       session;
    {
        std::lock_guard lock(mutex);
        auto it = sessions.find(uid);
        if (it == sessions.end()) {
            reply(false, "no_session");
            return;
        }
        if (req.sequence == 0 || req.sequence <= it->second.lastCraftSequence) {
            return; // replayed or out-of-order
        }
        it->second.lastCraftSequence = req.sequence;
        session                      = it->second;
    }

    if (static_cast<int>(player.getDimensionId()) != session.dimension
        || !playerNearTable(player, player.getDimensionBlockSource(), session.rootPos)) {
        reply(false, "too_far");
        return;
    }

    auto recipeId = pack::ResourceId::parse(req.recipeId);
    if (!recipeId) {
        reply(false, "invalid_recipe");
        return;
    }

    auto packs = TaczMod::getInstance().gunPacksSnapshot();
    auto const* recipe = packs->recipe(*recipeId);
    if (!recipe || !wb::isRecipeAllowedOnTable(*packs, session.blockId, *recipe, session.tableFilterEnabled)) {
        reply(false, "unavailable_recipe");
        return;
    }

    if (!player.isCreative()) {
        auto& inventory = player.getInventory();
        int const invSize = std::min(inventory.getContainerSize(), 36);
        std::vector<wb::InventorySlotSummary> slots;
        slots.reserve(static_cast<size_t>(invSize));
        for (int slot = 0; slot < invSize; ++slot) {
            auto const& stack = inventory.getItem(slot);
            slots.push_back({slot, stack.isNull() ? 0 : static_cast<int>(stack.mCount)});
        }

        auto matches = [&](size_t matIdx, size_t slotIdx) -> bool {
            auto const& stack = inventory.getItem(slots[slotIdx].slot);
            if (stack.isNull()) return false;
            return wb::matchesMaterial(
                recipe->materials[matIdx],
                stack.getTypeName(),
                [&](std::string const& tag) {
                    Item const* itemPtr = stack.mItem.get();
                    if (!itemPtr) return false;
                    ItemTag itemTag{HashedString{tag}};
                    return itemPtr->hasTag(itemTag);
                }
            );
        };
        auto need = [&](size_t matIdx) -> int { return recipe->materials[matIdx].count; };

        auto plan = wb::planMaterialDeduction(slots, recipe->materials.size(), matches, need);
        if (!plan.ok) {
            reply(false, "insufficient_materials");
            return;
        }

        // Phase 2: authoritative slot deduction with ModWriteScope + tracked slot sync.
        for (auto const& step : plan.steps) {
            auto const& cur = inventory.getItem(step.slot);
            int const before = cur.isNull() ? 0 : static_cast<int>(cur.mCount);
            ItemStack next(cur);
            next.remove(step.removeCount);
            {
                debug::invwatch::ModWriteScope modWrite{"workbench-craft/deduct", step.slot, &inventory};
                inventory.setItemWithForceBalance(step.slot, next, true);
            }
            nbt::sendTrackedInventorySlot(player, step.slot, before, "workbench-craft/deduct");
        }
    }

    if (!deliverCraftedOutput(player, *packs, recipe->result)) {
        logger().warn("[workbench] failed to build output for recipe={} player={}", recipe->id.toString(), player.getRealName());
        reply(false, "output_failed");
        return;
    }

    logger().info("[workbench] {} crafted {} x{}", player.getRealName(), recipe->id.toString(), recipe->result.count);
    reply(true, {});
}

class WorkbenchCraftRequestHandler final
: public ll::network::PacketHandlerBase<WorkbenchCraftRequestHandler, net::WorkbenchCraftRequestPacket> {
public:
    void handlePacket(
        NetworkIdentifier const&               id,
        NetEventCallback&,
        ll::network::PacketSide,
        net::WorkbenchCraftRequestPacket const& packet
    ) const {
        if (!packet.request) return;
        auto* player = senderOf(id, packet.mSenderSubId);
        if (!player) return;
        handleCraftRequest(*player, *packet.request);
    }
};

bool ammoStorageBlockHasData(BlockSource const& region, BlockPos const& position, std::string_view blockName) {
    auto const* actor = region.getBlockEntity(position);
    if (!actor || actor->getType() != BlockActorType::DecoratedPot) return false;
    auto const&                pot         = static_cast<DecoratedPotBlockActor const&>(*actor);
    constexpr std::string_view kAmmoPrefix = "tacz_ammo:";
    auto const                 encoded     = model::blocks::unpackSherdSlots(*pot.mSherdItemNames, kAmmoPrefix);
    if (!encoded) return false;
    std::string_view const jsonView = std::string_view(*encoded).substr(kAmmoPrefix.size());
    auto const             state =
        model::ammostorage::decodeJson(jsonView, model::blocks::ammoStorageCapacityStacks(blockName));
    return state && !state->entries.empty();
}

LL_TYPE_INSTANCE_HOOK(
    WorkbenchPickBlockHook,
    ll::memory::HookPriority::Normal,
    ServerPlayer,
    &ServerPlayer::handleBlockPickRequestOnServer,
    void,
    BlockPos const& position,
    bool            withData
) {
    if (withData) {
        auto const& region = this->getDimensionBlockSource();
        if (isWithinHeightAndLoaded(region, position)) {
            std::string const& blockName = region.getBlock(position).getTypeName();
            if (wb::isWorkbenchBlockName(blockName)) {
                origin(position, false);
                return;
            }
            if (model::blocks::isAmmoStorageBlockName(blockName)) {
                if (!ammoStorageBlockHasData(region, position, blockName)) {
                    origin(position, false);
                    return;
                }
                origin(position, true);
                ItemStack const& picked = this->getSelectedItem();
                if (picked.isNull() || picked.getTypeName() != blockName) return;
                if (!picked.mUserData || !picked.mUserData->contains(block::workbench::AmmoStorageNbtKey, Tag::String)) {
                    if (this->isCreative()) {
                        origin(position, false);
                    }
                    return;
                }
                if (this->isCreative()) {
                    auto tag = picked.mUserData->clone();
                    for (std::string_view key : {"id", "sherds", "item", "isMovable", "x", "y", "z"}) {
                        tag->erase(key);
                    }
                    CompoundTag display =
                        tag->contains("display", Tag::Compound) ? (*tag)["display"].get<CompoundTag>() : CompoundTag{};
                    ListTag lore;
                    lore.add(std::make_unique<StringTag>("(+DATA)"));
                    display["Lore"]   = std::move(lore);
                    (*tag)["display"] = std::move(display);

                    ItemStack updated(picked);
                    updated.setUserData(std::move(tag));
                    int const slot   = this->getSelectedItemSlot();
                    int const before = picked.mCount;
                    auto&     inv    = this->getInventory();
                    {
                        debug::invwatch::ModWriteScope modWrite{"pick-block", slot, &inv};
                        inv.setItemWithForceBalance(slot, updated, true);
                    }
                    InventorySlotPacket packet{
                        InventorySlotPacketPayload{ContainerID::Inventory, slot, this->getSelectedItem()}
                    };
                    this->sendNetworkPacket(packet);
                    nbt::recordSentInventorySlot(*this, slot, before, "pick-block");
                }
                return;
            }
        }
    }
    origin(position, withData);
}

void handleServerWorkbenchUse(Player& player, BlockPos const& blockPos, Block const& block) {
    if (!isServerSidePlayer(player)) return;
    if (player.isSneaking() || !player.isAlive() || player.isDead() || player.isSpectator()) return;
    if (!wb::isWorkbenchBlockName(block.getTypeName())) return;

    // Defensively cancel any active item use state on server when opening the table.
    player.stopUsingItem();

    auto&          region  = player.getDimensionBlockSource();
    auto const     state   = readTableState(block);
    BlockPos const rootPos = footOf(block.getTypeName(), blockPos, state);
    pack::ResourceId blockId = readBlockActorPackId(region, rootPos, block.getTypeName());
    auto const       packs   = TaczMod::getInstance().gunPacksSnapshot();
    if (!packs->block(blockId)) {
        blockId = wb::defaultPackBlockIdForBlockName(block.getTypeName());
    }
    bool const filterEnabled = config::serverConfig().enableDefaultGunSmithTableFilter;

    int64_t const uid = player.getOrCreateUniqueID().rawID;
    auto const    now = Clock::now();
    uint64_t      seq = 0;
    {
        std::lock_guard lock(mutex);
        auto& sess          = sessions[uid];
        sess.lastInteractAt = now;
        if (sess.openSequence != 0 && sess.rootPos == rootPos && now - sess.lastOpenAt < OpenDebounce) {
            return;
        }
        seq                     = ++nextOpenSequence;
        sess.blockId            = blockId;
        sess.rootPos            = rootPos;
        sess.dimension          = static_cast<int>(player.getDimensionId());
        sess.openSequence       = seq;
        sess.tableFilterEnabled = filterEnabled;
        sess.lastOpenAt         = now;
    }
    net::WorkbenchOpenPacket{
        wb::wire::OpenMsg{blockId.toString(), rootPos.x, rootPos.y, rootPos.z, seq, filterEnabled}
    }.sendTo(player);
}

bool shouldSuppressServerUseItem(Player const& player) {
    if (player.isClientSide() || !ll::service::getLevel()) return false;
    if (server::blocks::shouldSuppressUseItem(player)) return true;
    auto const uid = const_cast<Player&>(player).getOrCreateUniqueID().rawID;
    auto const now = Clock::now();
    std::lock_guard lock(mutex);
    auto it = sessions.find(uid);
    if (it == sessions.end()) return false;
    return it->second.lastInteractAt != Clock::time_point{}
        && now - it->second.lastInteractAt < std::chrono::milliseconds(450);
}

} // namespace

void reloadConfig() {
    bool const enabled = config::serverConfig().enableDefaultGunSmithTableFilter;
    tableFilterConfig.store(enabled, std::memory_order_relaxed);
    logger().info("[workbench] enableDefaultGunSmithTableFilter={}", enabled);
}

void setTableFilterEnabled(bool enabled, bool persist) {
    tableFilterConfig.store(enabled, std::memory_order_release);
    if (persist) {
        auto cfg = config::serverConfig();
        cfg.enableDefaultGunSmithTableFilter = enabled;
        config::setServerConfig(cfg, true);
    }
}

bool isTableFilterEnabled() {
    return config::serverConfig().enableDefaultGunSmithTableFilter;
}

void enable() {
    reloadConfig();
    if (!pickBlockHooked) pickBlockHooked = WorkbenchPickBlockHook::hook() == 0;
    block::workbench::setServerInteractHandler(&handleServerWorkbenchUse);
    block::workbench::setServerSuppressUseItemChecker(&shouldSuppressServerUseItem);
    auto& bus = ll::event::EventBus::getInstance();

    listeners[0] = bus.emplaceListener<ll::event::PlayerPlacingBlockEvent>([](ll::event::PlayerPlacingBlockEvent& event) {
        auto& player = event.self();
        if (!isServerSidePlayer(player)) return;
        auto const& held = player.getSelectedItem();
        if (held.isNull() || !wb::isWorkbenchBlockName(held.getTypeName())) return;
        auto& region = player.getDimensionBlockSource();
        if (!isWithinHeightAndLoaded(region, event.pos())) {
            event.cancel();
            return;
        }
        auto const& clicked         = region.getBlock(event.pos());
        bool const  replacesClicked = clicked.getBlockType().canBeBuiltOver(clicked, region, event.pos());
        auto const  foot            = wb::workbenchFootPos(
            event.pos().x,
            event.pos().y,
            event.pos().z,
            event.face(),
            replacesClicked
        );
        BlockPos const footPos{foot.x, foot.y, foot.z};
        if (!isWithinHeightAndLoaded(region, footPos) || !isReplaceableForPartner(region, footPos, region.getBlock(footPos))) {
            event.cancel();
            return;
        }

        auto const shape = wb::workbenchShapeForBlockName(held.getTypeName());
        if (shape == wb::WorkbenchShape::TwoByOneHorizontal) {
            auto const     dir = wb::cardinalFromYaw(player.getRotation().y);
            auto const     off = wb::footToHeadOffset(dir);
            BlockPos const partner{footPos.x + off.dx, footPos.y, footPos.z + off.dz};
            if (!isWithinHeightAndLoaded(region, partner)
                || !isReplaceableForPartner(region, partner, region.getBlock(partner))) {
                event.cancel();
                return;
            }
        } else if (shape == wb::WorkbenchShape::OneByTwoVertical) {
            BlockPos const partner{footPos.x, footPos.y + 1, footPos.z};
            if (!isWithinHeightAndLoaded(region, partner)
                || !isReplaceableForPartner(region, partner, region.getBlock(partner))) {
                event.cancel();
                return;
            }
        }

        auto const packId = nbt::resolvedBlockId(held).value_or(wb::defaultPackBlockIdForBlockName(held.getTypeName()));
        std::lock_guard lock(mutex);
        pendingPlacements[player.getOrCreateUniqueID().rawID] = PendingPlacement{
            static_cast<int>(player.getDimensionId()),
            footPos,
            event.pos(),
            held.getTypeName(),
            packId,
            Clock::now(),
        };
    });

    listeners[1] = bus.emplaceListener<ll::event::PlayerPlacedBlockEvent>([](ll::event::PlayerPlacedBlockEvent& event) {
        auto& player = event.self();
        if (!isServerSidePlayer(player)) return;
        auto const& placed = event.placedBlock();
        if (!wb::isWorkbenchBlockName(placed.getTypeName())) return;
        auto const state = readTableState(placed);
        if (state.part != 0) return;

        pack::ResourceId packBlockId = wb::defaultPackBlockIdForBlockName(placed.getTypeName());
        auto const&      held        = player.getSelectedItem();
        if (!held.isNull() && held.getTypeName() == placed.getTypeName()) {
            if (auto heldId = nbt::readBlockId(held)) {
                packBlockId = *heldId;
            }
        }
        {
            std::lock_guard lock(mutex);
            int64_t const uid = player.getOrCreateUniqueID().rawID;
            if (auto it = pendingPlacements.find(uid); it != pendingPlacements.end()) {
                if (it->second.dimension == static_cast<int>(player.getDimensionId())
                    && (it->second.pos == event.pos() || it->second.rawPos == event.pos())
                    && it->second.blockName == placed.getTypeName()
                    && Clock::now() - it->second.at <= std::chrono::seconds(2)
                    && (held.isNull() || held.getTypeName() != placed.getTypeName() || !nbt::readBlockId(held))) {
                    packBlockId = it->second.packBlockId;
                }
                pendingPlacements.erase(it);
            }
        }

        // PlayerPlacedBlockEvent fires inside ScriptBlockGameplayHandler (before Bedrock places the foot block /
        // creates its BlockActor), so register the packId for CreateWorkbenchBlockActorHook AND verify after place.
        block::workbench::registerPendingWorkbenchActorPackId(event.pos(), placed.getTypeName(), packBlockId);

        auto& region = player.getDimensionBlockSource();
        writeBlockActorPackId(region, event.pos(), packBlockId);

        if (auto partner = partnerOf(placed.getTypeName(), event.pos(), state)) {
            if (isWithinHeightAndLoaded(region, *partner)
                && isReplaceableForPartner(region, *partner, region.getBlock(*partner))) {
                if (auto headBlock = makeTablePartnerBlock(placed, state, 1)) {
                    block::workbench::registerPendingWorkbenchActorPackId(*partner, placed.getTypeName(), packBlockId);
                    region.setBlock(*partner, *headBlock, 3, nullptr, BlockChangeContext{});
                    writeBlockActorPackId(region, *partner, packBlockId);
                } else {
                    logger().warn("[workbench] could not resolve partner block permutation dir={}", state.cardinal);
                }
            }
        }

        int const         dimId     = static_cast<int>(player.getDimensionId());
        BlockPos const    footPos   = event.pos();
        std::string const blockName = placed.getTypeName();
        ll::thread::ServerThreadExecutor::getDefault().execute(
            [dimId, footPos, blockName, packBlockId] {
                auto level = ll::service::getLevel();
                if (!level) return;
                auto dim = level->getDimension(dimId).lock();
                if (!dim) return;
                auto& dimRegion = dim->getBlockSourceFromMainChunkSource();
                if (!isWithinHeightAndLoaded(dimRegion, footPos)) return;
                if (dimRegion.getBlock(footPos).getTypeName() != blockName) return;
                bool const stamped = writeBlockActorPackId(dimRegion, footPos, packBlockId);
                logger().info(
                    "[workbench] placed {} block={} pos=({},{},{}) actorStamped={}",
                    packBlockId.toString(),
                    blockName,
                    footPos.x,
                    footPos.y,
                    footPos.z,
                    stamped
                );
            }
        );
    });

    listeners[2] = bus.emplaceListener<ll::event::PlayerDestroyBlockEvent>([](ll::event::PlayerDestroyBlockEvent& event) {
        auto& player = event.self();
        if (!isServerSidePlayer(player)) return;
        if (nbt::readGun(player.getSelectedItem())) {
            event.cancel();
            return;
        }
        auto&       region = player.getDimensionBlockSource();
        auto const& block  = region.getBlock(event.pos());
        if (!wb::isWorkbenchBlockName(block.getTypeName())) return;
        if (player.isCreative()) return;

        std::string const blockName = block.getTypeName();
        auto const        state     = readTableState(block);
        BlockPos const    rootPos   = footOf(blockName, event.pos(), state);

        pack::ResourceId packBlockId = readBlockActorPackId(region, rootPos, blockName);
        if (rootPos != event.pos() && packBlockId == wb::defaultPackBlockIdForBlockName(blockName)) {
            packBlockId = readBlockActorPackId(region, event.pos(), blockName);
        }

        event.cancel();
        region.getLevel().destroyBlock(region, event.pos(), false, BlockChangeContext{}, BlockDestroySound::Play);
        ItemStack dropStack;
        dropStack.reinit(blockName, 1, 0);
        if (!dropStack.isNull()) {
            nbt::writeBlockId(dropStack, packBlockId);
            Vec3 center{
                static_cast<float>(event.pos().x) + 0.5f,
                static_cast<float>(event.pos().y) + 0.5f,
                static_cast<float>(event.pos().z) + 0.5f
            };
            region.getLevel().getSpawner().spawnItem(region, dropStack, nullptr, center, 10);
        }
    });

    listeners[3] = bus.emplaceListener<ll::event::PlayerDisconnectEvent>([](ll::event::PlayerDisconnectEvent& event) {
        std::lock_guard lock(mutex);
        auto const      uid = event.self().getOrCreateUniqueID().rawID;
        sessions.erase(uid);
        pendingPlacements.erase(uid);
    });

    listeners[4] = bus.emplaceListener<ll::event::PlayerUseItemEvent>([](ll::event::PlayerUseItemEvent& event) {
        auto& player = event.self();
        if (!isServerSidePlayer(player) || !shouldSuppressServerUseItem(player)) return;
        player.stopUsingItem();
        event.cancel();
        static std::atomic<int> traceCount{0};
        if (traceCount.fetch_add(1) < 6) {
            auto const& item = event.item();
            logger().info(
                "[workbench] suppressed server PlayerUseItemEvent item={}",
                item.isNull() ? "<null>" : item.getTypeName()
            );
        }
    });
}

void disable() {
    block::workbench::setServerSuppressUseItemChecker(nullptr);
    block::workbench::setServerInteractHandler(nullptr);
    if (pickBlockHooked) {
        WorkbenchPickBlockHook::unhook();
        pickBlockHooked = false;
    }
    auto& bus = ll::event::EventBus::getInstance();
    for (auto& listener : listeners) {
        if (listener) bus.removeListener(listener);
        listener = nullptr;
    }
    std::lock_guard lock(mutex);
    sessions.clear();
    pendingPlacements.clear();
}

void cleanupBeforeRemoval(BlockSource& region, BlockPos const& pos, Block const& block) {
    std::string const blockName = block.getTypeName();
    if (!wb::isWorkbenchBlockName(blockName)) return;
    auto const state   = readTableState(block);
    auto const partner = partnerOf(blockName, pos, state);
    if (!partner || !isWithinHeightAndLoaded(region, *partner)) return;
    auto const& partnerBlock = region.getBlock(*partner);
    if (partnerBlock.getTypeName() != blockName) return;
    if (readTableState(partnerBlock).part != state.part) {
        if (auto air = Block::tryGetFromRegistry(HashedString{"minecraft:air"})) {
            region.setBlock(*partner, *air, 3, nullptr, BlockChangeContext{});
        }
    }
}

std::optional<ItemStack> buildDropStack(IConstBlockSource const& region, BlockPos const& pos, Block const& block) {
    std::string const blockName = block.getTypeName();
    if (!wb::isWorkbenchBlockName(blockName)) return std::nullopt;
    auto const state = readTableState(block);
    if (wb::workbenchShapeForBlockName(blockName) != wb::WorkbenchShape::OneByOne && state.part != 0) {
        return ItemStack::EMPTY_ITEM();
    }
    pack::ResourceId packBlockId = wb::defaultPackBlockIdForBlockName(blockName);
    if (auto const* actor = region.getBlockEntity(pos)) {
        if (auto parsed = block::workbench::readPackIdFromWorkbenchActor(*actor)) {
            packBlockId = *parsed;
        }
    }
    ItemStack dropStack;
    dropStack.reinit(blockName, 1, 0);
    if (!dropStack.isNull()) nbt::writeBlockId(dropStack, packBlockId);
    return dropStack;
}

} // namespace tacz::server::workbench
