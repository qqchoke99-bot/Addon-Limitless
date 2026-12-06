#include "server/Shooter.h"
#include "config/RuntimeConfig.h"
#include "server/InventoryWatch.h"
#include "mc/server/commands/CommandPermissionLevel.h"
#include "server/Melee.h"
#include "net/MeleePackets.h"
#include "events/GunMeleeEvent.h"
#include "debug/InventoryWatch.h"
#include "debug/RenderDebug.h"
#include "server/HitInput.h"
#include "server/CrawlProbe.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <sstream>
#include <unordered_map>
#include <unordered_set>
#include <type_traits>
#include <cmath>
#include <vector>

#include "ll/api/event/EventBus.h"
#include "ll/api/event/ListenerBase.h"
#include "ll/api/event/player/PlayerDisconnectEvent.h"
#include "ll/api/event/player/PlayerDieEvent.h"
#include "ll/api/event/player/PlayerJoinEvent.h"
#include "ll/api/event/player/PlayerRespawnEvent.h"
#include "ll/api/event/server/ServerStoppingEvent.h"
#include "ll/api/event/world/ServerLevelTickEvent.h"
#include "ll/api/io/Logger.h"
#include "ll/api/memory/Hook.h"
#include "ll/api/network/packet/Packet.h"
#include "ll/api/service/Bedrock.h"

#include "mc/legacy/ActorUniqueID.h"
#include "mc/legacy/ActorRuntimeID.h"
#include "mc/network/ServerNetworkHandler.h"
#include "mc/network/MinecraftPackets.h"
#include "mc/network/packet/SetActorMotionPacket.h"
#include "mc/deps/ecs/gamerefs_entity/EntityContext.h"
#include "mc/entity/components/ReplayStateComponent.h"
#include "mc/entity/components/PlayerChangeDimensionRequestComponent.h"
#include "mc/server/ServerPlayer.h"
#include "mc/world/actor/Actor.h"
#include "mc/world/actor/ActorCategory.h"
#include "mc/world/actor/Mob.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/level/BlockSource.h"
#include "mc/world/phys/AABB.h"
#include "mc/world/actor/player/Inventory.h"
#include "mc/entity/components/ActorEquipmentComponent.h"
#include "mc/world/SimpleContainer.h"
#include "mc/world/level/Level.h"
#include "mc/deps/nbt/CompoundTag.h"
#include "mc/deps/nbt/ListTag.h"
#include "mc/deps/nbt/StringTag.h"
#include "mc/world/attribute/AttributeInstance.h"
#include "mc/world/attribute/AttributeModifier.h"
#include "mc/world/attribute/MutableAttributeWithContext.h"
#include "mc/world/attribute/SharedAttributes.h"

#include "gun/Reload.h"
#include "gun/UnloadAmmo.h"
#include "gun/UnloadActions.h"
#include "gun/UnloadProtocol.h"
#include "gun/ChargeRules.h"
#include "net/ChargeInputPacket.h"
#include "gun/DrawRules.h"
#include "gun/ShootRules.h"
#include "gun/TaskPump.h"
#include "gun/ShooterCooldowns.h"
#include "gun/ShooterInaccuracy.h"
#include "pack/AttachmentEffects.h"
#include "gun/HeatSync.h"
#include "gun/RecoilPush.h"
#include "gun/RecoilMotionPacket.h"
#include "gun/Sprint.h"
#include "model/Aiming.h"
#include "lua/GunLogic.h"
#include "mod/TaczMod.h"
#include "nbt/AmmoItem.h"
#include "nbt/InventoryAmmo.h"
#include "gun/UnloadEligibility.h"
#include "nbt/GunItem.h"
#include "net/GunPackets.h"
#include "server/BulletSystem.h"

namespace tacz::server::shooter {
namespace {

using Clock = std::chrono::steady_clock;
uint64_t recoilPushTick = 0; // existing server tick callback, not a new engine hook
uint64_t nextUnloadScope = 0; // never reset on world stop; stop issuing on exhaustion
uint64_t meleeWorld=1, nextMeleeAction=0;
gun::melee::ActionClock meleeClock;
uint64_t meleeAcceptTick=UINT64_MAX;
unsigned meleeAccepts=0;
std::atomic<bool> shootNetworkCheckEnabled{true};
std::atomic<bool> shootCooldownCheckEnabled{true};
size_t shooterServerConfigListenerId{0};

void applyServerChecksConfig(model::config::ServerGameplayConfig const& cfg) {
    shootNetworkCheckEnabled.store(cfg.serverShootNetworkCheck, std::memory_order_release);
    shootCooldownCheckEnabled.store(cfg.serverShootCooldownCheck, std::memory_order_release);
    debug::debugMode.store(cfg.debugMode, std::memory_order_release);
}

void loadServerConfigFromDisk() {
    applyServerChecksConfig(config::serverConfig());
}

ll::io::Logger& logger() { return TaczMod::getInstance().getSelf().getLogger(); }

int64_t serverNowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count();
}

// Not called: uses Bedrock native motion, not Java's per-tick position difference.
// Ground motion includes gravity residue (0,-0.0784,0), so Java's 0.05 threshold
// judges a stationary player MOVE. Raising it to 0.0785 would fix flat-ground
// standing, but could judge a carried player STAND while actually moving (future
// moving-platform mod, vehicle, or a mob stood on): native motion is expected not
// to include platform motion, NOT verified live. Kept as an option for possible
// future moving-platform mods; compiled, never used by gameplay or diagnostics.
[[maybe_unused]] glm::dvec3 unusedNativePosDeltaInaccuracyMovement(Player& player) {
    auto delta = player.getPosDelta();
    return {delta.x, delta.y, delta.z};
}

int64_t boltNowMs() {
    // getBoltTime uses Java's wall-clock elapsed milliseconds, not shot timestamps.
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

// ShooterDataHolder, reduced to what is implemented.
struct ShooterState {
    gun::ChargeState charge;
    bool chargeActive = false;
    int64_t chargeScope = 0;
    unsigned recoilLookSamples = 0;
    bool isAiming = false;
    float aimingProgress = 0;
    int64_t aimingTimestamp = -1;
    float sprintTimeS = 0;
    std::optional<Clock::time_point> sprintTimestamp;
    gun::ShootSprintIntent shootSprintIntent;
    Mob const* sprintOwner = nullptr; // comparison only, including actor replacement/removal
    gun::HandSelection selection;
    gun::DrawCooldown draw;
    std::optional<int64_t> clockOffset; // server ms - client ms, set on the first trigger pull
    std::optional<int64_t> lastShot;    // client timestamp of the last accepted trigger pull
    int64_t previousShot = -1;
    int64_t initialWallBase = boltNowMs();
    int64_t heatTimestamp = -1;
    uint64_t selectionGeneration = 0;
    gun::InstalledAttachments installedAttachments{};
    int attachmentRevision=0;
    gun::unload::SlotStamp unloadStamp;
    uint64_t unloadGeneration = 0, unloadScope = 0;
    gun::unload::Ledger unloadLedger;
    gun::melee::Ledger meleeLedger; // connection lifetime; selection/life do not reset replay protection
    gun::melee::State melee;

    // Reload (LivingEntityReload / ShooterDataHolder.reloadTimestamp / reloadStateType).
    gun::ReloadStateType reloadState      = gun::ReloadStateType::NotReloading;
    int64_t              reloadStartedMs  = -1;
    int                  reloadSlot       = -1;
    pack::ResourceId     reloadGunId;
    bool                 isBolting = false;
    int64_t              boltTimestamp = -1;
    gun::ReloadState     reloadValue; // full tickReload result, including countdown
    gun::sync::Baseline  syncBaseline;
    std::optional<uint64_t> publishedRuntimeId;
    std::optional<int> observedDimension;
};

std::mutex                                     mutex;
std::unordered_map<int64_t, ShooterState>     states; // by ActorUniqueID
std::shared_ptr<pack::GunPackRegistry const>   logicPacks;
std::unique_ptr<lua::GunLogic>                 logic;
// Comparison-only SERVER actor identities. Separate lock: native callbacks may
// run from inside shooter code already holding mutex. Never dereference an owner.
std::mutex sprintMutex;
std::unordered_set<Mob const*> sprintBlockedOwners;
std::unordered_set<int64_t> sprintLifeResets;
bool sprintHooked=false;
// Event callbacks may run inside shooter actions. Queue only, without taking mutex.
std::mutex syncQueueMutex;
std::unordered_map<int64_t, char const*> pendingFullSync;
void queueFullSync(Player const& player, char const* reason) {
    std::lock_guard lock(syncQueueMutex);
    pendingFullSync[player.getOrCreateUniqueID().rawID] = reason;
}
void sprintPolicy(Player& player,bool blocked) {
    std::lock_guard lock(sprintMutex);
    if (blocked) sprintBlockedOwners.insert(static_cast<Mob*>(&player));
    else sprintBlockedOwners.erase(static_cast<Mob*>(&player));
}
LL_TYPE_INSTANCE_HOOK(ServerAimSprint,ll::memory::HookPriority::Normal,Mob,&Mob::$setSprinting,void,bool value) {
    if (value) {
        std::lock_guard lock(sprintMutex);
        if (sprintBlockedOwners.contains(this)) value=false;
    }
    origin(value); // reject native server re-entry, not just the later tick correction
}

std::array<ll::event::ListenerPtr, 6> listeners;

int64_t       keyOf(Player const& player) { return player.getOrCreateUniqueID().rawID; }
ShooterState& stateOf(Player const& player) { return states[keyOf(player)]; }

Player* senderOf(NetworkIdentifier const& netId, SubClientId subId) {
    auto handler = ll::service::getServerNetworkHandler();
    return handler ? handler->_getServerPlayer(netId, subId) : nullptr;
}

pack::GunEntry const* gunEntry(pack::ResourceId const& id) { return TaczMod::getInstance().gunPacks().gun(id); }

lua::GunLogic& gunLogic() {
    if (!logic) {
        logicPacks = TaczMod::getInstance().gunPacksSnapshot();
        logic = std::make_unique<lua::GunLogic>(*logicPacks, [](std::string const& msg) {
            logger().warn("{}", msg);
        }, gun::CycleTasks::Clock{}, [](std::string const& msg) { logger().info("{}", msg); });
    }
    return *logic;
}

Player* taskPlayer(int64_t key) {
    auto level = ll::service::getLevel();
    auto actor = level ? level->fetchEntity(ActorUniqueID{key}, false) : nullptr;
    return actor && actor->isPlayer() ? static_cast<Player*>(actor) : nullptr;
}

struct HeldContext {
    nbt::GunItemState item;
    std::shared_ptr<pack::GunPackRegistry const> packs;
    std::shared_ptr<CompoundTag> tag;
    gun::HoldIdentity identity;
    uintptr_t actor = 0;
    int dimension = 0;
    gun::unload::SlotStamp unloadStamp;
    uint64_t unloadScope = 0;
    std::shared_ptr<bool> unloadInvalid;
    gun::unload::ExecutionGuard unloadGuard;
};

bool sameHold(int64_t key, HeldContext const& context) {
    if (context.unloadGuard.failed || (context.unloadInvalid && *context.unloadInvalid)) return false;
    auto found = states.find(key);
    auto player = taskPlayer(key);
    if (!player || found == states.end()) return false;
    if (context.unloadScope && (!player->isAlive() || player->isDead() || player->isSpectator()
        || player->getEntityContext().tryGetComponent<PlayerChangeDimensionRequestComponent>())) {
        if (context.unloadInvalid) *context.unloadInvalid=true;
        return false;
    }
    if (context.unloadScope && (found->second.unloadScope != context.unloadScope
        || !invwatch::matches(*player, context.unloadStamp))) {
        if (context.unloadInvalid) *context.unloadInvalid = true;
        return false;
    }
    if (context.actor != reinterpret_cast<uintptr_t>(player)
        || context.dimension != static_cast<int>(player->getDimensionId())) return false;
    auto item = nbt::readGun(player->getSelectedItem());
    return item && item->attachments==context.item.attachments && item->attachmentRevision==context.item.attachmentRevision
        && context.identity == gun::HoldIdentity{found->second.selectionGeneration, player->getSelectedItemSlot(), item->gunId};
}

bool unloadCheck(int64_t key, HeldContext& context, gun::unload::Checkpoint checkpoint) {
    if (!context.unloadScope) return sameHold(key,context);
    bool valid=context.unloadGuard.check(checkpoint,[&] { return sameHold(key,context); });
    if (!valid && context.unloadInvalid) *context.unloadInvalid=true;
    return valid;
}

bool fireRound(int64_t key, std::shared_ptr<HeldContext> const& context,
    pack::GunData const& data, std::optional<pack::FireMode> mode, gun::RoundInaccuracy const& inaccuracy, bool consume);

// RpmModifier cache of the held gun: the pack rpm for its fire mode with the installed attachments applied.
std::optional<int> rpmOf(nbt::GunItemState const& item, pack::GunData const& data) {
    return pack::attachmentRpm(TaczMod::getInstance().gunPacks(), data, item.attachments, item.fireMode);
}

// Every retained closure owns its original item state and resolves the player by
// key. No player reference, state reference or selected-item NBT pointer escapes.
lua::ScriptApi scriptApi(Player& player, nbt::GunItemState const& item, pack::GunEntry const& entry, ShooterState const& s, std::shared_ptr<bool> unloadInvalid = {}) {
    lua::ScriptApi api;
    auto key = keyOf(player);
    auto context = std::make_shared<HeldContext>(HeldContext{item, TaczMod::getInstance().gunPacksSnapshot(), {}, {s.selectionGeneration, player.getSelectedItemSlot(), item.gunId}});
    context->actor = reinterpret_cast<uintptr_t>(&player);
    context->dimension = static_cast<int>(player.getDimensionId());
    if (unloadInvalid) {
        context->unloadStamp = s.unloadStamp;
        context->unloadScope = s.unloadScope;
        context->unloadInvalid = std::move(unloadInvalid);
    }
    if (auto tag = player.getSelectedItem().mUserData.get()) context->tag = tag->clone();
    api.gunId          = item.gunId;
    api.data           = &entry.data;
    api.ammo           = {item.ammo, item.barrel};
    api.heat           = item.heat.value_or(gun::HeatState{});
    api.heatStored     = item.heat.has_value();
    api.dummyAmmo      = item.dummyAmmo;
    api.maxAmmo        = nbt::maxAmmoCount(item,entry.data);
    api.magExtentLevel = nbt::magazineLevel(item,entry.data);
    api.fireMode       = item.fireMode;
    api.attachmentRpm  = rpmOf(item, entry.data);
    api.needCheckAmmo  = !player.isCreative();
    api.consumesAmmo   = !player.isCreative() || config::serverConfig().creativePlayerConsumeAmmo;
    api.reloadState    = s.reloadState;
    api.nowMs          = serverNowMs();
    api.reloadTimeMs   = s.reloadStartedMs < 0 ? 0 : api.nowMs - s.reloadStartedMs;
    api.shooterKey     = keyOf(player);
    api.aimingProgress = s.aimingProgress;
    api.chargeProgress = s.charge.firedProgress;
    api.isBolting     = s.isBolting;
    api.boltTimestamp = s.boltTimestamp;
    api.boltClock     = boltNowMs;
    api.readNbt = [context](auto const& path, auto const& key, int mode) { return nbt::readNbt(context->tag.get(), path, key, mode); };
    api.extractAmmo = [key, context, data = &entry.data](int n) {
        auto p = taskPlayer(key); if (!p || !unloadCheck(key, *context,gun::unload::Checkpoint::Script)) return 0;
        auto item = nbt::readGun(p->getSelectedItem()); if (!item) return 0;
        auto before = item->dummyAmmo;
        int taken = nbt::extractGunReserve(*p, *item, *data, n, !p->isCreative(),
            context->unloadScope ? std::function<bool()>{[key,context] { return unloadCheck(key,*context,gun::unload::Checkpoint::Script); }} : std::function<bool()>{});
        if (before != item->dummyAmmo && unloadCheck(key,*context,gun::unload::Checkpoint::Commit)) nbt::writeSelectedGun(*p, *item);
        context->item = *item;
        return taken;
    };
    api.unload = [key, context, data = &entry.data](lua::ScriptApi& a, int barrel, int amount) {
        auto p = taskPlayer(key); if (!p || !unloadCheck(key, *context,gun::unload::Checkpoint::Return)) return 0;
        bool valid = false;
        if (data->ammoId) {
            auto ammo = TaczMod::getInstance().gunPacks().ammo(*data->ammoId);
            valid = ammo && ammo->index.stackSize > 0;
        }
        int removed = gun::unloadAmmo(a.ammo, a.bolt(), barrel, amount, a.useInventoryAmmo(),
            !p->isCreative() && !data->reload.infinite && data->reload.type != pack::FeedType::Fuel,
            valid, a.dummyAmmo, [&](int count) {
                if (!unloadCheck(key, *context,gun::unload::Checkpoint::Return)) return 0;
                debug::invwatch::ModWriteScope modWrite{"unload-return",-1,&p->getInventory()};
                return nbt::giveAmmo(*p, *data->ammoId, count,[&] { return unloadCheck(key,*context,gun::unload::Checkpoint::Return); });
            }, context->item.maxDummyAmmo);
        // Only unload owns this mutation. Ordinary extractAmmo already commits
        // its reserve; a general commit of a stale read-only API view would undo it.
        if (removed) context->item.dummyAmmo = a.dummyAmmo;
        return removed;
    };
    api.inventoryHasAmmo = [key, context, data = &entry.data] {
        auto p = taskPlayer(key); if (!p || !sameHold(key, *context)) return false;
        auto item = nbt::readGun(p->getSelectedItem());
        return item && nbt::gunReserve(*p, *item, *data, !p->isCreative()) > 0;
    };
    api.alive = [key] { auto p = taskPlayer(key); return p && p->isAlive() && !p->isDead(); };
    api.sameHold = [key, context] { return unloadCheck(key, *context,gun::unload::Checkpoint::Script); };
    api.wallClock = boltNowMs;
    api.previousShot = [key] {
        auto found = states.find(key);
        if (found == states.end()) return int64_t{-1};
        auto const& state = found->second;
        return gun::addTime(state.previousShot, gun::shotWallBase(state.clockOffset, boltNowMs(), serverNowMs(), state.initialWallBase));
    };
    api.adjustShot = [key](int64_t alpha) {
        if (auto found = states.find(key); found != states.end())
            found->second.lastShot = gun::addTime(found->second.lastShot.value_or(-1), alpha);
    };
    api.refresh = [key, context](lua::ScriptApi& a) {
        if (context->unloadScope && !unloadCheck(key,*context,gun::unload::Checkpoint::Script)) throw std::runtime_error("unload scope invalidated before script API");
        auto p = taskPlayer(key);
        if (p && sameHold(key, *context)) {
            context->item = *nbt::readGun(p->getSelectedItem());
            auto tag = p->getSelectedItem().mUserData.get();
            context->tag = tag ? std::shared_ptr<CompoundTag>(tag->clone()) : nullptr;
        }
        a.ammo = {context->item.ammo, context->item.barrel};
        a.heat = context->item.heat.value_or(gun::HeatState{});
        a.heatStored = context->item.heat.has_value();
        a.dummyAmmo = context->item.dummyAmmo;
        a.fireMode = context->item.fireMode;
        a.attachmentRpm = rpmOf(context->item, *a.data);
        if (p) {
            a.needCheckAmmo = !p->isCreative();
            a.consumesAmmo  = !p->isCreative() || config::serverConfig().creativePlayerConsumeAmmo;
        }
        if (auto found = states.find(key); found != states.end()) {
            auto const& state = found->second;
            a.reloadState = state.reloadState;
            a.reloadTimeMs = state.reloadStartedMs < 0 ? 0 : serverNowMs() - state.reloadStartedMs;
            a.aimingProgress = state.aimingProgress;
            a.chargeProgress = state.charge.firedProgress;
            a.isBolting = state.isBolting;
            a.boltTimestamp = state.boltTimestamp;
        }
    };
    api.commit = [key, context](lua::ScriptApi const& a) {
        if (context->unloadScope && !unloadCheck(key,*context,gun::unload::Checkpoint::Commit)) throw std::runtime_error("unload scope invalidated before gun commit; partial native effects retained");
        bool changed = a.ammo != gun::GunAmmo{context->item.ammo, context->item.barrel};
        context->item.ammo = a.ammo.magazine;
        context->item.barrel = a.ammo.barrel;
        if (a.heat != context->item.heat.value_or(gun::HeatState{}) || (a.heatStored && !context->item.heat)) {
            changed = true;
            context->item.heat = a.heat;
        }
        if (changed && sameHold(key, *context)) if (auto p = taskPlayer(key)) {
            // The lower writer owns the exact-slot credential; no broad outer exemption.
            if (!nbt::writeSelectedGun(*p, context->item, context->unloadScope ? "unload-gun-commit" : "selected-commit"))
                if (context->unloadInvalid) *context->unloadInvalid = true;
        }
        if (auto found = states.find(key); found != states.end()) found->second.boltTimestamp = a.boltTimestamp;
    };
    api.prepareRound = [key, context](lua::ScriptApi& a, bool consume) -> std::function<bool()> {
        auto p = taskPlayer(key);
        if (!p) return {};
        // ModernKineticGunScriptAPI:128-151: select before creating the cycle,
        // retain its result through burst callbacks; a later shootOnce prepares again.
        bool const airborneHip = config::serverConfig().useHipFireInaccuracyWhileAirborne && !p->isOnGround();
        auto inaccuracy = gun::authInputInaccuracy(hitinput::snapshot(*p), *a.data, a.fireMode,
            airborneHip ? false : model::fullyAimed(a.aimingProgress),
            airborneHip ? false : p->isSneaking(),
            a.heat.amount,
            airborneHip ? false : gun::nativeCrawl(p->isCrawling(), p->isSwimming()),
            [&](auto type, float base) {
                return pack::attachmentInaccuracy(TaczMod::getInstance().gunPacks(), *a.data, context->item.attachments, type, base);
            });
        // HeldContext owns a refcounted GunPackRegistry snapshot, and onPackReload()
        // resets logic and bumps selectionGeneration so retired data stays valid.
        auto const* data = a.data;
        bool const effectiveConsume = consume && (!p->isCreative() || config::serverConfig().creativePlayerConsumeAmmo);
        return [key, context, data, mode = a.fireMode, inaccuracy, effectiveConsume] {
            return fireRound(key, context, *data, mode, inaccuracy, effectiveConsume);
        };
    };
    return api;
}

void stopReload(Player& player, ShooterState& s, char const* why);
void applyMovement(Player& player, std::optional<float> amount);
void applyWeight(Player& player, std::optional<float> weight);

void applySprintPolicy(Player& player, ShooterState& s) {
    bool valid = player.isAlive() && !player.isDead() && !player.isSpectator()
        && nbt::readGun(player.getSelectedItem()).has_value();
    if (!valid) s.shootSprintIntent.update(false);
    bool blocked = valid && gun::blocksSprint(s.shootSprintIntent.held, s.isAiming, s.reloadState);
    sprintPolicy(player, blocked);
    if (blocked) player.setSprinting(false);
}

void queueShootSprintReset(Player& player) {
    // Death can occur inside a shot while mutex is held. Consume at the next
    // tick/action observation, without re-entering shooter state from an event.
    std::lock_guard lock(sprintMutex);
    sprintLifeResets.insert(keyOf(player));
}

// Called from tick and every action, before using a previous gun's state. Slot is part of
// identity so switching between two stacks of the same GunId still starts a fresh draw.
void observeSelection(Player& player, ShooterState& s) {
    auto dimension = static_cast<int>(player.getDimensionId());
    // LL 26.51.9 has no typed player dimension-change event. Observation is also
    // used by actions, but publication always waits for the next shooter tick.
    if (s.observedDimension && *s.observedDimension != dimension) {
        bullet::resetTracer(player);
        // Retire delayed cycles, ongoing reload/bolt/aim, sprint/melee timers, and script tasks on dimension change.
        ++s.selectionGeneration;
        stopReload(player, s, "dimension");
        s.isBolting       = false;
        s.boltTimestamp   = -1;
        s.isAiming        = false;
        s.aimingProgress  = 0.0f;
        s.aimingTimestamp = serverNowMs();
        s.lastShot.reset();
        s.previousShot = -1;
        s.sprintTimeS  = 0.0f;
        s.sprintTimestamp.reset();
        s.shootSprintIntent = {};
        s.melee             = {};
        if (logic) {
            logic->cancelShots(keyOf(player));
            logic->clearTasks(keyOf(player));
            logic->clearScriptData(keyOf(player));
        }
        s.charge.clear();
        s.chargeActive = false;
        applyMovement(player, {});
        applyWeight(player, {});
        applySprintPolicy(player, s);
        // Scope bind discards old-dimension input, but preserves any fresh input
        // already captured in the new dimension before this observation.
        (void)hitinput::snapshot(player);
        queueFullSync(player, "dimension");
        s.heatTimestamp = boltNowMs();
    }
    s.observedDimension = dimension;
    auto item = nbt::readGun(player.getSelectedItem());
    gun::HandSelection next{item ? std::optional{item->gunId} : std::nullopt, player.getSelectedItemSlot()};
    auto installed=item ? item->attachments : gun::InstalledAttachments{};
    bool attachmentsChanged=installed!=s.installedAttachments || (item && item->attachmentRevision!=s.attachmentRevision);
    s.attachmentRevision=item ? item->attachmentRevision : 0;
    s.installedAttachments=std::move(installed);
    if (next==s.selection && attachmentsChanged) {
        ++s.selectionGeneration;
        if (logic) logic->clearTasks(keyOf(player));
        stopReload(player,s,"attachments changed");
        s.charge.clear(); s.chargeActive=false;
        s.isBolting=false; s.boltTimestamp=-1;
    }
    {
        std::lock_guard lock(sprintMutex);
        if (sprintLifeResets.erase(keyOf(player))) {
            bullet::resetTracer(player);
            ++s.selectionGeneration;
            s.charge.clear();
            s.chargeActive = false;
            s.shootSprintIntent = {};
            s.heatTimestamp = boltNowMs();
            if (logic) logic->clearTasks(keyOf(player));
        }
        if (s.sprintOwner != static_cast<Mob*>(&player)) {
            sprintBlockedOwners.erase(s.sprintOwner);
            s.sprintOwner = static_cast<Mob*>(&player);
        }
    }
    s.shootSprintIntent.observe({reinterpret_cast<uintptr_t>(&player), static_cast<int>(player.getDimensionId()),
        player.isAlive() && !player.isDead() && !player.isSpectator() && item.has_value()}, next != s.selection);
    invwatch::observeHold(player,s.selectionGeneration+(next!=s.selection));
    if (next == s.selection) return;
    bullet::resetTracer(player); // Java LivingEntityDrawGun.draw -> initialData
    ++s.selectionGeneration;
    s.charge.clear();
    s.chargeActive = false;
    gunLogic().clearScriptData(keyOf(player));
    gunLogic().cancelShots(keyOf(player));
    s.heatTimestamp = -1; // initialData, then LivingEntityDrawGun.draw wall time
    s.heatTimestamp = boltNowMs();
    stopReload(player, s, "weapon switched");
    s.isBolting = false; // ShooterDataHolder.initialData, not an extra death cancel
    s.boltTimestamp = -1;
    s.lastShot.reset();
    s.isAiming = false;
    s.aimingProgress = 0;
    s.aimingTimestamp = serverNowMs();
    // ShooterDataHolder.initialData also resets sprint recovery on selection.
    s.sprintTimeS = 0;
    s.sprintTimestamp.reset();
    auto entry = item ? gunEntry(item->gunId) : nullptr;
    s.draw.select(serverNowMs(), entry ? gun::animationMillis(entry->data.putAwayTime) : 0);
    s.selection = next;
    applySprintPolicy(player, s);
}

bool drawing(ShooterState const& s, pack::GunEntry const& entry) {
    return s.draw.remaining(serverNowMs(), gun::animationMillis(entry.data.drawTime)) > 0;
}
int64_t meleeNowMs() { return meleeClock.now(serverNowMs()); }

gun::melee::Scope meleeScope(Player& player,ShooterState const& s) {
    auto item=nbt::readGun(player.getSelectedItem());
    auto stamp=invwatch::stamp(player);
    return {meleeWorld,stamp.binding,s.selectionGeneration,static_cast<int>(player.getDimensionId()),
        player.getSelectedItemSlot(),item ? item->gunId.toString() : std::string{},stamp,gun::melee::packEpoch.load()};
}
void meleeTrace(Player& player,gun::melee::State& state,char const* event,char const* reason="none") {
    if (!gun::melee::diagnostic.load() || state.lines>=gun::melee::DiagnosticPrefixLines) return;
    ++state.lines;
    logger().info("[meleediag] {} reason={} sequence={} action={} tick={} player={} gun={} prep={}",
        event,reason,state.requestSequence,state.actionSequence,recoilPushTick,keyOf(player),state.scope.gunId,state.prep.remaining);
}
void handleMelee(Player& player,gun::melee::Request const& request) {
    using namespace gun::melee;
    auto const ownerKey=keyOf(player);
    std::unique_lock lock(mutex);
    auto& s=stateOf(player);
    observeSelection(player,s);
    auto scope=meleeScope(player,s);
    Reason reason=s.meleeLedger.consume(request,recoilPushTick);
    if (reason==Reason::Budget) return; // bounded replies/logs as well as execution
    auto item=nbt::readGun(player.getSelectedItem());
    auto entry=item ? gunEntry(item->gunId) : nullptr;
    if (reason==Reason::None && !enabled.load()) reason=Reason::Disabled;
    if (reason==Reason::None) reason=serverGate(player.isAlive() && !player.isDead(),player.isSpectator(),
        entry && scope.stamp && request.slot==scope.slot && request.gunId==scope.gunId
            && !player.getEntityContext().tryGetComponent<PlayerChangeDimensionRequestComponent>(),
        entry && drawing(s,*entry),s.isBolting);
    if (s.melee.action && s.melee.scope!=scope) { meleeTrace(player,s.melee,"cancel","identity"); s.melee.cancel(); }
    if (reason==Reason::None && meleeClock.paused) reason=Reason::Life;
    if (reason==Reason::None) reason=s.melee.gate(meleeNowMs(),recoilPushTick);
    if (meleeAcceptTick!=recoilPushTick) { meleeAcceptTick=recoilPushTick; meleeAccepts=0; }
    if (reason==Reason::None && meleeAccepts>=16) reason=Reason::Budget;
    auto action=entry && item ? pack::resolveGunMelee(TaczMod::getInstance().gunPacks(),entry->data,item->attachments) : std::nullopt;
    if (reason==Reason::None && !action) reason=Reason::NoSource;
    if (reason==Reason::None) {
        // Consume ledger first, release shooter lock across arbitrary listeners.
        auto key=ownerKey;
        events::GunMeleeEvent event{key,request.gunId,action->source,true};
        lock.unlock();
        ll::event::EventBus::getInstance().publish(event);
        lock.lock();
        auto found=states.find(key);
        auto* owner=taskPlayer(key);
        if (found==states.end() || owner!=&player) return;
        // No use of pre-callback state references until membership was rechecked.
        auto& refreshed=found->second;
        if (event.isCancelled()) reason=Reason::EventCancelled;
        else if (meleeScope(player,refreshed)!=scope || !player.isAlive() || player.isDead()) reason=Reason::Identity;
        else if (!enabled.load()) reason=Reason::Disabled;
        else if (meleeAccepts>=16) reason=Reason::Budget;
        else if (refreshed.melee.gate(meleeNowMs(),recoilPushTick)!=Reason::None) reason=refreshed.melee.gate(meleeNowMs(),recoilPushTick);
    }
    auto currentState=states.find(ownerKey);
    if (currentState==states.end()) return;
    auto& finalState=currentState->second;
    if (reason==Reason::None && finalState.meleeLedger.highest!=request.sequence) reason=Reason::Replay;
    if (reason==Reason::None) {
        auto currentItem=nbt::readGun(player.getSelectedItem());
        auto currentEntry=currentItem ? gunEntry(currentItem->gunId) : nullptr;
        reason=serverGate(player.isAlive() && !player.isDead(),player.isSpectator(),
            currentEntry && meleeScope(player,finalState)==scope
                && !player.getEntityContext().tryGetComponent<PlayerChangeDimensionRequestComponent>(),
            currentEntry && drawing(finalState,*currentEntry),finalState.isBolting);
    }
    if (!scope.life || !sequenceValid(request.sequence) || nextMeleeAction==UINT64_MAX) return;
    auto sequence=++nextMeleeAction;
    if (reason==Reason::None) {
        if (finalState.melee.begin(*action,scope,meleeNowMs(),recoilPushTick,request.sequence,sequence)) {
            ++meleeAccepts;
            meleeTrace(player,finalState.melee,"request"); meleeTrace(player,finalState.melee,"accept");
        } else reason=Reason::Budget;
    }
    if (reason!=Reason::None && diagnostic.load() && finalState.meleeLedger.requests<=32) {
        logger().info("[meleediag] request/refuse reason={} sequence={} tick={} player={} gun={}",
            reasonName(reason),request.sequence,recoilPushTick,keyOf(player),request.gunId);
    }
    Result result{scope.world,scope.life,scope.dimension,request.sequence,sequence,player.getRuntimeID().rawID,
        request.gunId,action ? action->source : Source::Default,reason==Reason::None,reason};
    if (valid(result)) net::MeleeActionPacket{result}.sendTo(player); // owner only, M4 tracking deferred
}

void tickMelee(Player& player,ShooterState& s,std::vector<melee::Strike>& strikes) {
    if (!s.melee.action) return;
    auto scope=meleeScope(player,s);
    if (!gun::melee::enabled.load() || !player.isAlive() || player.isDead() || player.isSpectator()
        || player.getEntityContext().tryGetComponent<PlayerChangeDimensionRequestComponent>() || scope!=s.melee.scope) {
        meleeTrace(player,s.melee,"cancel","life/identity/disabled"); s.melee.cancel(); return;
    }
    if (s.melee.prep.remaining<0) return;
    if (meleeClock.paused) return;
    meleeTrace(player,s.melee,"prep_tick");
    if (s.melee.tick(scope)) {
        strikes.push_back({keyOf(player),*s.melee.action,scope,s.melee.actionSequence,recoilPushTick,s.melee.lines});
        // Transfer all remaining diagnostic lines to this strike. Native callbacks
        // may cancel the old state; they must not spend the same budget twice.
        s.melee.lines=gun::melee::DiagnosticLines;
    }
}

void observeUnloadScope(Player& player, ShooterState& s) {
    auto stamp = invwatch::stamp(player);
    auto item = nbt::readGun(player.getSelectedItem());
    bool usable = stamp && item && gunEntry(item->gunId) && player.isAlive() && !player.isDead()
        && !player.isSpectator() && !player.getEntityContext().tryGetComponent<PlayerChangeDimensionRequestComponent>();
    if (usable && s.unloadStamp == stamp && s.unloadGeneration == s.selectionGeneration && s.unloadScope
        && s.unloadLedger.size()<gun::unload::Ledger::MaxRequests) return;
    s.unloadLedger.invalidate();
    s.unloadScope = 0;
    s.unloadStamp = {};
    if (!usable || nextUnloadScope == uint64_t{INT64_MAX}) return;
    s.unloadStamp = stamp;
    s.unloadGeneration = s.selectionGeneration;
    s.unloadScope = ++nextUnloadScope;
    s.unloadLedger.bind(s.unloadScope, stamp.slot, item->gunId.toString());
}

uint64_t effectiveAmmo(nbt::GunItemState const& item, pack::GunData const& data) {
    return uint64_t(std::max(0, item.ammo)) + int(gun::hasChamberedRound(data.bolt,item.barrel));
}

void handleUnload(Player& player, gun::unload::Request const& request) {
    using namespace gun::unload;
    std::lock_guard lock(mutex); // same serial boundary as all existing gun actions
    auto& s = stateOf(player);
    observeSelection(player, s);
    observeUnloadScope(player, s);
    Result refused{request.scope, request.sequence, Status::Cannot, request.gunId, {}};
    if (request.scope != s.unloadScope || !invwatch::matches(player, s.unloadStamp)) {
        net::UnloadResultPacket{refused}.sendTo(player);
        return;
    }
    auto result = s.unloadLedger.handle(request, [&] {
        Result out = refused;
        auto item = nbt::readGun(player.getSelectedItem());
        auto entry = item ? gunEntry(item->gunId) : nullptr;
        if (!item || !entry || request.slot != player.getSelectedItemSlot() || request.gunId != item->gunId.toString()) return out;
        ServerGate gate;
        gate.alive = player.isAlive() && !player.isDead(); gate.spectator = player.isSpectator();
        gate.mainHand = true; gate.index = true; gate.sameHold = invwatch::matches(player,s.unloadStamp);
        gate.reloading = gun::isReloading(s.reloadState); gate.bolting = s.isBolting;
        gate.aiming = s.isAiming; gate.aimingProgress = s.aimingProgress;
        gate.sprinting = player.isSprinting(); gate.sprintTime = s.sprintTimeS;
        gate.shootCooldown = gun::syncedShootCooldownMs(true,&entry->data,item->fireMode,serverNowMs(),s.clockOffset,s.lastShot,item->heat.value_or(gun::HeatState{}).amount,rpmOf(*item,entry->data));
        gate.drawCooldown = gun::syncedDrawCooldownMs(true,&entry->data,s.draw,serverNowMs());
        gate.meleeCooldown = s.melee.prep.remaining>=0 ? std::max<int64_t>(1,s.melee.cooldown(meleeNowMs())) : s.melee.cooldown(meleeNowMs());
        gate.charging = s.charge.charging; gate.readyGrant = s.charge.ready;
        gate.pendingCycle = gunLogic().pendingShots(keyOf(player));
        if (!serverIdle(gate)) return out;
        if (!gunLogic().canUnloadAmmo(entry->data)) { out.status = Status::Unsupported; return out; }
        auto before = effectiveAmmo(*item,entry->data);
        if (!before) { out.status = Status::NoAmmo; return out; }
        auto invalid = std::make_shared<bool>(false);
        auto api = scriptApi(player,*item,*entry,s,invalid);
        if (!api.sameHold()) return out; // immediately before script/default dispatch
        bool ok = false;
        try {
            ok = gunLogic().unloadAmmo(api);
            api.commitView(); // preserve already performed changes even when Lua failed
        } catch (...) {
            ok = false; // inspect only; never retry the script or commit after failure
        }
        auto current = nbt::readGun(player.getSelectedItem());
        bool matches = api.sameHold() && !*invalid;
        if (!ok || !matches || !current) out.status = Status::Error;
        else {
            auto after = effectiveAmmo(*current,entry->data);
            out.removed = before > after ? before - after : 0;
            out.status = out.removed ? Status::Success : Status::Cannot;
        }
        if (matches && current) {
            auto after = effectiveAmmo(*current,entry->data);
            out.removed = before > after ? before-after : 0;
        }
        if (out.status == Status::Success) {
            auto display = current->displayId ? current->displayId : entry->index.display;
            if (display) out.displayId = display->toString();
            else out.status = Status::Error;
        }
        if (out.status == Status::Error) logger().warn("[unload] failed scope={} sequence={} observedRemoved={} partial native effects are retained; no retry",request.scope,request.sequence,out.removed);
        return out;
    });
    net::UnloadResultPacket{result.value_or(refused)}.sendTo(player);
}

gun::recoilmotion::TickSelection recoilMotionTick(Player const& player) {
    auto const& entity = player.getEntityContext();
    PlayerInputTick native{entity};
    auto replay = entity.tryGetComponent<ReplayStateComponent>();
    return gun::recoilmotion::selectTick(native.mValue,
        replay ? std::optional<uint64_t>{replay->mCurrentTick} : std::nullopt);
}

bool recoilOwnerReady(Player& player) {
    // Only server-side players reach applyRecoilPush (Level::fetchEntity).
    // Read existing typed state; no new LL accessor or native hook is needed.
    return !player.isClientSide() && !player.mRemoved
        && !static_cast<ServerPlayer&>(player).mIsPendingDisconnect;
}

bool recoilSameDimension(Player& player, int dimension) {
    return static_cast<int>(player.getDimensionId()) == dimension
        && !player.getEntityContext().tryGetComponent<PlayerChangeDimensionRequestComponent>();
}

void applyRecoilPush(
    Player&                          player,
    pack::GunData const&             data,
    gun::InstalledAttachments const& installed,
    gun::RoundAim const&             aim
) {
    auto const& packs      = TaczMod::getInstance().gunPacks();
    auto const  recoilPush = pack::attachmentRecoilPush(packs, data, installed);
    if (!recoilPush) return;
    int const bulletAmount = pack::attachmentBulletAmount(packs, data, installed);
    auto before = player.getPosDelta();
    bool passenger = player.getVehicle() != nullptr;
    auto push = gun::recoilPushMotion(recoilPush,
        {player.isPlayer(), passenger, player.isOnGround(), player.isSneaking(), player.isCrawling(), player.isSwimming()},
        bulletAmount, aim.direction, {before.x, before.y, before.z});
    if (!push) return;
    auto const& after = push->velocity;
    auto dimension = static_cast<int>(player.getDimensionId());
    bool explicitEnabled = gun::recoilmotion::enabled.load(std::memory_order_relaxed);
    player.lerpMotion(Vec3{static_cast<float>(after.x), static_cast<float>(after.y), static_cast<float>(after.z)});
    if (!explicitEnabled) {
        player.sendMotionPacketIfNeeded(); // exact 0.4.48 A/B path
    } else if (gun::recoilmotion::notification(push->strength, player.isPlayer(), passenger,
        player.isAlive(), player.isDead(), recoilOwnerReady(player), recoilSameDimension(player, dimension), explicitEnabled)
        == gun::recoilmotion::Notification::Explicit) {
        auto packet = MinecraftPackets::createPacket(MinecraftPacketIds::SetActorMotion);
        if (!packet || packet->getId() != MinecraftPacketIds::SetActorMotion) {
            logger().error("[recoil-motion-packet] factory failed player={}", keyOf(player));
        } else {
            auto packetTick = recoilMotionTick(player);
            auto& motion = static_cast<SetActorMotionPacket&>(*packet);
            motion.mRuntimeId = player.getRuntimeID();
            motion.mMotion = Vec3{static_cast<float>(after.x), static_cast<float>(after.y), static_cast<float>(after.z)};
            motion.mTick->mValue = packetTick.value;
            auto readback = player.getPosDelta(); // immediately before sending, even with diagnostics off
            if (!gun::recoilmotion::readbackMatches(after, {readback.x, readback.y, readback.z}))
                logger().warn("[recoil-motion-packet] readback mismatch player={} requested=({},{},{}) readback=({},{},{})",
                    keyOf(player), after.x, after.y, after.z, readback.x, readback.y, readback.z);
            if (player.isAlive() && !player.isDead() && recoilOwnerReady(player) && recoilSameDimension(player, dimension)) {
                player.sendNetworkPacket(*packet); // owner only
            }
        }
    }
}

// One round of the trigger pull: ammo, then the bullets. False ends the pull (TACZ's cycle
// task returns false when the shooter died, switched weapon or ran dry).
bool fireRound(int64_t key, std::shared_ptr<HeldContext> const& context,
    pack::GunData const& data, std::optional<pack::FireMode> mode, gun::RoundInaccuracy const& inaccuracy, bool consume) {
    auto p = taskPlayer(key);
    if (!p || !p->isAlive() || p->isDead() || !sameHold(key, *context)) return false;
    auto& player = *p;
    auto item = nbt::readGun(player.getSelectedItem());
    if (!item || !gunEntry(item->gunId)) return false;

    gun::GunAmmo ammo{item->ammo, item->barrel};
    auto ammoBefore = ammo;
    auto dummyBefore = item->dummyAmmo;
    if (consume) {
        bool reduced = data.reload.type == pack::FeedType::Inventory
            ? gun::reduceInventoryAmmoOnce(*data.bolt, ammo, nbt::gunReserve(player, *item, data, !player.isCreative()) > 0,
                [&](int n) { return nbt::extractGunReserve(player, *item, data, n, !player.isCreative()); })
            : gun::reduceAmmoOnce(*data.bolt, ammo);
        if (!reduced) return false;
    }
    item->ammo   = ammo.magazine;
    item->barrel = ammo.barrel;
    if (consume && (ammo != ammoBefore || dummyBefore != item->dummyAmmo))
        nbt::writeSelectedGun(player, *item);
    context->item = *item;
    if (data.heat) {
        auto found = states.find(key);
        if (found == states.end()) return false;
        auto api = scriptApi(player, *item, *gunEntry(item->gunId), found->second);
        bool heated = gunLogic().handleShootHeat(api); // after successful ammo reduction, once per cycle, not per pellet
        api.commitView();
        if (!heated) return false; // Java exception skips projectile emission; pre-error writes persist
        if (!sameHold(key, *context)) return false;
        auto refreshed = nbt::readGun(player.getSelectedItem());
        if (!refreshed) return false;
        context->item = *refreshed;
    }
    auto round = bullet::roundAim(player); // exactly one unspread aim/input snapshot per cycle
    applyRecoilPush(player, data, context->item.attachments, round.aim);
    // Synchronous same-VM calls; only numeric offsets cross into BulletSystem.
    // Capture cycle rotation once above and retain preparation-time inaccuracy.
    gun::CycleSpread spread;
    auto entry = gunEntry(item->gunId);
    if (!entry) return false;
    if (data.script) {
        auto found = states.find(key);
        if (found == states.end()) return false;
        auto api = scriptApi(player, context->item, *entry, found->second);
        gun::SpreadBudget budget;
        int pellets = pack::attachmentBulletAmount(TaczMod::getInstance().gunPacks(), data, context->item.attachments);
        for (int i = 0; i < pellets; ++i) {
            auto result = gunLogic().calcSpread(api, i, inaccuracy.value, budget);
            if (result.status == gun::SpreadStatus::Error) { spread.failed = true; break; }
            spread.offsets.push_back(result.status == gun::SpreadStatus::Override ? std::optional{result.offset} : std::nullopt);
        }
        api.commitView();
        if (!player.isAlive() || player.isDead() || !sameHold(key, *context)) return false;
    }
    bullet::fire(player, item->gunId, data, mode, inaccuracy, round, data.script ? &spread : nullptr);
    if (!spread.failed) {
        auto const& packs = TaczMod::getInstance().gunPacks();
        auto const& serverCfg = config::serverConfig();
        bool const silenced = pack::attachmentUseSilenceSound(packs, data, context->item.attachments);
        int const soundDist = pack::attachmentBroadcastSoundDistance(
            packs, data, context->item.attachments, serverCfg.defaultGunFireSoundDistance);
        if (soundDist > 0 && !player.isSilent()) {
            auto const pos = player.getHeadPos();
            auto const dim = player.getDimensionId();
            double const maxSq = static_cast<double>(soundDist) * static_cast<double>(soundDist);
            auto const displayId = context->item.displayId
                ? *context->item.displayId
                : entry->index.display.value_or(pack::ResourceId{"tacz", "default"});
            thread_local std::mt19937 soundRng{std::random_device{}()};
            float const pitch = 0.9f + std::uniform_real_distribution<float>(0.0f, 0.125f)(soundRng);
            char const* const soundName = gun::shootSoundKey(silenced, true);
            std::string const gunIdStr = item->gunId.toString();
            std::string const displayIdStr = displayId.toString();
            uint64_t const shooterRid = player.getRuntimeID().rawID;
            player.getLevel().forEachPlayer([&](Player& other) {
                if (&other == &player || other.getDimensionId() != dim) return true;
                auto const op = other.getPosition();
                double const dx = op.x - pos.x;
                double const dy = op.y - pos.y;
                double const dz = op.z - pos.z;
                if (dx * dx + dy * dy + dz * dz < maxSq) {
                    net::ServerSoundPacket{
                        shooterRid, gunIdStr, displayIdStr, soundName, 0.8f, pitch, soundDist, pos.x, pos.y, pos.z
                    }.sendTo(other);
                }
                return true;
            });
            if (serverCfg.enableGunSoundAnger && !silenced && !player.isCreative() && !player.isSpectator()) {
                float const fireMult = std::max(0.0f, data.fireSound.fireMultiplier);
                int const   neutralR = std::clamp(
                    gun::roundToInt(static_cast<double>(serverCfg.defaultGunSoundNeutralMobAngerDistance) * fireMult),
                    0,
                    64
                );
                int const   hostileR = std::clamp(
                    gun::roundToInt(static_cast<double>(serverCfg.defaultGunSoundHostileMobAngerDistance) * fireMult),
                    0,
                    64
                );
                float const r = static_cast<float>(std::max(neutralR, hostileR));
                if (r > 0.0f) {
                    AABB const angerBox{
                        Vec3{pos.x - r, pos.y - r, pos.z - r},
                        Vec3{pos.x + r, pos.y + r, pos.z + r},
                    };
                    double const neutralMaxSq = static_cast<double>(neutralR) * static_cast<double>(neutralR);
                    double const hostileMaxSq = static_cast<double>(hostileR) * static_cast<double>(hostileR);
                    auto isNeutralMob = [](Actor const& actor) {
                        if (actor.isTame() || actor.getOwnerId() != ActorUniqueID::INVALID_ID()) return false;
                        std::string const& t = actor.getTypeName();
                        return t == "minecraft:wolf" || t == "minecraft:iron_golem" || t == "minecraft:bee"
                            || t == "minecraft:polar_bear" || t == "minecraft:panda" || t == "minecraft:llama"
                            || t == "minecraft:trader_llama" || t == "minecraft:piglin" || t == "minecraft:zombie_pigman"
                            || t == "minecraft:enderman" || t == "minecraft:spider" || t == "minecraft:cave_spider"
                            || t == "minecraft:dolphin" || t == "minecraft:goat";
                    };
                    auto isPlayerCreatedIronGolem = [](Actor const& actor) {
                        if (actor.getTypeName() != "minecraft:iron_golem") return false;
                        CompoundTag tag;
                        if (!actor.save(tag) || !tag.contains("definitions", Tag::List)) return false;
                        auto const& list          = tag["definitions"].get<ListTag>();
                        bool        playerCreated = false;
                        for (auto const& elem : list) {
                            if (!elem || elem->getId() != Tag::String) continue;
                            std::string const& def = static_cast<StringTag const&>(*elem);
                            if (def == "+minecraft:player_created") {
                                playerCreated = true;
                            } else if (def == "-minecraft:player_created" || def == "+minecraft:village_created") {
                                playerCreated = false;
                            }
                        }
                        return playerCreated;
                    };
                    int angered = 0;
                    for (Actor* candidate : player.getDimensionBlockSource().fetchEntities(&player, angerBox, false, false)) {
                        if (!candidate || candidate->mRemoved || candidate->isDead() || !candidate->isAlive()) continue;
                        if (!candidate->hasCategory(ActorCategory::Mob)) continue;
                        if (candidate->hasCategory(ActorCategory::NonTargetable)) continue;
                        if (candidate->mTargetId.get() != ActorUniqueID::INVALID_ID()) continue;
                        if (!candidate->canAttack(player) || static_cast<Mob*>(candidate)->isAlliedTo(&player)) continue;
                        if (isPlayerCreatedIronGolem(*candidate)) continue;
                        bool const neutral = isNeutralMob(*candidate);
                        bool const hostile = !neutral && candidate->hasCategory(ActorCategory::Monster);
                        if (!neutral && !hostile) continue;
                        double const limitSq = neutral ? neutralMaxSq : hostileMaxSq;
                        if (limitSq <= 0.0) continue;
                        auto const   mp = candidate->getPosition();
                        double const dx = mp.x - pos.x;
                        double const dy = mp.y - pos.y;
                        double const dz = mp.z - pos.z;
                        if (dx * dx + dy * dy + dz * dz <= limitSq) {
                            if (neutral) candidate->setLastHurtByPlayer(&player);
                            static_cast<Mob*>(candidate)->setTarget(&player);
                            if (++angered >= 64) break;
                        }
                    }
                }
            }
        }
    }
    return !spread.failed;
}

// LivingEntityShoot.shoot. Returns a reason when the trigger pull is refused.
char const* handleShoot(Player& player, int64_t timestamp, int64_t chargeSequence) {
    auto item = nbt::readGun(player.getSelectedItem());
    if (!item) return "NOT_GUN";
    auto const* entry = gunEntry(item->gunId);
    if (!entry) return "ID_NOT_EXIST";
    auto const& data = entry->data;

    std::lock_guard lock(mutex);
    auto&           s = stateOf(player);
    observeSelection(player, s);
    if (!player.isAlive() || player.isDead() || player.isSpectator()) return "NOT_ALIVE";
    auto chargeData = data.chargeDataFor(item->fireMode);
    if (chargeData && !s.charge.accepts(chargeSequence)) return "NOT_CHARGED";
    if (drawing(s, *entry)) return "IS_DRAWING";
    if (gunLogic().pendingShots(keyOf(player))) return "COOL_DOWN";
    if (shootCooldownCheckEnabled.load(std::memory_order_relaxed)
        && gun::serverCooldownMs(data, item->fireMode, timestamp, s.lastShot, item->heat.value_or(gun::HeatState{}).amount, rpmOf(*item, data)) > 0) return "COOL_DOWN";

    // TACZ SERVER_SHOOT_NETWORK_V: the client clock must stay within -300 / +300 ms + 2 ticks of
    // the server's. A jump re-syncs the offset and drops this pull.
    int64_t now = serverNowMs();
    if (!s.clockOffset) s.clockOffset = now - timestamp;
    int64_t alpha = now - *s.clockOffset - timestamp;
    if (shootNetworkCheckEnabled.load(std::memory_order_relaxed) && (alpha < -300 || alpha > 300 + 100)) {
        s.clockOffset = now - timestamp;
        return "NETWORK_FAIL";
    }
    if (gun::isReloading(s.reloadState)) return "IS_RELOADING";
    if (gun::boltBlocksAction(s.isBolting)) return "IS_BOLTING";
    if (gun::sprintBlocksShot(s.sprintTimeS)) return "IS_SPRINTING";

    bool const creativeConsume = config::serverConfig().creativePlayerConsumeAmmo;
    bool const shouldConsumeAmmo = !player.isCreative() || creativeConsume;
    gun::GunAmmo ammo{item->ammo, item->barrel};
    if (data.heat && item->heat && item->heat->locked && gun::availableRounds(*data.bolt, ammo) > 0) return "OVERHEATED";
    if (shouldConsumeAmmo) {
        auto dummyBefore = item->dummyAmmo;
        auto check = data.reload.type == pack::FeedType::Inventory
            ? gun::prepareInventoryShot(*data.bolt, ammo, nbt::gunReserve(player, *item, data, !player.isCreative()) > 0,
                [&](int n) { return nbt::extractGunReserve(player, *item, data, n, !player.isCreative()); })
            : gun::prepareShot(*data.bolt, ammo);
        switch (check) {
        case gun::ShotCheck::NoAmmo:
            return "NO_AMMO";
        case gun::ShotCheck::NeedBolt:
            return "NEED_BOLT";
        case gun::ShotCheck::Ok:
            break;
        }
        if (ammo.magazine != item->ammo || ammo.barrel != item->barrel || dummyBefore != item->dummyAmmo) {
            item->ammo   = ammo.magazine;
            item->barrel = ammo.barrel;
            nbt::writeSelectedGun(player, *item);
        }
    }

    s.previousShot = s.lastShot.value_or(-1);
    s.heatTimestamp = boltNowMs();
    s.lastShot = timestamp;
    if (chargeData) s.charge.fired(*chargeData);
    else s.charge.firedProgress = 0;
    auto api = scriptApi(player, *item, *entry, s);
    gunLogic().shoot(api, timestamp, recoilPushTick);
    api.commitView();
    // Bounded trigger observation, not a client rotation override.
    if (s.recoilLookSamples++ < 8) {
        auto const& rotation = player.getRotation();
        logger().info("[recoil-server-look] {} triggerTs={} rotation=({:.6f},{:.6f}) aim={:.3f} rotationSource=server-player (observe; compare client traces, no forced server recoil)",
            player.getRealName(), timestamp, rotation.x, rotation.z, s.aimingProgress);
    }
    return nullptr;
}

// AbstractGunItem.canReload: not full, and (outside creative) ammo in the inventory.
bool canReload(Player& player, nbt::GunItemState const& item, pack::GunEntry const& entry) {
    auto const& data = entry.data;
    if (item.ammo >= nbt::maxAmmoCount(item,data)) return false;
    if (data.reload.type == pack::FeedType::Inventory) return false;
    if (player.isCreative() || data.reload.infinite) return true;
    return nbt::gunReserve(player, item, data, true) > 0;
}

// LivingEntityReload.reload. Returns a reason when the request is refused.
char const* handleReload(Player& player) {
    auto item = nbt::readGun(player.getSelectedItem());
    if (!item) return "NOT_GUN";
    auto const* entry = gunEntry(item->gunId);
    if (!entry) return "ID_NOT_EXIST";
    auto const& data = entry->data;
    if (data.reload.type == pack::FeedType::Inventory) return "INVENTORY_FED";

    std::lock_guard lock(mutex);
    auto&           s = stateOf(player);
    observeSelection(player, s);
    if (drawing(s, *entry)) return "IS_DRAWING";
    if (gun::isReloading(s.reloadState)) return "ALREADY_RELOADING";
    // LivingEntityReload uses the same getter as synced publication, not receipt
    // time. Pending burst rounds remain an explicitly retained port restriction.
    if (gun::syncedShootCooldownMs(true, &data, item->fireMode, serverNowMs(), s.clockOffset, s.lastShot, item->heat.value_or(gun::HeatState{}).amount, rpmOf(*item, data)) != 0) {
        return "COOL_DOWN";
    }
    if (gunLogic().pendingShots(keyOf(player))) return "COOL_DOWN";
    if (gun::boltBlocksAction(s.isBolting)) return "IS_BOLTING";
    if (!canReload(player, *item, *entry)) return "CANNOT_RELOAD";

    gun::GunAmmo ammo{item->ammo, item->barrel};
    bool         empty = gun::availableRounds(*data.bolt, ammo) <= 0;
    s.reloadState      = empty ? gun::ReloadStateType::EmptyFeeding : gun::ReloadStateType::TacticalFeeding;
    s.reloadStartedMs  = serverNowMs();
    s.reloadSlot       = player.getSelectedItemSlot();
    s.reloadGunId      = item->gunId;
    s.reloadValue      = {s.reloadState, 0};

    auto api = scriptApi(player, *item, *entry, s);
    auto started = gunLogic().startReload(api);
    // Item-method mutations and cache writes commit during dispatch, even on
    // errors. Copy the adjusted timestamp back on every outcome as before.
    s.boltTimestamp = api.boltTimestamp;
    if (started == lua::ReloadStartResult::Refused) {
        s.reloadState     = gun::ReloadStateType::NotReloading;
        s.reloadStartedMs = -1;
        s.reloadValue     = {};
        return "SCRIPT_REFUSED";
    }
    s.charge.clear(); // LocalPlayerReload clears charge only after reload actually starts
    if (data.forceAimExitOnReload) s.isAiming = false;
    // Error is not success, but Java's exception skips the reset above: keep
    // the initialized state/timestamp so tick_reload can run on following ticks.
    logger().info(
        "[reload] {} {} reload of {} ({}{} rounds)",
        player.getRealName(),
        empty ? "empty" : "tactical",
        item->gunId.toString(),
        item->ammo,
        gun::hasChamberedRound(data.bolt,item->barrel) ? "+1" : ""
    );
    return nullptr;
}

// ShooterDataHolder.initialData for the reload part, after a weapon switch or cancel.
void stopReload(Player& player, ShooterState& s, char const* why) {
    if (!gun::isReloading(s.reloadState)) return;
    s.reloadState     = gun::ReloadStateType::NotReloading;
    s.reloadStartedMs = -1;
    s.reloadValue     = {};
    logger().info("[reload] {} reload stopped: {}", player.getRealName(), why);
}

// LivingEntityReload.cancelReload -> ModernKineticGunItem.interruptReload. Scripts decide what
// interrupting means (shell-by-shell guns stop after the current shell); TACZ's default does
// nothing, so a magazine reload keeps running.
void handleCancelReload(Player& player) {
    auto item = nbt::readGun(player.getSelectedItem());
    if (!item) return;
    auto const* entry = gunEntry(item->gunId);
    if (!entry) return;
    std::lock_guard lock(mutex);
    auto&           s = stateOf(player);
    observeSelection(player, s);
    if (!gun::isReloading(s.reloadState)) return;
    auto api = scriptApi(player, *item, *entry, s);
    gunLogic().interruptReload(api);
    s.boltTimestamp = api.boltTimestamp;
}

// LivingEntityReload.tickReloadState, once per server tick.
void tickReload(Player& player, ShooterState& s) {
    if (!gun::isReloading(s.reloadState)) { s.reloadValue = {}; return; }
    auto item = nbt::readGun(player.getSelectedItem());
    // Switching away from the gun resets the shooter (LivingEntityDrawGun -> initialData).
    if (!item || item->gunId != s.reloadGunId || player.getSelectedItemSlot() != s.reloadSlot) {
        stopReload(player, s, "weapon switched");
        return;
    }
    auto const* entry = gunEntry(item->gunId);
    if (!entry) {
        stopReload(player, s, "gun data gone");
        return;
    }
    auto api  = scriptApi(player, *item, *entry, s);
    auto next = gunLogic().tickReload(api);
    s.boltTimestamp = api.boltTimestamp;
    if (api.ammo != gun::GunAmmo{item->ammo, item->barrel}) {
        item->ammo   = api.ammo.magazine;
        item->barrel = api.ammo.barrel;
        api.commitView(); // writes ammo and heat; the virtual reserve was already written by the API
        logger().info("[reload] {} loaded: {}{} rounds", player.getRealName(), item->ammo, gun::hasChamberedRound(entry->data.bolt, item->barrel) ? "+1" : "");
    }
    // LivingEntityMixin.java:223,237 publishes tickReloadState's WHOLE result.
    s.reloadValue = gun::isReloading(next.type) ? next : gun::ReloadState{};
    s.reloadState = next.type;
    if (!gun::isReloading(next.type)) {
        s.reloadStartedMs = -1;
        logger().info("[reload] {} reload finished", player.getRealName());
    }
}

// Both hook paths commit mutations even when a hook returns false or errors.
void commitBoltAmmo(Player& player, nbt::GunItemState& item, lua::ScriptApi const& api) {
    if (api.ammo == gun::GunAmmo{item.ammo, item.barrel}) return;
    bool chambered = !item.barrel && api.ammo.barrel;
    item.ammo = api.ammo.magazine;
    item.barrel = api.ammo.barrel;
    api.commitView(); // same balanced path as tickReload; keeps heat and virtual reserve
    if (chambered) logger().info("[bolt] {} chambered", player.getRealName());
}

// LivingEntityBolt.java:27-78. Empty request; all state comes from server item/data.
char const* handleBolt(Player& player) {
    auto item = nbt::readGun(player.getSelectedItem());
    if (!item) return "NOT_GUN";
    auto entry = gunEntry(item->gunId);
    if (!entry) return "ID_NOT_EXIST";
    std::lock_guard lock(mutex);
    auto& s = stateOf(player);
    observeSelection(player, s);
    auto api = scriptApi(player, *item, *entry, s);
    gun::BoltCheck check;
    check.shootCooldown = gun::syncedShootCooldownMs(true, &entry->data, item->fireMode, serverNowMs(), s.clockOffset, s.lastShot, item->heat.value_or(gun::HeatState{}).amount, rpmOf(*item, entry->data));
    check.drawCooldown = gun::syncedDrawCooldownMs(true, &entry->data, s.draw, serverNowMs());
    check.reload = s.reloadState;
    check.serverBolting = s.isBolting;
    check.type = entry->data.bolt;
    check.ammo = api.ammo;
    check.inventoryFed = api.useInventoryAmmo();
    check.inventoryHasAmmo = api.inventoryHasAmmo && api.inventoryHasAmmo();
    check.needCheckAmmo = api.needCheckAmmo;
    if (auto reason = gun::serverBoltRefusal(check)) return reason;
    s.boltTimestamp = boltNowMs();
    api.boltTimestamp = s.boltTimestamp; // start_bolt sees the timestamp, but isBolting is still false
    s.isBolting = gunLogic().startBolt(api);
    s.boltTimestamp = api.boltTimestamp;
    commitBoltAmmo(player, *item, api); // start mutations persist regardless of its result
    if (!s.isBolting) {
        logger().info("[bolt] {} start_bolt returned false", player.getRealName());
        return nullptr;
    }
    if (entry->data.forceAimExitOnBolt) s.isAiming = false;
    logger().info("[bolt] {} started {}", player.getRealName(), item->gunId.toString());
    return nullptr;
}

void tickBolt(Player& player, ShooterState& s) {
    if (!s.isBolting) return;
    auto item = nbt::readGun(player.getSelectedItem());
    auto entry = item ? gunEntry(item->gunId) : nullptr;
    if (!entry) s.isBolting = false;
    else {
        auto api = scriptApi(player, *item, *entry, s);
        s.isBolting = gunLogic().tickBolt(api);
        s.boltTimestamp = api.boltTimestamp;
        commitBoltAmmo(player, *item, api);
    }
    if (!s.isBolting) logger().info("[bolt] {} finished", player.getRealName());
}

void tickHeat(Player& player, ShooterState& s) {
    auto item = nbt::readGun(player.getSelectedItem());
    auto entry = item ? gunEntry(item->gunId) : nullptr;
    if (!entry || (!entry->data.script && !entry->data.heat)) return;
    auto api = scriptApi(player, *item, *entry, s);
    gunLogic().tickHeat(api, s.heatTimestamp);
    api.commitView();
}

void tickInventoryHeat(Player& player) {
    // Only the live server player's own inventory; no active container/cursor,
    // dropped item, offline catch-up, or state retained outside item NBT.
    if (player.isClientSide() || !player.isAlive() || player.isDead()) return;
    auto cool = [&](ItemStack const& stack) -> std::optional<gun::HeatState> {
        auto item = nbt::readGun(stack);
        auto entry = item ? gunEntry(item->gunId) : nullptr;
        if (!entry || !entry->data.heat) return {};
        auto heat = item->heat.value_or(gun::HeatState{});
        if (!gun::coolInventoryHeat(*entry->data.heat, heat, false)) return {};
        return heat;
    };
    auto& inventory = player.getInventory();
    gun::forEachInventoryCoolingSlot(inventory.getContainerSize(), player.getSelectedItemSlot(), [&](int slot) {
        if (auto heat = cool(inventory.getItem(slot))) nbt::writeInventoryGunHeat(player, slot, *heat);
    });
    // SDK component + virtual calls: no new LL imports, RVA or native symbol.
    auto equipment = player.getEntityContext().tryGetComponent<ActorEquipmentComponent>();
    if (equipment && equipment->mHand && equipment->mHand->getContainerSize() > 1) {
        auto const& offhand = equipment->mHand->getItem(1); // HandSlot::Offhand
        if (auto heat = cool(offhand)) {
            ItemStack item(offhand);
            nbt::writeGunHeat(item, *heat);
            debug::invwatch::ModWriteScope modWrite{"offhand-heat",1};
            player.setOffhandSlot(item); // native ServerPlayer virtual setter owns offhand sync
        }
    }
}

void tickCharge(Player& player, ShooterState& s) {
    auto item = nbt::readGun(player.getSelectedItem());
    auto entry = item ? gunEntry(item->gunId) : nullptr;
    if (!s.chargeActive || !entry || !player.isAlive() || player.isDead() || player.isSpectator()) {
        s.charge.clear();
        s.chargeActive = false;
        return;
    }
    auto const& data = entry->data;
    auto charge = data.chargeDataFor(item->fireMode);
    bool canCharge = !drawing(s, *entry) && !gun::isReloading(s.reloadState) && !s.isBolting
        && gun::availableRounds(*data.bolt, {item->ammo, item->barrel}) > 0
        && !(*data.bolt == pack::Bolt::ManualAction && !item->barrel)
        && !(data.heat && item->heat && item->heat->locked);
    auto cooldown = gun::syncedShootCooldownMs(true, &data, item->fireMode, serverNowMs(), s.clockOffset, s.lastShot,
        item->heat.value_or(gun::HeatState{}).amount, rpmOf(*item, data));
    s.charge.tick(charge, canCharge, cooldown == 0 && !gunLogic().pendingShots(keyOf(player)),
        gun::firesContinuously(data, item->fireMode));
}

// All native value arguments here are fully defined SDK types, never an opaque container.
static_assert(sizeof(AttributeModificationContext) == 8);
static_assert(sizeof(MutableAttributeWithContext) == 16);
static_assert(sizeof(mce::UUID) == 16);
static_assert(std::is_same_v<decltype(&Actor::getMutableAttribute), MutableAttributeWithContext (Actor::*)(Attribute const&)>);
static_assert(std::is_same_v<decltype(&Mob::$setSprinting), void (Mob::*)(bool)>);
using AddModifier = void (AttributeInstance::*)(std::shared_ptr<AttributeModifier>, AttributeModificationContext);
static_assert(std::is_same_v<decltype(static_cast<AddModifier>(&AttributeInstance::addModifier)), AddModifier>);

mce::UUID const& speedModifierId() {
    static auto id = mce::UUID::fromString("4d5696ae-a7c5-c59c-80e9-2a2dc8373c46");
    return id; // TACZ EXTRA_SPEED_MODIFIER_UUID; transient, not a base-value overwrite
}
mce::UUID const& weightModifierId() {
    static auto id = mce::UUID::fromString("2cb6f5ad-c6d2-9d29-4e84-0856acd47cdb");
    return id; // TACZ WEIGHT_SPEED_MODIFIER_UUID
}
void setSpeedModifier(Player& player, mce::UUID const& id, char const* name, std::optional<float> amount, AttributeModifierOperation operation) {
    auto attribute = player.getMutableAttribute(SharedAttributes::MOVEMENT_SPEED());
    auto* instance = attribute.mInstance->mPtr;
    if (!instance || !attribute.mContext->mAttributeMap) return;
    auto const& modifiers = instance->mModifierList.get();
    auto existing = std::find_if(modifiers.begin(), modifiers.end(), [&](auto const& m) { return m.mId.get() == id; });
    if (!amount || *amount == 0) {
        if (existing != modifiers.end()) instance->removeModifier(id, attribute.mContext.get());
        return;
    }
    if (existing != modifiers.end() && existing->mAmount == *amount) return;
    if (existing != modifiers.end()) instance->removeModifier(id, attribute.mContext.get());
    auto modifier = std::make_shared<AttributeModifier>(id, name, *amount, operation, AttributeOperands::OperandCurrent, false);
    instance->addModifier(std::move(modifier), attribute.mContext.get());
}
void applyMovement(Player& player, std::optional<float> amount) {
    setSpeedModifier(player, speedModifierId(), "TACZ extra gun speed", amount, AttributeModifierOperation::OperationMultiplyTotal);
}
// LivingEntitySpeedModifier: the held gun's weight slows the holder by -0.015 * weight of the base speed.
void applyWeight(Player& player, std::optional<float> weight) {
    std::optional<float> amount;
    double const factor = config::serverConfig().weightSpeedMultiplier;
    if (weight && factor > 0.0) amount = *weight * static_cast<float>(-factor);
    setSpeedModifier(player, weightModifierId(), "TACZ gun weight", amount, AttributeModifierOperation::OperationMultiplyBase);
}
void tickAim(Player& player, ShooterState& s) {
    auto item = nbt::readGun(player.getSelectedItem());
    auto entry = item ? gunEntry(item->gunId) : nullptr;
    auto now = serverNowMs();
    if (!entry || !player.isAlive() || player.isSpectator()) {
        s.isAiming = false;
        s.aimingProgress = 0;
        applyMovement(player, {});
        applyWeight(player, {});
    } else {
        s.aimingProgress = model::advanceAimProgress(s.aimingProgress, s.isAiming,
            s.aimingTimestamp < 0 ? 50 : std::max<int64_t>(0, now - s.aimingTimestamp),
            model::effectiveAdsTime(nbt::adsTime(*item,entry->data)));
        auto const& packs = TaczMod::getInstance().gunPacks();
        applyMovement(player, model::movementModifier(pack::attachmentMoveSpeed(packs, entry->data, item->attachments), s.isAiming, gun::isReloading(s.reloadState)));
        applyWeight(player, pack::attachmentWeight(packs, entry->data, item->attachments));
    }
    applySprintPolicy(player, s); // includes valid held-trigger intent even without known gun data
    s.aimingTimestamp = now;
}

void tickSprint(Player& player, ShooterState& s) {
    auto item = nbt::readGun(player.getSelectedItem());
    auto entry = item ? gunEntry(item->gunId) : nullptr;
    auto now = Clock::now();
    float elapsed = s.sprintTimestamp ? std::chrono::duration<float>(now - *s.sprintTimestamp).count() : 0;
    s.sprintTimestamp = now;
    s.sprintTimeS = gun::advanceSprintTime(s.sprintTimeS, elapsed,
        entry ? std::optional{entry->data.sprintTime} : std::nullopt, player.isSprinting(), player.isSneaking());
}

gun::sync::Snapshot buildSnapshot(Player& player, ShooterState& s) {
    observeUnloadScope(player, s);
    gun::sync::Snapshot snapshot;
    auto item = nbt::readGun(player.getSelectedItem());
    auto entry = item ? gunEntry(item->gunId) : nullptr;
    auto data = entry ? &entry->data : nullptr;
    auto now = serverNowMs();
    snapshot.set({gun::sync::Key::ShootCoolDown, gun::syncedShootCooldownMs(item.has_value(), data,
        item ? item->fireMode : std::nullopt, now, s.clockOffset, s.lastShot, item && item->heat ? item->heat->amount : 0,
        item && data ? rpmOf(*item, *data) : std::nullopt)});
    snapshot.set({gun::sync::Key::MeleeCoolDown, data ? s.melee.cooldown(meleeNowMs()) : gun::syncedMeleeCooldownMs(item.has_value(), data)});
    snapshot.set({gun::sync::Key::ReloadState, s.reloadValue});
    snapshot.set({gun::sync::Key::AimingProgress, s.aimingProgress});
    snapshot.set({gun::sync::Key::DrawCoolDown, gun::syncedDrawCooldownMs(item.has_value(), data, s.draw, now)});
    snapshot.set({gun::sync::Key::IsAiming, s.isAiming});
    snapshot.set({gun::sync::Key::SprintTime, s.sprintTimeS});
    snapshot.set({gun::sync::Key::IsBolting, s.isBolting});
    auto heat = item && data && data->heat ? item->heat.value_or(gun::HeatState{}) : gun::HeatState{};
    snapshot.set({gun::sync::Key::HeatAmount, heat.amount});
    snapshot.set({gun::sync::Key::IsOverheatLocked, heat.locked});
    snapshot.set({gun::sync::Key::HeatIdentity, item && data && data->heat ? gun::heatIdentity(item->gunId, player.getSelectedItemSlot()) : int64_t{0}});
    snapshot.set({gun::sync::Key::ChargeProgress, s.charge.progress});
    snapshot.set({gun::sync::Key::IsCharging, s.charge.charging});
    snapshot.set({gun::sync::Key::ChargeReady, s.charge.ready});
    snapshot.set({gun::sync::Key::ChargeSequence, s.charge.readySequence});
    snapshot.set({gun::sync::Key::ChargeScope, s.chargeActive ? s.chargeScope : int64_t{0}});
    bool hasUnload = data && gunLogic().hasUnloadAmmoScript(*data);
    snapshot.set({gun::sync::Key::HasUnloadAmmoScript, hasUnload});
    snapshot.set({gun::sync::Key::CanUnloadAmmo, data && gun::canUnloadAmmo(*data, hasUnload)});
    snapshot.set({gun::sync::Key::UnloadIdentity, item && data
        ? gun::heatIdentity(item->gunId, player.getSelectedItemSlot()) : int64_t{0}});
    snapshot.set({gun::sync::Key::UnloadScope, static_cast<int64_t>(s.unloadScope)});
    return snapshot;
}

void publishShooterData(Player& player, ShooterState& s) {
    auto runtimeId = player.getRuntimeID().rawID;
    if (s.publishedRuntimeId != runtimeId) {
        s.syncBaseline = {};
        s.publishedRuntimeId = runtimeId;
    }
    auto snapshot = buildSnapshot(player, s);
    char const* fullReason = nullptr;
    {
        std::lock_guard lock(syncQueueMutex);
        if (auto found = pendingFullSync.find(keyOf(player)); found != pendingFullSync.end()) {
            fullReason = found->second;
            pendingFullSync.erase(found);
        }
    }
    if (fullReason) {
        auto full = gun::sync::full(runtimeId, snapshot);
        net::SyncedShooterDataPacket{full}.sendTo(player);
        net::SyncedShooterDataPacket{full}.sendTo(static_cast<Actor const&>(player), player);
        std::string_view const reasonView(fullReason);
        if (reasonView == "join" || reasonView == "respawn") {
            auto const dim = player.getDimensionId();
            player.getLevel().forEachPlayer([&](Player& other) {
                if (&other == &player || other.getDimensionId() != dim) return true;
                auto otherFull = gun::sync::full(other.getRuntimeID().rawID, buildSnapshot(other, stateOf(other)));
                net::SyncedShooterDataPacket{otherFull}.sendTo(player);
                return true;
            });
        }
    }
    // Java tick END (SyncedEntityDataEvent.java:89-126). Deliberate phase
    // difference: our existing ServerLevelTickEvent runs BEFORE native subTick.
    gun::sync::publish(runtimeId, snapshot, s.syncBaseline,
        [&](auto const& dirty) { net::SyncedShooterDataPacket{dirty}.sendTo(player); },
        [&](auto const& dirty) { net::SyncedShooterDataPacket{dirty}.sendTo(static_cast<Actor const&>(player), player); });
}

void tick(Level& level) {
    crawlprobe::beginTick(level);
    std::unique_lock lock(mutex);
    std::vector<melee::Strike> strikes;
    ++recoilPushTick;
    meleeClock.sample(serverNowMs(),level.getSimPaused());
    if (logic) logic->diagnosticPump(recoilPushTick);
    // Establish timing even for players who have not shot/reloaded yet.
    level.forEachPlayer([&](Player& player) {
        observeSelection(player, stateOf(player));
        crawlprobe::tick(player);
        return true;
    });
    for (auto& [id, s] : states) {
        Actor* actor = level.fetchEntity(ActorUniqueID{id}, false);
        if (!actor || !actor->isPlayer()) {
            if (logic) logic->clearTasks(id);
            s.shootSprintIntent = {};
            { std::lock_guard sprintLock(sprintMutex); sprintBlockedOwners.erase(s.sprintOwner); }
            s.sprintOwner = nullptr;
            continue;
        }
        auto& player = *static_cast<Player*>(actor);
        tickAim(player, s);
        tickSprint(player, s); // after ADS/reload/held-trigger have corrected native sprint state
        bool const pumpTasks = player.isAlive() && !player.isDead();
        if (!pumpTasks) gunLogic().clearTasks(id);
        // 0.4.56: first of two pumps, corresponding to Java START + END.
        // Mode 1 retains the historical 0.4.11 one-pump contract.
        else gunLogic().tickTasks(id);
        tickReload(player, s);
        tickBolt(player, s); // LivingEntityMixin:223-236, after reload/aim/sprint, before publication
        tickMelee(player,s,strikes); // once per actual server tick; never in either task pump
        tickHeat(player, s); // dispatch even without heat data; nil hook defaults to Java cooling
        tickInventoryHeat(player); // 1.2.0: every non-main-hand slot once, without held-gun cooling
        tickCharge(player, s);
        // END-like checkpoint after player simulation and before publication.
        // Mode 1 skips the entire second path; recheck life/entity after callbacks.
        if (pumpTasks && gun::taskpump::secondPump(gun::taskpump::current())) {
            auto* current = level.fetchEntity(ActorUniqueID{id}, false);
            if (current && current->isPlayer() && current->isAlive() && !current->isDead()) gunLogic().tickTasks(id);
            else gunLogic().clearTasks(id);
        }
    }
    // After every player's aim/sprint/burst/reload simulation, not from producers.
    level.forEachPlayer([&](Player& player) {
        publishShooterData(player, stateOf(player));
        return true;
    });
    lock.unlock();
    unsigned resolutionBudget=16;
    for (auto const& strike:strikes) {
        if (!resolutionBudget) {
            if (gun::melee::diagnostic.load()) logger().info("[meleediag] cancel reason=tick_budget sequence={} tick={} player={} gun={}",
                strike.sequence,strike.tick,strike.attacker,strike.scope.gunId);
            continue;
        }
        --resolutionBudget;
        melee::resolve(level,strike,[&] {
            std::lock_guard guard(mutex);
            auto* player=taskPlayer(strike.attacker);
            auto it=states.find(strike.attacker);
            return gun::melee::enabled.load() && player && player->isAlive() && !player->isDead() && !player->isSpectator()
                && it!=states.end() && it->second.melee.action && it->second.melee.actionSequence==strike.sequence
                && it->second.melee.scope==strike.scope
                && meleeScope(*player,it->second)==strike.scope
                && !player->getEntityContext().tryGetComponent<PlayerChangeDimensionRequestComponent>();
        });
    }
}

class AimHandler final : public ll::network::PacketHandlerBase<AimHandler, net::AimPacket> {
public:
    void handlePacket(NetworkIdentifier const& netId, NetEventCallback&, ll::network::PacketSide, net::AimPacket const& packet) const {
        auto* player = senderOf(netId, packet.mSenderSubId);
        if (!player) return;
        std::lock_guard lock(mutex);
        auto& s = stateOf(*player);
        observeSelection(*player, s);
        auto item = nbt::readGun(player->getSelectedItem());
        auto entry = item ? gunEntry(item->gunId) : nullptr;
        bool const blockedByAction = entry
            && ((entry->data.forceAimExitOnReload && gun::isReloading(s.reloadState))
                || (entry->data.forceAimExitOnBolt && s.isBolting));
        s.isAiming = packet.aiming && !blockedByAction && player->isAlive() && !player->isSpectator() && item && entry;
        applySprintPolicy(*player, s); // an ADS release must not remove held-fire suppression
        logger().info("[ads-server] {} aiming={} progress={:.3f}", player->getRealName(), s.isAiming, s.aimingProgress);
    }
};

class ShootSprintHandler final : public ll::network::PacketHandlerBase<ShootSprintHandler, net::ShootSprintPacket> {
public:
    void handlePacket(NetworkIdentifier const& netId, NetEventCallback&, ll::network::PacketSide, net::ShootSprintPacket const& packet) const {
        auto* player = senderOf(netId, packet.mSenderSubId);
        if (!player) return;
        std::lock_guard lock(mutex);
        auto& s = stateOf(*player);
        observeSelection(*player, s); // authoritative actor/life/dimension/selected gun eligibility
        s.shootSprintIntent.update(packet.held);
        // Only stops the authenticated sender's sprint. No timer or shot state comes from the client.
        applySprintPolicy(*player, s);
    }
};

class ChargeInputHandler final : public ll::network::PacketHandlerBase<ChargeInputHandler, net::ChargeInputPacket> {
public:
    void handlePacket(NetworkIdentifier const& netId, NetEventCallback&, ll::network::PacketSide, net::ChargeInputPacket const& packet) const {
        auto player = senderOf(netId, packet.mSenderSubId);
        if (!player) return;
        std::lock_guard lock(mutex);
        auto& s = stateOf(*player);
        observeSelection(*player, s);
        auto item = nbt::readGun(player->getSelectedItem());
        if (!item || packet.slot != player->getSelectedItemSlot() || packet.gunId != item->gunId.toString()) return;
        auto entry = gunEntry(item->gunId);
        if (!packet.active || !player->isAlive() || player->isDead() || player->isSpectator()
            || !entry || !entry->data.chargeDataFor(item->fireMode)) {
            s.charge.clear(); s.chargeActive = false; return;
        }
        if (s.chargeScope != packet.scope) s.charge.clear();
        s.chargeActive = true;
        s.chargeScope = packet.scope;
        s.charge.input(packet.held);
        auto charge = entry->data.chargeDataFor(item->fireMode);
        if ((charge->type == pack::ChargeType::Auto && !packet.held)
            || (charge->type == pack::ChargeType::Hold && packet.held)) s.charge.ready = false;
    }
};

class ShootHandler final : public ll::network::PacketHandlerBase<ShootHandler, net::ShootPacket> {
public:
    void handlePacket(NetworkIdentifier const& netId, NetEventCallback&, ll::network::PacketSide, net::ShootPacket const& packet) const {
        auto* player = senderOf(netId, packet.mSenderSubId);
        if (!player) return;
        if (char const* refused = handleShoot(*player, packet.timestamp, packet.chargeSequence)) {
            // A refused predicted shot must receive a fresh grant on the next
            // eligible tick (network clock resync / sprint recovery included).
            { std::lock_guard lock(mutex); stateOf(*player).charge.ready = false; }
            // Cooldown refusals are routine at high fire rates; everything else is worth a line.
            if (std::string_view(refused) != "COOL_DOWN") logger().info("[shoot] {} refused: {}", player->getRealName(), refused);
        }
    }
};

class DrawHandler final : public ll::network::PacketHandlerBase<DrawHandler, net::DrawPacket> {
public:
    void handlePacket(NetworkIdentifier const& netId, NetEventCallback&, ll::network::PacketSide, net::DrawPacket const& packet) const {
        auto player = senderOf(netId, packet.mSenderSubId);
        if (!player) return;
        std::lock_guard lock(mutex);
        observeSelection(*player, stateOf(*player));
    }
};

class FireSelectHandler final : public ll::network::PacketHandlerBase<FireSelectHandler, net::FireSelectPacket> {
public:
    void handlePacket(NetworkIdentifier const& netId, NetEventCallback&, ll::network::PacketSide, net::FireSelectPacket const& packet) const {
        auto* player = senderOf(netId, packet.mSenderSubId);
        if (!player) return;
        auto item = nbt::readGun(player->getSelectedItem());
        if (!item) return;
        auto const* entry = gunEntry(item->gunId);
        if (!entry) return;
        std::lock_guard lock(mutex);
        auto& s = stateOf(*player);
        observeSelection(*player, s);
        if (drawing(s, *entry) || gun::isReloading(s.reloadState)) return;
        item->fireMode = gun::nextFireMode(entry->data.fireModes, item->fireMode);
        s.charge.clear();
        nbt::writeSelectedGun(*player, *item);
        logger().info("[shoot] {} fire mode -> {}", player->getRealName(), nbt::fireModeName(item->fireMode));
    }
};

class ReloadHandler final : public ll::network::PacketHandlerBase<ReloadHandler, net::ReloadPacket> {
public:
    void handlePacket(NetworkIdentifier const& netId, NetEventCallback&, ll::network::PacketSide, net::ReloadPacket const& packet) const {
        auto* player = senderOf(netId, packet.mSenderSubId);
        if (!player) return;
        if (char const* refused = handleReload(*player)) {
            logger().info("[reload] {} refused: {}", player->getRealName(), refused);
            // ClientMessagePlayerReloadGun.java:21-30 sends no refusal reply.
        }
    }
};

class UnloadRequestHandler final : public ll::network::PacketHandlerBase<UnloadRequestHandler, net::UnloadRequestPacket> {
public:
    void handlePacket(NetworkIdentifier const& id, NetEventCallback&, ll::network::PacketSide, net::UnloadRequestPacket const& packet) const {
        if (!packet.request) return;
        if (auto* player = senderOf(id,packet.mSenderSubId)) handleUnload(*player,*packet.request);
    }
};
class MeleeRequestHandler final : public ll::network::PacketHandlerBase<MeleeRequestHandler, net::MeleeRequestPacket> {
public:
    void handlePacket(NetworkIdentifier const& id,NetEventCallback&,ll::network::PacketSide,net::MeleeRequestPacket const& packet) const {
        if (packet.request) if (auto* player=senderOf(id,packet.mSenderSubId)) handleMelee(*player,*packet.request);
    }
};

class BoltHandler final : public ll::network::PacketHandlerBase<BoltHandler, net::BoltPacket> {
public:
    void handlePacket(NetworkIdentifier const& netId, NetEventCallback&, ll::network::PacketSide, net::BoltPacket const& packet) const {
        auto player = senderOf(netId, packet.mSenderSubId);
        if (!player) return;
        if (auto refused = handleBolt(*player)) logger().info("[bolt] {} refused: {}", player->getRealName(), refused);
    }
};

class CancelReloadHandler final : public ll::network::PacketHandlerBase<CancelReloadHandler, net::CancelReloadPacket> {
public:
    void handlePacket(NetworkIdentifier const& netId, NetEventCallback&, ll::network::PacketSide, net::CancelReloadPacket const& packet) const {
        if (auto* player = senderOf(netId, packet.mSenderSubId)) handleCancelReload(*player);
    }
};

class ZoomHandler final : public ll::network::PacketHandlerBase<ZoomHandler, net::ZoomPacket> {
public:
    void handlePacket(NetworkIdentifier const& netId, NetEventCallback&, ll::network::PacketSide, net::ZoomPacket const& packet) const {
        auto* player = senderOf(netId, packet.mSenderSubId);
        if (!player || !player->isAlive() || player->isDead() || player->isSpectator()) return;
        int zoomNumber = 0;
        if (nbt::cycleSelectedScopeZoom(*player, zoomNumber)) {
            logger().info("[zoom] {} cycled scope ZoomNumber={}", player->getRealName(), zoomNumber);
        }
    }
};

class RequestShooterSyncHandler final : public ll::network::PacketHandlerBase<RequestShooterSyncHandler, net::RequestShooterSyncPacket> {
public:
    void handlePacket(NetworkIdentifier const& netId, NetEventCallback&, ll::network::PacketSide, net::RequestShooterSyncPacket const& packet) const {
        auto* requester = senderOf(netId, packet.mSenderSubId);
        if (!requester || !packet.targetRuntimeId) return;
        Actor* actor = requester->getLevel().getRuntimeEntity(ActorRuntimeID{packet.targetRuntimeId}, false);
        if (!actor || !actor->isPlayer() || actor == requester || actor->getDimensionId() != requester->getDimensionId()) return;
        auto& target = *static_cast<Player*>(actor);
        std::lock_guard lock(mutex);
        auto full = gun::sync::full(packet.targetRuntimeId, buildSnapshot(target, stateOf(target)));
        net::SyncedShooterDataPacket{full}.sendTo(*requester);
    }
};

} // namespace

void setShootNetworkCheck(bool enabled, bool persist) {
    if (persist) {
        auto cfg = config::serverConfig();
        cfg.serverShootNetworkCheck = enabled;
        config::setServerConfig(cfg, true);
    }
    shootNetworkCheckEnabled.store(enabled, std::memory_order_release);
}
bool shootNetworkCheck() { return shootNetworkCheckEnabled.load(std::memory_order_acquire); }
void setShootCooldownCheck(bool enabled, bool persist) {
    if (persist) {
        auto cfg = config::serverConfig();
        cfg.serverShootCooldownCheck = enabled;
        config::setServerConfig(cfg, true);
    }
    shootCooldownCheckEnabled.store(enabled, std::memory_order_release);
}
bool shootCooldownCheck() { return shootCooldownCheckEnabled.load(std::memory_order_acquire); }

void diagnosticShot(int64_t key) { if (logic) logic->diagnosticShot(key); }

void onPackReload() {
    loadServerConfigFromDisk();
    std::lock_guard lock(mutex);
    logic.reset();
    logicPacks.reset();
    {
        std::lock_guard syncLock(syncQueueMutex);
        for (auto& [key, s] : states) {
            ++s.selectionGeneration;
            s.reloadState = gun::ReloadStateType::NotReloading;
            s.reloadStartedMs = -1;
            s.reloadSlot = -1;
            s.reloadGunId = {};
            s.reloadValue = {};
            s.isBolting = false;
            s.boltTimestamp = -1;
            s.charge.clear();
            s.chargeActive = false;
            s.melee = {};
            pendingFullSync[key] = "pack-reload";
        }
    }
}

void enable() {
    loadServerConfigFromDisk();
    if (!shooterServerConfigListenerId) shooterServerConfigListenerId = config::addServerListener(applyServerChecksConfig);
    invwatch::enable();
    sprintHooked=ServerAimSprint::hook()==0;
    logger().info("[ads-sprint-server] native sprint-state hook={}",sprintHooked);
    auto& bus    = ll::event::EventBus::getInstance();
    listeners[0] = bus.emplaceListener<ll::event::ServerLevelTickEvent>([](ll::event::ServerLevelTickEvent& event) {
        tick(event.level());
    });
    listeners[1] = bus.emplaceListener<ll::event::PlayerDisconnectEvent>([](ll::event::PlayerDisconnectEvent& event) {
        bullet::resetTracer(event.self());
        crawlprobe::erase(event.self());
        std::lock_guard lock(mutex);
        auto            key = keyOf(event.self());
        sprintPolicy(event.self(),false);
        {
            std::lock_guard sprintLock(sprintMutex);
            sprintLifeResets.erase(key);
            if (auto found = states.find(key); found != states.end()) sprintBlockedOwners.erase(found->second.sprintOwner);
        }
        states.erase(key);
        { std::lock_guard syncLock(syncQueueMutex); pendingFullSync.erase(key); }
        if (logic) logic->removeShooter(key);
    });
    listeners[2] = bus.emplaceListener<ll::event::ServerStoppingEvent>([](ll::event::ServerStoppingEvent&) {
        crawlprobe::clear();
        std::lock_guard lock(mutex);
        states.clear();
        if (meleeWorld!=UINT64_MAX) ++meleeWorld;
        meleeClock={};
        { std::lock_guard syncLock(syncQueueMutex); pendingFullSync.clear(); }
        { std::lock_guard sprintLock(sprintMutex); sprintBlockedOwners.clear(); sprintLifeResets.clear(); }
        logic.reset(); // a fresh Lua state per world, as TACZ reloads scripts with the data packs
        logicPacks.reset();
    });
    listeners[3] = bus.emplaceListener<ll::event::PlayerDieEvent>([](ll::event::PlayerDieEvent& event) {
        crawlprobe::erase(event.self());
        queueShootSprintReset(event.self());
    });
    listeners[5] = bus.emplaceListener<ll::event::PlayerJoinEvent>([](ll::event::PlayerJoinEvent& event) {
        bullet::resetTracer(event.self());
        queueFullSync(event.self(), "join");
        auto cfg = config::serverConfig();
        bool const dbg = debug::debugMode.load(std::memory_order_acquire);
        cfg.debugMode = dbg;
        bool const isOp = event.self().getCommandPermissionLevel() >= CommandPermissionLevel::GameDirectors;
        net::ServerConfigSyncPacket{dbg, isOp, model::config::encodeJson(cfg)}.sendTo(event.self());
    });
    listeners[4] = bus.emplaceListener<ll::event::PlayerRespawnEvent>([](ll::event::PlayerRespawnEvent& event) {
        crawlprobe::erase(event.self());
        queueShootSprintReset(event.self());
        if (config::serverConfig().autoReloadWhenRespawn) {
            auto&      player = event.self();
            bool const freeReload = player.isCreative();
            auto tryRespawnReload = [&](nbt::GunItemState& gun, pack::GunData const& data) -> bool {
                if (data.reload.type == pack::FeedType::Inventory) return false;
                int const maxCap = nbt::maxAmmoCount(gun, data);
                int const need   = maxCap - gun.ammo;
                if (need <= 0) return false;
                if (freeReload || data.reload.infinite) {
                    gun.ammo = maxCap;
                    return true;
                }
                bool const isFuel   = (data.reload.type == pack::FeedType::Fuel);
                int const  consumed = nbt::extractGunReserve(player, gun, data, isFuel ? 1 : need, true);
                if (consumed <= 0) return false;
                gun.ammo = std::min(maxCap, gun.ammo + (isFuel ? need : consumed));
                return true;
            };
            auto&     inv  = player.getInventory();
            int const size = inv.getContainerSize();
            for (int slot = 0; slot < size; ++slot) {
                auto const& stack = inv.getItem(slot);
                if (stack.isNull()) continue;
                auto        gun   = nbt::readGun(stack);
                auto const* entry = gun ? gunEntry(gun->gunId) : nullptr;
                if (!gun || !entry) continue;
                if (tryRespawnReload(*gun, entry->data)) {
                    nbt::writeInventoryGun(player, slot, *gun, "respawn-auto-reload");
                }
            }
            auto const& offhand = player.getOffhandSlot();
            if (!offhand.isNull()) {
                auto gun   = nbt::readGun(offhand);
                auto entry = gun ? gunEntry(gun->gunId) : nullptr;
                if (gun && entry && tryRespawnReload(*gun, entry->data)) {
                    nbt::writeOffhandGun(player, *gun, "respawn-auto-reload-offhand");
                }
            }
        }
        queueFullSync(event.self(), "respawn");
    });
}

void disable() {
    if (shooterServerConfigListenerId) {
        config::removeServerListener(shooterServerConfigListenerId);
        shooterServerConfigListenerId = 0;
    }
    crawlprobe::setEnabled(false);
    invwatch::disable();
    if (sprintHooked) ServerAimSprint::unhook();
    sprintHooked=false;
    { std::lock_guard sprintLock(sprintMutex); sprintBlockedOwners.clear(); sprintLifeResets.clear(); }
    auto& bus = ll::event::EventBus::getInstance();
    for (auto& listener : listeners) {
        if (listener) bus.removeListener(listener);
        listener = nullptr;
    }
    std::lock_guard lock(mutex);
    // A hot-disable must not leave our transient modifier on living players. Empty/menu
    // state never asks for a level; a stopping world destroys its nonserialized modifiers.
    if (!states.empty()) {
        if (auto level = ll::service::getLevel()) level->forEachPlayer([](Player& player) {
            applyMovement(player, {});
            applyWeight(player, {});
            return true;
        });
    }
    states.clear();
    if (meleeWorld!=UINT64_MAX) ++meleeWorld;
    meleeClock={};
    { std::lock_guard syncLock(syncQueueMutex); pendingFullSync.clear(); }
    logic.reset();
    logicPacks.reset();
}

} // namespace tacz::server::shooter
