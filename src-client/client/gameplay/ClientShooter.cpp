#include "client/gameplay/ClientShooter.h"
#include "config/RuntimeConfig.h"
#include "client/render/BulletHoles.h"
#include "client/BulletExperiment.h"

#include <array>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <limits>
#include <map>
#include <mutex>
#include <optional>
#include <random>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>
#include <type_traits>
#include <Windows.h>

#include "ll/api/event/EventBus.h"
#include "ll/api/event/ListenerBase.h"
#include "ll/api/event/client/ClientExitLevelEvent.h"
#include "ll/api/event/client/ClientJoinLevelEvent.h"
#include "ll/api/event/client/ClientStartJoinLevelEvent.h"
#include "ll/api/event/input/KeyInputEvent.h"
#include "ll/api/event/input/MouseInputEvent.h"
#include "ll/api/event/world/ClientLevelTickEvent.h"
#include "ll/api/io/Logger.h"
#include "ll/api/memory/Hook.h"
#include "ll/api/network/packet/Packet.h"
#include "ll/api/service/TargetedBedrock.h"

#include "mc/client/game/ClientInstance.h"
#include "mc/client/game/MinecraftGame.h"
#include "mc/client/input/KeyboardRemappingLayout.h"
#include "mc/client/input/Keymapping.h"
#include "mc/client/multiplayer/ClientLevel.h"
#include "mc/client/options/IOptionRegistry.h"
#include "mc/client/player/LocalPlayer.h"
#include "mc/deps/input/HIDController.h"
#include "mc/deps/input/MouseAction.h"
#include "mc/legacy/ActorRuntimeID.h"
#include "mc/world/level/BlockSource.h"
#include "mc/world/level/Level.h"
#include "mc/world/level/block/Block.h"
#include "mc/world/level/block/actor/BlockActor.h"
#include "mc/world/level/block/actor/BlockActorType.h"
#include "mc/world/level/block/actor/DecoratedPotBlockActor.h"
#include "mc/deps/core/string/HashedString.h"
#include "mc/deps/nbt/CompoundTag.h"
#include "mc/deps/nbt/CompoundTagVariant.h"
#include "mc/world/item/Item.h"
#include "mc/world/item/ItemTag.h"
#include "mc/world/phys/HitResult.h"
#include "mc/world/actor/Actor.h"
#include "mc/world/actor/player/Inventory.h"
#include "mc/network/packet/MobEquipmentPacket.h"
#include "mc/locale/I18n.h"
#include "mc/locale/Localization.h"

#include "block/WorkbenchBlock.h"
#include "client/ClientReload.h"
#include "debug/RenderDebug.h"
#include "client/sound/GunSound.h"
#include "client/HitInput.h"
#include "client/CrawlProbe.h"
#include "client/CrawlTrial.h"
#include "gun/CrawlIntent.h"
#include "client/animation/GunAnimation.h"
#include "client/animation/ViewTurnInertia.h"
#include "client/gameplay/ClientAim.h"
#include "client/gameplay/ClientInputHandoff.h"
#include "client/gameplay/ClientRecoil.h"
#include "client/render/GunRenderer.h"
#include "client/render/RuntimeParticles.h"
#include "client/ui/GunHud.h"
#include "gun/ShootRules.h"
#include "gun/InputSwallow.h"
#include "gun/InputHandoff.h"
#include "gun/ItemFrameRules.h"
#include "gun/WorkbenchCraft.h"
#include "gun/Sprint.h"
#include "gun/DrawRules.h"
#include "gun/ClientWorldSession.h"
#include "gun/ClientStateLock.h"
#include "gun/ClientTickGate.h"
#include "gun/ChargeRules.h"
#include "gun/BoltRules.h"
#include "gun/HeatSync.h"
#include "gun/UnloadActions.h"
#include "gun/UnloadKey.h"
#include "gun/UnloadProtocol.h"
#include "mod/TaczMod.h"
#include "model/TaczBlocks.h"
#include "nbt/AmmoItem.h"
#include "nbt/InventoryAmmo.h"
#include "nbt/PackItem.h"
#include "nbt/StackLimitProbe.h"
#include "nbt/GunItem.h"
#include "pack/AttachmentEffects.h"
#include "net/AmmoStoragePackets.h"
#include "net/GunPackets.h"
#include "net/MeleePackets.h"
#include "events/GunMeleeEvent.h"
#include "net/ChargeInputPacket.h"
#include "client/CrawlIntent.h"

namespace tacz::client::shooter {
namespace {

using Clock = std::chrono::steady_clock;

int64_t nowMs() { return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count(); }
int64_t systemNowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

ll::io::Logger& logger() { return TaczMod::getInstance().getSelf().getLogger(); }

// Written from the window procedure / packet threads, consumed in frame().
std::atomic<bool> triggerDown{false};
std::atomic<bool> leftSwallowed{false};
std::atomic<bool> physicalLeft{false};
std::atomic<bool> triggerReleased{false}; // retain up/down pairs between rendered frames
std::atomic<bool> resetPending{false};
std::atomic<bool> reloadKeyPressed{false};
std::atomic<bool> fireSelectPressed{false};
std::atomic<bool> refitFireSelect{false}; // the refit screen's S button, consumed in frame()
std::atomic<bool> inspectPressed{false};
std::atomic<bool> zoomKeyPressed{false};
std::atomic<bool> unloadPressed{false}, unloadKeyDown{false}, appFocused{true};
std::mutex keyBindMutex;
gun::unload::KeyBinding unloadKey;
gun::melee::Binding meleeKey;
bool crawlKeyEnabled=true;
gun::unload::KeyBinding crawlKey{'C',0};
gun::unload::KeyBinding reloadKey{'R',0};
gun::unload::KeyBinding fireSelectKey{'G',0};
gun::unload::KeyBinding inspectKey{'H',0};
gun::unload::KeyBinding zoomKey{'V',0};
size_t shooterConfigListenerId = 0;
std::mutex interactCfgMutex;
gun::interact::InteractConfig interactCfg{};
std::atomic<bool> interactKeyDown{false};
std::atomic<int> pendingInteractReleaseTicks{0};
gun::melee::InputLatch meleeInput;
uint64_t meleeSequence=0;
gun::melee::Cursor meleeCursor;
std::atomic<uint64_t> localInventorySerial{0};
std::atomic<Player const*> inventoryOwner{nullptr};
uint64_t observedInventorySerial=0, unloadSequence=0;
gun::unload::ResultCursor unloadCursor;
bool autoReloadSuppressed=false; // intent for future auto-reload; explicit actions/draw/reset clear
std::array<std::atomic<bool>, 3> actionKeyDown{}; // rising edges, not OS key repeat
gun::ClientWorldSession worldSession;
std::atomic<IClientInstance const*> joinedClient{nullptr}; // identity only; input callbacks also read it

using FrameSignature = void (MinecraftGame::*)();
using LeaveSignature = void (ClientInstance::*)(bool, bool);
static_assert(std::is_same_v<decltype(&MinecraftGame::$update), FrameSignature>);
static_assert(std::is_same_v<decltype(&ClientInstance::_requestLeaveGameImpl), LeaveSignature>);

// Packet threads only decode/enqueue. Entity resolution, store and consumers are
// frame-owned, as with ServerMessageUpdateEntityData.java:42-61's main-thread work.
std::mutex serverStateMutex;
struct SyncedReply {
    gun::sync::Message message;
    uint64_t world;
};
std::vector<SyncedReply> serverDataInbox;
struct UnloadReply { uint64_t world; gun::unload::Result result; };
std::vector<UnloadReply> unloadInbox;
struct MeleeReply { uint64_t world; gun::melee::Result result; };
std::vector<MeleeReply> meleeInbox;
gun::sync::EntityStore syncedEntities;
uint64_t localRuntimeId = 0; // frame-owned local-player view, not a cached actor pointer
gun::sync::Snapshot const& localSyncedState() { return syncedEntities.local(worldSession.current(), localRuntimeId); }
gun::ReloadStateType reloadType() { return localSyncedState().reload().type; }
std::optional<gun::SprintIntentScope> sprintLife;
std::optional<gun::HandSelection> sprintSelection;
std::optional<bool> previousAlive;
std::atomic<uint64_t> clientTickCount{0}; // tick listener may run on another thread
gun::ClientTickGate reloadCancelTickGate; // frame-owned; never gates shooting itself
gun::ClientTickGate autoBoltTickGate;
gun::ClientBoltLatch boltLatch;

// ClientLevelTickEvent is synchronous in ClientLevel::$_subTick, whereas frame()
// is after MinecraftGame::update. Do not assume an unproven native call/thread
// relationship: share only pure lock state and a copy of the last applied local
// view. Never hold this mutex across engine/network/sound/Lua calls.
std::mutex stateLockMutex;
gun::ClientStateLock stateLock;
gun::sync::Snapshot lockSyncedState;
std::unordered_map<uint64_t, float> remoteAimProgress;
std::unordered_map<uint64_t, uint64_t> syncRequestedAtTick;
uint64_t lockWorld = 0;
void acquireStateLock(gun::LockCondition condition) {
    auto world = worldSession.current();
    auto now = systemNowMs(); // LocalPlayerDataHolder uses System.currentTimeMillis
    std::lock_guard lock(stateLockMutex);
    if (!world || lockWorld != world) return;
    stateLock.lockState(condition, now);
}
bool stateLocked() {
    std::lock_guard lock(stateLockMutex);
    return lockWorld == worldSession.current() && stateLock.clientStateLock;
}
bool isLockCondition(gun::LockCondition cond) {
    std::lock_guard lock(stateLockMutex);
    return lockWorld == worldSession.current() && stateLock.clientStateLock && stateLock.lockedCondition == cond;
}
bool pendingNonShootLock() {
    std::lock_guard lock(stateLockMutex);
    return lockWorld == worldSession.current() && stateLock.pendingNonShoot();
}
void resetStateLock(bool newSession = false) {
    auto world = worldSession.current();
    boltLatch.reset(); // existing world/respawn reset path; no extra death cancellation
    std::lock_guard lock(stateLockMutex);
    stateLock.reset();
    if (newSession) lockSyncedState = {};
    lockWorld = world;
}
void tickStateLock() {
    auto world = worldSession.current();
    if (!world) return;
    auto now = systemNowMs();
    std::lock_guard lock(stateLockMutex);
    if (lockWorld != world) return;
    stateLock.tickStateLock(now, lockSyncedState);
}

// LocalPlayerDataHolder, reduced to what is implemented. Main thread only (frame()).
std::optional<int64_t> lastShot;                 // clientShootTimestamp
std::optional<int64_t> shotTimestamp;            // system time, for GunAnimationStateContext
std::optional<int64_t> previousShotTimestamp;    // clientLastShootTimestamp (previous trigger pull)
bool                   lastShotSucceeded = false; // ShootKey.lastTimeShootSuccess
bool                   dryFireArmed      = true;  // SoundPlayManager.DRY_SOUND_TRACK
std::atomic<int>       reloadTypePublished{0};
std::atomic<float> aimingProgressPublished{0}; // sensitivity hook may run outside frame()
std::atomic<bool> isAimingPublished{false};

// Burst follow-up shots. Animation sound keys now belong to ObjectAnimationRunner, not a
// second hard-coded reload timeline that would desynchronise Lua-selected animations.
struct PendingShot {
    Clock::time_point due;
    std::optional<pack::ResourceId> sound;
    float             pitch;
    int64_t triggerTimestamp;
    uint64_t muzzleEpoch=0; // cosmetic scope only; no effect on authoritative rounds
    bool silenced=false;
    pack::ResourceId gunId;
    std::optional<pack::ResourceId> displayId;
};
std::vector<PendingShot> pendingShots;

struct PredictedMode {
    pack::ResourceId gun;
    int slot;
    std::optional<pack::FireMode> mode;
    Clock::time_point at;
};
std::optional<PredictedMode> predictedMode; // frame thread only, as LocalPlayerFireSelect
std::optional<bool> chargeInputHeld;
bool chargeInputActive = false;
int64_t consumedChargeSequence = 0;
int64_t chargeScope = 1;

void clearChargeView() {
    ++chargeScope;
    chargeInputHeld.reset();
    chargeInputActive = false;
    consumedChargeSequence = 0;
    // Prevent a previously held gun's ready grant from driving this gun's effects.
    auto world = worldSession.current();
    if (world && localRuntimeId) syncedEntities.apply(world, {localRuntimeId, {
        {gun::sync::Key::ChargeProgress, 0.f}, {gun::sync::Key::IsCharging, false},
        {gun::sync::Key::ChargeReady, false}}});
}

std::mt19937& rng() {
    static std::mt19937 engine{std::random_device{}()};
    return engine;
}

float soundPitch() { return 0.9f + std::uniform_real_distribution<float>(0.0f, 0.125f)(rng()); }

struct HeldGun {
    nbt::GunItemState     state;
    pack::GunEntry const* entry;
};

void chargeInput(HeldGun const& gun, int slot, bool active, bool held) {
    if (!chargeInputHeld || *chargeInputHeld != held || chargeInputActive != active) {
        net::ChargeInputPacket{active, held, slot, gun.state.gunId.toString(), chargeScope}.sendToServer();
        chargeInputHeld = held;
        chargeInputActive = active;
    }
}

// RpmModifier cache of the held gun (LocalPlayerShoot reads it through GunData.getShootInterval).
std::optional<int> rpmOf(HeldGun const& gun) {
    return pack::attachmentRpm(TaczMod::getInstance().gunPacks(), gun.entry->data, gun.state.attachments, gun.state.fireMode);
}

std::optional<HeldGun> heldGun(bool predict = false) {
    if (!worldSession.current()) return std::nullopt;
    auto client = ll::service::getClientInstance();
    if (!client || &*client != joinedClient.load()) return std::nullopt;
    auto* player = client->getLocalPlayer();
    if (!player) return std::nullopt;
    auto state = nbt::readGun(player->getSelectedItem());
    if (!state) return std::nullopt;
    auto const* entry = TaczMod::getInstance().gunPacks().gun(state->gunId);
    if (!entry) return std::nullopt;
    if (entry->data.heat) state->heat = syncedHeat(state->gunId, player->getSelectedItemSlot(), state->heat.value_or(gun::HeatState{}));
    if (predict && predictedMode) {
        auto const& p = *predictedMode;
        if (p.gun != state->gunId || p.slot != player->getSelectedItemSlot() || p.mode == state->fireMode
            || Clock::now() - p.at > std::chrono::milliseconds(250)) predictedMode.reset();
        else state->fireMode = p.mode;
    }
    return HeldGun{*state, entry};
}

} // namespace

bool inGameplay() {
    if (!worldSession.current()) return false;
    auto client = ll::service::getClientInstance();
    return client && &*client == joinedClient.load() && client->getLocalPlayer() && client->getScreenName().starts_with("hud_screen");
}

namespace {

bool targetsItemFrame() {
    auto client = ll::service::getClientInstance();
    if (!client || !worldSession.current() || &*client != joinedClient.load()) return false;
    auto* level = client->getLevel();
    auto* region = client->getRegion();
    if (!level || !region) return false;
    auto const& hit = level->getHitResult();
    if (hit.mType != HitResultType::Tile) return false;
    auto const& type = region->getBlock(hit.mBlock).getBlockType();
    return gun::isItemFrameBlockName(type.mNameInfo->mFullName->getString());
}

bool readBlockStateBool(Block const& block, std::string_view key, bool fallback = false) {
    auto const& ser = block.mSerializationId.get();
    if (!ser.contains("states", Tag::Compound)) return fallback;
    auto const& states = ser["states"].get<CompoundTag>();
    if (states.contains(key, Tag::Byte)) return static_cast<int>(states[key]) != 0;
    if (states.contains(key, Tag::Int)) return static_cast<int>(states[key]) != 0;
    return fallback;
}

std::string readBlockStateString(Block const& block, std::string_view key, std::string_view fallback = "") {
    auto const& ser = block.mSerializationId.get();
    if (!ser.contains("states", Tag::Compound)) return std::string(fallback);
    auto const& states = ser["states"].get<CompoundTag>();
    if (states.contains(key, Tag::String)) return static_cast<std::string const&>(states[key]);
    return std::string(fallback);
}

bool canPlaceOnDisplaySlot(ItemStackBase const& item) {
    if (item.isNull()) return false;
    auto const  srvCfg  = config::activeServerConfig();
    auto const* rawItem = item.mItem.get();
    return model::blocks::canPlaceOnPegboard(
        item.getTypeName(),
        nbt::readGun(item).has_value(),
        nbt::readAttachmentId(item).has_value(),
        nbt::readAmmoId(item).has_value(),
        srvCfg.gunPegboardWhitelistItems,
        srvCfg.gunPegboardBlacklistItems,
        [rawItem](std::string_view tag) { return rawItem && rawItem->hasTag(ItemTag{HashedString{tag}}); }
    );
}

bool isDisplayCaseSlotOccupied(BlockSource const& region, BlockPos const& pos, int slot) {
    if (slot < 0 || slot >= 16) return false;
    auto const* actor = region.getBlockEntity(pos);
    if (!actor || actor->getType() != BlockActorType::DecoratedPot) return false;
    auto const& pot = static_cast<DecoratedPotBlockActor const&>(*actor);
    auto const payload = model::blocks::unpackSherdSlots(pot.mSherdItemNames.get(), model::blocks::DisplayCaseDataPrefix);
    if (!payload) return false;
    auto const data = model::blocks::decodeDisplayCaseData(*payload);
    return data && data->slots[static_cast<size_t>(slot)].has_value();
}

InteractTarget inspectInteractTarget(gun::interact::InteractConfig const& cfg) {
    if (!cfg.enabled) return {};
    auto client = ll::service::getClientInstance();
    if (!client || !worldSession.current() || &*client != joinedClient.load()) return {};
    auto* player = client->getLocalPlayer();
    if (!player || player->isSpectator()) return {};
    auto* level  = client->getLevel();
    auto* region = client->getRegion();
    if (!level || !region) return {};
    auto const& hit = level->getHitResult();
    if (hit.mType == HitResultType::Tile) {
        Block const&      block     = region->getBlock(hit.mBlock);
        std::string const blockName = block.getTypeName();
        if (!gun::interact::canInteractBlock(blockName, cfg, [&](std::string_view tag) { return block.hasTag(HashedString{tag}); })) {
            return {};
        }
        auto const kind = gun::interact::classifyInteractBlock(gun::interact::normalizeIdentifier(blockName));
        if (kind == gun::interact::InteractTargetKind::Workbench) {
            return {true, true, kind};
        }
        if (kind == gun::interact::InteractTargetKind::AmmoStorage) {
            return {true, false, kind};
        }
        if (kind == gun::interact::InteractTargetKind::DisplayCase) {
            bool const locked = readBlockStateBool(block, "tacz:locked", true);
            if (locked) {
                return {false, false, kind};
            }
            std::string const cardinal = readBlockStateString(block, "minecraft:cardinal_direction", "north");
            glm::dvec3 const  localHit{
                static_cast<double>(hit.mPos.x) - static_cast<double>(hit.mBlock.x),
                static_cast<double>(hit.mPos.y) - static_cast<double>(hit.mBlock.y),
                static_cast<double>(hit.mPos.z) - static_cast<double>(hit.mBlock.z),
            };
            auto const slotOpt = model::blocks::displayCaseHitToSlot(cardinal, localHit);
            if (!slotOpt) return {false, false, kind};
            bool const occupied = isDisplayCaseSlotOccupied(*region, hit.mBlock, *slotOpt);
            bool const canPlace = canPlaceOnDisplaySlot(player->getSelectedItem());
            return {occupied || canPlace, false, kind};
        }
        return {true, false, kind};
    }
    if (hit.mType == HitResultType::Entity) {
        if (Actor const* ent = hit.getEntity()) {
            if (gun::interact::canInteractEntity(
                    ent->getTypeName(),
                    cfg,
                    [&](std::string_view tag) { return ent->hasFamily(HashedString{tag}) || ent->hasTag(std::string(tag)); }
                )) {
                return {true, false, gun::interact::InteractTargetKind::Generic};
            }
        }
    }
    return {};
}

// ShootKey tests IGun, not whether its data/display is known or ready to fire.
bool hasMainHandGun() {
    if (!worldSession.current()) return false;
    auto client = ll::service::getClientInstance();
    if (!client || &*client != joinedClient.load()) return false;
    auto* player = client->getLocalPlayer();
    return player && nbt::readGun(player->getSelectedItem()).has_value();
}

std::optional<pack::ResourceId> displaySound(HeldGun const& gun, std::string const& key) {
    auto const& packs = TaczMod::getInstance().gunPacks();
    auto const displayId = gun.state.displayId ? gun.state.displayId : gun.entry->index.display;
    if (!displayId) return std::nullopt;
    auto const* display = packs.gunDisplay(*displayId);
    if (!display) return std::nullopt;
    auto it = display->sounds.find(key);
    return it == display->sounds.end() ? std::nullopt : std::optional{it->second};
}

void bolt() {
    if (stateLocked() || boltLatch.isBolting) return;
    auto gun = heldGun();
    if (!gun) return;
    auto client = ll::service::getClientInstance();
    auto player = client ? client->getLocalPlayer() : nullptr;
    if (!player) return;
    auto const& data = gun->entry->data;
    gun::BoltCheck check;
    check.hasDisplay = gun->entry->index.display && TaczMod::getInstance().gunPacks().gunDisplay(*gun->entry->index.display);
    check.type = data.bolt;
    check.ammo = {gun->state.ammo, gun->state.barrel};
    check.inventoryFed = data.reload.type == pack::FeedType::Inventory;
    check.needCheckAmmo = !player->isCreative();
    check.inventoryHasAmmo = nbt::gunReserve(*player, gun->state, data, check.needCheckAmmo) > 0;
    if (gun::clientBoltRefusal(check)) return;
    acquireStateLock(gun::LockCondition::Bolt);
    boltLatch.isBolting = true;
    net::BoltPacket{}.sendToServer();
    if (anim::hasStateMachine()) {
        if (!player->isSilent()) {
            sound::playGunSound(gun->state.gunId, gun->state.displayId, "bolt", 1.f, 1.f, true);
        }
        anim::bolt();
    }
}

void tickAutoBolt(std::optional<nbt::GunItemState> const& mainHand) {
    if (!mainHand) { boltLatch.observeItem(false, false); return; }
    bolt(); // independent of trigger hold, before chamber-based latch clearing (Java)
    boltLatch.observeItem(true, mainHand->barrel);
}

// LocalPlayerReload.reload.
void reload(HeldGun const& gun) {
    autoReloadSuppressed = false; // explicit reload releases unload suppression intent
    auto const& data = gun.entry->data;
    if (data.reload.type == pack::FeedType::Inventory) return;
    if (stateLocked()) return; // LocalPlayerReload.java:70-80, not local cooldown/presentation
    if (lastShot && nowMs() - *lastShot < 100) return;
    // canReload: not full and, outside creative, carrying the ammo.
    auto client = ll::service::getClientInstance();
    auto* player = client ? client->getLocalPlayer() : nullptr;
    if (!player) return;
    if (gun.state.ammo >= nbt::maxAmmoCount(gun.state,data)) return;
    bool creative = player->isCreative();
    if (!creative && !data.reload.infinite && nbt::gunReserve(*player, gun.state, data, true) <= 0) return;

    acquireStateLock(gun::LockCondition::Reload);
    clearChargeView();
    net::ReloadPacket{}.sendToServer();
    bool noAmmo = data.bolt == pack::Bolt::OpenBolt ? gun.state.ammo <= 0 : !gun.state.barrel;
    sound::stopTemporary(); // LocalPlayerReload.java:106, not animation keyframes
    if (!player->isSilent()) {
        sound::playGunSound(gun.state.gunId, gun.state.displayId, noAmmo ? "reload_empty" : "reload_tactical", 1.f, 1.f, true);
    }
    anim::reload();
}

// LocalPlayerShoot.shoot + doShoot. In continuous fire the shot is stamped one interval after
// the previous one instead of "now", so frame timing jitter does not change the fire rate: a
// frame that comes late is made up by the next one (TACZ gets the same effect by scheduling
// the shot `coolDown` ms after its tick on a timer thread).
bool shoot(HeldGun const& gun, int64_t now, bool chained) {
    autoReloadSuppressed = false; // explicit trigger intent, matching Java
    auto const& data = gun.entry->data;
    auto        mode = gun.state.fireMode;
    auto heat = gun.state.heat.value_or(gun::HeatState{});
    if (data.heat && heat.locked) {
        if (dryFireArmed) {
            if (displaySound(gun, "dry_fire")) {
                auto client = ll::service::getClientInstance();
                auto* lp = client ? client->getLocalPlayer() : nullptr;
                if (!lp || !lp->isSilent()) {
                    sound::playGunSound(gun.state.gunId, gun.state.displayId, "dry_fire", 1.0f, soundPitch());
                }
            }
            dryFireArmed = false;
        }
        return false;
    }
    if (gun::clientCooldownMs(data, mode, now, lastShot, heat.amount, rpmOf(gun)) > 0) return false;
    // LocalPlayerShoot.java:136,189-204: no general state-lock check, and never
    // use authoritative shoot cooldown as the cadence clock.
    if (pendingNonShootLock() || !gun::syncedShootPrecheck(localSyncedState())) return false;

    auto        shootClient       = ll::service::getClientInstance();
    auto*       shootPlayer       = shootClient ? shootClient->getLocalPlayer() : nullptr;
    bool const  shouldConsumeAmmo = !shootPlayer || !shootPlayer->isCreative() || config::activeServerConfig().creativePlayerConsumeAmmo;
    gun::GunAmmo ammo{gun.state.ammo, gun.state.barrel};
    int          rounds = shouldConsumeAmmo ? gun::availableRounds(*data.bolt, ammo) : std::max(data.burst.count, 1);
    if (shouldConsumeAmmo && data.reload.type == pack::FeedType::Inventory) {
        if (!shootPlayer) return false;
        rounds = nbt::gunReserve(*shootPlayer, gun.state, data, !shootPlayer->isCreative());
        if (gun::hasChamberedRound(data.bolt, ammo.barrel) && rounds < std::numeric_limits<int>::max()) ++rounds;
    }
    if (shouldConsumeAmmo && rounds < 1) {
        if (dryFireArmed) {
            if (displaySound(gun, "dry_fire")) {
                if (!shootPlayer || !shootPlayer->isSilent()) {
                    sound::playGunSound(gun.state.gunId, gun.state.displayId, "dry_fire", 1.0f, soundPitch());
                }
            }
            dryFireArmed = false;
        }
        return false;
    }
    if (shouldConsumeAmmo && *data.bolt == pack::Bolt::ManualAction && !ammo.barrel) { bolt(); return false; }
    // Java checks the server-synced value after preCheck, before shot effects.
    if (gun::sprintBlocksShot(localSyncedState().sprintTime())) return false;

    int64_t interval = gun::triggerIntervalMs(data, mode, heat.amount, rpmOf(gun));
    // A stall longer than an interval (loading, alt-tab) restarts the rhythm instead of
    // firing a catch-up double shot.
    bool    keepRhythm = chained && lastShot && now - *lastShot < interval * 2;
    int64_t shotAt     = keepRhythm ? *lastShot + interval : now;
    previousShotTimestamp = shotTimestamp;
    shotTimestamp      = systemNowMs();
    lastShot           = shotAt;
    acquireStateLock(gun::LockCondition::Shoot); // once per packet, not burst presentation round
    auto inputTick = hitinput::lastSentTick();
    auto chargeSequence = data.chargeDataFor(mode) ? localSyncedState().chargeSequence() : 0;
    net::ShootPacket{shotAt, inputTick, chargeSequence}.sendToServer();
    if (chargeSequence) consumedChargeSequence = chargeSequence;
    recoil::shot(data.recoil, gun.state.gunId, shotAt);
    anim::shoot();
    auto muzzleEpoch=anim::presentedShot(gun.state.gunId);

    // Burst: one packet, `count` authoritative rounds; client follow-ups predict only
    // presentation (animation, sound and camera recoil), not damage/ammo consumption.
    bool silenced = pack::attachmentUseSilenceSound(TaczMod::getInstance().gunPacks(), data, gun.state.attachments);
    char const* soundKey = gun::shootSoundKey(silenced);
    float const soundVolume = silenced ? 0.6f : 0.8f;
    auto shootSound = displaySound(gun, soundKey);
    if (auto inspect = displaySound(gun, "inspect")) sound::stopTemporary(*inspect); // Java:302 (not inspect_empty)
    if (shootSound) {
        if (auto client = ll::service::getClientInstance()) {
            if (auto* lp = client->getLocalPlayer(); lp && !lp->isSilent()) {
                sound::playGunSound(
                    gun.state.gunId,
                    gun.state.displayId,
                    soundKey,
                    soundVolume,
                    soundPitch(),
                    false,
                    true
                );
            }
        }
    }
    int  burst  = mode == pack::FireMode::Burst ? std::min(std::max(data.burst.count, 1), rounds) : 1;
    auto period = std::chrono::milliseconds(gun::burstShootIntervalMs(data));
    for (int i = 1; i < burst; ++i) {
        pendingShots.push_back({Clock::now() + period * i, shootSound, soundPitch(), shotAt, muzzleEpoch, silenced, gun.state.gunId, gun.state.displayId});
    }
    return true;
}

// Logs once per world how often the frame hook runs, to confirm it is per frame and not per tick.
void measureFrameRate() {
    static std::optional<Clock::time_point> start;
    static int                              frames = 0;
    static bool                             logged = false;
    if (logged) return;
    if (!start) start = Clock::now();
    ++frames;
    auto elapsed = std::chrono::duration<double>(Clock::now() - *start).count();
    if (elapsed < 3.0) return;
    logger().info("[shoot] frame hook rate: {:.0f} Hz", frames / elapsed);
    logged = true;
}

void applyServerData(LocalPlayer& player) {
    auto world = worldSession.current();
    syncedEntities.begin(world);
    localRuntimeId = player.getRuntimeID().rawID;
    auto exists = [&](uint64_t id) { return id == localRuntimeId || player.getLevel().getRuntimeEntity(ActorRuntimeID{id}, false) != nullptr; };
    syncedEntities.prune(exists);
    std::erase_if(syncRequestedAtTick, [&](auto const& item) { return !exists(item.first); });
    std::vector<SyncedReply> replies;
    { std::lock_guard lock(serverStateMutex); replies.swap(serverDataInbox); }
    for (auto const& reply : replies) {
        if (!worldSession.accepts(reply.world) || !exists(reply.message.runtimeId)) continue;
        syncedEntities.apply(reply.world, reply.message);
    }
    uint64_t const nowTick = clientTickCount.load(std::memory_order_acquire);
    std::unordered_map<uint64_t, float> nextRemoteAim;
    player.getLevel().forEachPlayer([&](Player& other) {
        uint64_t const rid = other.getRuntimeID().rawID;
        if (!rid || rid == localRuntimeId) return true;
        if (!syncedEntities.hasEntity(world, rid)) {
            auto it = syncRequestedAtTick.find(rid);
            if (it == syncRequestedAtTick.end() || nowTick - it->second >= 20) {
                if (net::RequestShooterSyncPacket::canSendToServer()) {
                    net::RequestShooterSyncPacket{rid}.sendToServer();
                }
                syncRequestedAtTick[rid] = nowTick;
            }
        } else {
            nextRemoteAim.emplace(rid, syncedEntities.view(world, rid).aimingProgress());
        }
        return true;
    });
    // No synthetic cancel_reload on synced idle/refusal: Java's data update only
    // merges. Packs can read getReloadStateType (GunAnimationStateContext:242-248),
    // already supplied by GunAnimation::context; explicit cancel input stays below.
    reloadTypePublished = static_cast<int>(reloadType());
    aimingProgressPublished = localSyncedState().aimingProgress();
    isAimingPublished = localSyncedState().isAiming();
    {
        std::lock_guard lock(stateLockMutex);
        if (lockWorld == world) {
            lockSyncedState = localSyncedState();
            remoteAimProgress = std::move(nextRemoteAim);
        }
    }
}
bool timedUnloadLock() {
    std::lock_guard lock(stateLockMutex);
    return lockWorld == worldSession.current() && stateLock.clientStateLock
        && stateLock.lockedCondition == gun::LockCondition::Unload;
}
bool meleeResponseLock() {
    std::lock_guard lock(stateLockMutex);
    return lockWorld==worldSession.current() && stateLock.clientStateLock
        && stateLock.lockedCondition==gun::LockCondition::Melee;
}
gun::melee::LocalScope meleeLocalScope(LocalPlayer& player) {
    auto item=nbt::readGun(player.getSelectedItem());
    return {worldSession.current(),player.getRuntimeID().rawID,localInventorySerial.load(),
        static_cast<int>(player.getDimensionId()),player.getSelectedItemSlot(),item ? item->gunId.toString() : std::string{},gun::melee::packEpoch.load()};
}
bool melee(HeldGun const& gun,LocalPlayer& player) {
    auto const& packs = TaczMod::getInstance().gunPacks();
    auto displayId=gun.state.displayId ? gun.state.displayId : gun.entry->index.display;
    auto display=displayId ? packs.gunDisplay(*displayId) : nullptr;
    auto const& synced=localSyncedState();
    meleeCursor.expire(nowMs());
    auto action = pack::resolveGunMelee(packs, gun.entry->data, gun.state.attachments);
    if (!inGameplay() || !appFocused.load() || !player.isAlive() || player.isDead() || player.isSpectator()
        || !gun::melee::localGate(stateLocked(),synced.isCharging(),true,display!=nullptr,aim::snapshot().aiming)
        || meleeCursor.pending || !pendingShots.empty() || boltLatch.isBolting
        || synced.meleeCoolDown()>0 || !action
        || meleeSequence==uint64_t{INT64_MAX}) return false;
    gun::melee::Request request{++meleeSequence,player.getSelectedItemSlot(),gun.state.gunId.toString()};
    acquireStateLock(gun::LockCondition::Melee); // Java acquires before cancellable event
    events::GunMeleeEvent event{player.getOrCreateUniqueID().rawID,request.gunId,action->source,false};
    ll::event::EventBus::getInstance().publish(event);
    if (event.isCancelled()) return false;
    meleeCursor.expect(request,meleeLocalScope(player),nowMs());
    // Java LocalPlayerMelee: sound, request, then animation input, all at key accept.
    auto view = gun::melee::presentation(action->source, gun.entry->data.melee->defaultMelee);
    if (!player.isSilent()) {
        sound::playGunSound(gun.state.gunId, gun.state.displayId, view.soundKey, 1.f, soundPitch());
    }
    net::MeleeRequestPacket{request}.sendToServer();
    anim::meleeStart(action->source, view.stock);
    return true;
}
void applyMeleeResults(LocalPlayer& player) {
    std::vector<MeleeReply> replies;
    { std::lock_guard lock(serverStateMutex); replies.swap(meleeInbox); }
    auto scope=meleeLocalScope(player);
    if (meleeCursor.pending && meleeCursor.scope!=scope) meleeCursor.reset();
    for (auto const& reply:replies) {
        if (!worldSession.accepts(reply.world) || !meleeCursor.accept(reply.result,scope)) continue;
        // Accepted/refused events use the existing GunAnimation adapter. M4 may
        // map the source to bayonet_*; M3 deliberately starts no clip or sound.
        anim::meleeAction(reply.result.accepted,reply.result.source,reply.result.actionSequence);
        if (!reply.result.accepted) {
            std::lock_guard lock(stateLockMutex);
            if (stateLock.lockedCondition==gun::LockCondition::Melee) stateLock.reset();
        }
    }
    meleeCursor.expire(nowMs()); // restores response only; cannot authorize server damage
}

void unloadMessage(LocalPlayer&, gun::unload::Status status) {
    auto suffix = status == gun::unload::Status::NoAmmo ? "no_ammo"
        : status == gun::unload::Status::Unsupported ? "unsupported" : "cannot";
    auto const locale = getI18n().getCurrentLanguage()->getFullLanguageCode();
    hud::showToast(TaczMod::getInstance().gunPacks().localize(std::string("message.tacz.unload.")+suffix,locale));
}
void unload(HeldGun const& gun, LocalPlayer& player) {
    using namespace gun::unload;
    auto const& synced=localSyncedState();
    auto ads=aim::snapshot();
    LocalGate gate;
    gate.gameplay=inGameplay(); gate.focused=appFocused.load();
    gate.alive=player.isAlive() && !player.isDead(); gate.spectator=player.isSpectator();
    gate.heldGun=gate.index=true; gate.stateLock=stateLocked();
    gate.charging=synced.isCharging() || synced.chargeReady();
    gate.bolting=boltLatch.isBolting; gate.reloadStarting=pendingNonShootLock();
    gate.pendingBurst=!pendingShots.empty(); gate.shootRecorded=!triggerDown.load();
    gate.aiming=ads.aiming || synced.isAiming();
    gate.aimingProgress=std::max(ads.progress,synced.aimingProgress());
    gate.sprinting=aim::nativeSprintIntent(player);
    gate.shootCooldown=gun::clientCooldownMs(gun.entry->data,gun.state.fireMode,nowMs(),lastShot,gun.state.heat.value_or(gun::HeatState{}).amount,rpmOf(gun));
    if (!localIdle(gate,synced) || synced.unloadScope()<=0
        || synced.unloadIdentity()!=gun::heatIdentity(gun.state.gunId,player.getSelectedItemSlot())) {
        unloadMessage(player,Status::Cannot); return;
    }
    if (!synced.canUnloadAmmo()) { unloadMessage(player,Status::Unsupported); return; }
    if (gun::availableRounds(gun.entry->data.bolt.value_or(pack::Bolt::OpenBolt),{gun.state.ammo,gun.state.barrel})<=0) {
        unloadMessage(player,Status::NoAmmo); return;
    }
    // Native has already sent the selected slot, or wait for its normal equipment
    // transport on a subsequent frame. Never fabricate a carried-item packet.
    if (player.mSentSelectedSlot!=player.getSelectedItemSlot()) { unloadMessage(player,Status::Cannot); return; }
    if (unloadSequence==UINT64_MAX) { unloadMessage(player,Status::Cannot); return; }
    Request request{static_cast<uint64_t>(synced.unloadScope()),++unloadSequence,player.getSelectedItemSlot(),gun.state.gunId.toString()};
    acquireStateLock(gun::LockCondition::Unload);
    autoReloadSuppressed=true;
    clearChargeView();
    sound::stopTemporary();
    anim::interruptInspect();
    unloadCursor.expect(worldSession.current(),request);
    net::UnloadRequestPacket{request}.sendToServer();
}
void applyUnloadResults(LocalPlayer& player) {
    std::vector<UnloadReply> replies;
    { std::lock_guard lock(serverStateMutex); replies.swap(unloadInbox); }
    for (auto const& reply:replies) {
        if (localInventorySerial.load()!=observedInventorySerial || !inGameplay() || !appFocused.load()) { unloadCursor.reset(); continue; }
        if (!worldSession.accepts(reply.world) || !unloadCursor.accept(reply.world,reply.result)) continue;
        auto const& result=reply.result;
        if (result.status!=gun::unload::Status::Success) { unloadMessage(player,result.status); continue; }
        if (!result.removed) continue;
        auto displayId=pack::ResourceId::parse(result.displayId);
        auto display=displayId ? TaczMod::getInstance().gunPacks().gunDisplay(*displayId) : nullptr;
        auto fallback=pack::ResourceId{"tacz","attachments/attachment_general_uninstall"};
        auto soundId=fallback;
        float volume=1, pitch=1;
        if (display) {
            if (auto it=display->sounds.find("unload"); it!=display->sounds.end()) soundId=it->second;
            if (auto it=display->soundData.find("unload"); it!=display->soundData.end()) {
                std::uniform_real_distribution<float> unit(0,1);
                volume=it->second.resolveVolume(1,unit(rng())); pitch=it->second.resolvePitch(1,unit(rng()));
            }
        }
        sound::play(soundId,volume,pitch,sound::Category::Default);
    }
}

// ShootKey.autoShoot and the reload / fire-select keys. Runs every rendered frame on the main thread.
void frame() {
    if (resetPending.exchange(false)) {
        physicalLeft = false;
        triggerDown = false;
        triggerReleased = false;
        reloadKeyPressed = fireSelectPressed = refitFireSelect = inspectPressed = false;
        unloadPressed=unloadKeyDown=false;
        unloadCursor.reset(); autoReloadSuppressed=false;
        meleeInput.clear(); meleeCursor.clear();
        for (auto& down : actionKeyDown) down = false;
        {
            std::lock_guard lock(serverStateMutex);
            // A fresh session's initial sync may arrive before its first frame.
            // Keep ALL its entries; discard only retired-world queued work.
            std::erase_if(serverDataInbox, [](auto const& reply) {
                return !worldSession.accepts(reply.world);
            });
        }
        syncedEntities.begin(worldSession.current());
        localRuntimeId = 0;
        sprintLife.reset();
        sprintSelection.reset();
        previousAlive.reset();
        reloadCancelTickGate.reset();
        autoBoltTickGate.reset();
        lastShot.reset();
        shotTimestamp.reset();
        previousShotTimestamp.reset();
        predictedMode.reset();
        clearChargeView();
        lastShotSucceeded = false;
        dryFireArmed      = true;
        reloadTypePublished = 0;
        aimingProgressPublished = 0;
        isAimingPublished = false;
        resetStateLock(true);
        pendingShots.clear();
        aim::clear();
        recoil::clear();
        anim::clear();
    }
    // LocalPlayer may already exist while its inventory/network is still loading. Draw
    // notifications and session initialization start only after onPlayerLoaded, not merely
    // on the first non-null player observed from MinecraftGame::update.
    if (!worldSession.current()) return;
    auto client = ll::service::getClientInstance();
    if (!client || &*client != joinedClient.load()) return;
    auto* player = client->getLocalPlayer();
    if (!player) return;
    inventoryOwner=player;
    DWORD foregroundProcess=0;
    auto foreground=GetForegroundWindow();
    if (foreground) GetWindowThreadProcessId(foreground,&foregroundProcess);
    appFocused=foreground && foregroundProcess==GetCurrentProcessId();
    if (!appFocused.load() || !inGameplay()) {
        std::lock_guard lock(inputhandoff::mutex());
        physicalLeft = false;
        if (inputhandoff::enabled()) triggerDown = false;
        aim::resetPhysical();
    }
    auto serial=localInventorySerial.load();
    if (serial!=observedInventorySerial || !inGameplay() || !appFocused.load()) {
        observedInventorySerial=serial; unloadCursor.reset(); unloadPressed=false;
        meleeCursor.reset(); meleeInput.pressed=false;
        if (!appFocused.load() || !inGameplay()) meleeInput.clear();
    }
    gun::SprintIntentScope life{reinterpret_cast<uintptr_t>(player), static_cast<int>(player->getDimensionId()),
        player->isAlive() && !player->isDead() && !player->isSpectator()};
    bool alive = player->isAlive() && !player->isDead();
    crawltrial::refresh();
    crawlintent::refresh();
    crawlprobe::frame(*client,*player,worldSession.current(),clientTickCount.load(std::memory_order_acquire),life.dimension,alive);
    // LocalPlayerMixin.java:125-128: reset after respawn, not on death or an
    // ordinary dimension/spectator change. Observe actual life, not usability.
    if (sprintLife && (sprintLife->actor != life.actor || (previousAlive && !*previousAlive && alive))) resetStateLock();
    previousAlive = alive;
    if (sprintLife && *sprintLife != life) {
        physicalLeft = false;
        aim::resetPhysical();
        triggerDown = false; // no stale press across death/respawn or dimension/player replacement
        clearChargeView();
        unloadCursor.reset(); resetStateLock(); autoReloadSuppressed=false;
        meleeCursor.reset(); meleeInput.clear();
    }
    sprintLife = life;
    auto mainHand = nbt::readGun(player->getSelectedItem());
    gun::HandSelection selection{mainHand ? std::optional{mainHand->gunId} : std::nullopt, player->getSelectedItemSlot()};
    bool sprintSelectionChanged = !sprintSelection || *sprintSelection != selection;
    sprintSelection = selection; // actual gun identity even if pack data/display is unavailable
    auto gun = heldGun(true);
    bool selectionChanged = anim::held(gun ? std::optional{gun->state.gunId} : std::nullopt, player->getSelectedItemSlot());
    {
        std::lock_guard lock(inputhandoff::mutex());
        bool gameplay = inGameplay() && appFocused.load() && life.usable;
        bool switchedToGun = sprintSelectionChanged && mainHand.has_value();
        aim::handoff(switchedToGun, gameplay);
        auto decision = input::handoffDecision(physicalLeft.load(), leftSwallowed.load(), switchedToGun,
            gameplay, inputhandoff::enabled(), inputhandoff::synthetic());
        if (decision.releaseVanilla) inputhandoff::releaseVanilla(MouseAction::ActionLeft);
        if (decision.takeOver) { triggerDown = true; leftSwallowed = true; }
    }
    if (selectionChanged) {
        meleeCursor.reset(); meleeInput.pressed=false;
        unloadCursor.reset(); autoReloadSuppressed=false;
        clearChargeView();
        recoil::clear();
        boltLatch.reset(); // LocalPlayerDraw.java:115-116
        acquireStateLock(gun::LockCondition::Draw); // LocalPlayerDraw.java:104-116
        net::DrawPacket{}.sendToServer();
        pendingShots.clear(); // do not kick the newly selected gun with an old burst
        lastShotSucceeded = false;
        lastShot.reset();
        shotTimestamp.reset();
        previousShotTimestamp.reset();
        predictedMode.reset();
    }
    auto const* display = gun && gun->entry->index.display
        ? TaczMod::getInstance().gunPacks().gunDisplay(*gun->entry->index.display) : nullptr;
    applyServerData(*player);
    sound::drainRemoteInbox();
    sound::updateTrackedPositions();
    if (!life.usable) unloadCursor.reset();
    // A superseding server scope invalidates pending before any result is consumed.
    static int64_t resultScope=0;
    if (resultScope!=localSyncedState().unloadScope()) { resultScope=localSyncedState().unloadScope(); unloadCursor.reset(); }
    applyUnloadResults(*player);
    if (!life.usable) { meleeCursor.reset(); meleeInput.clear(); }
    applyMeleeResults(*player);
    if (gun::clientSprintCancelsReload(inGameplay() && life.usable, mainHand.has_value() && display,
        aim::nativeSprintIntent(*player), reloadType(), reloadCancelTickGate,
        clientTickCount.load(std::memory_order_relaxed))) {
        net::CancelReloadPacket{}.sendToServer();
        anim::cancelReload();
    }
    bool const blockAim = gun && (
        (gun->entry->data.forceAimExitOnReload && (gun::isReloading(reloadType()) || isLockCondition(gun::LockCondition::Reload)))
        || (gun->entry->data.forceAimExitOnBolt && (boltLatch.isBolting || localSyncedState().isBolting() || isLockCondition(gun::LockCondition::Bolt)))
    );
    aim::frame(*client, *player, gun ? std::optional{gun->state.gunId} : std::nullopt,
        gun ? &gun->entry->data : nullptr, display, selectionChanged || sprintSelectionChanged, anim::aimAllowed(),
        gun::shootStopsSprint(inGameplay(), mainHand.has_value(),
            player->isSpectator(), triggerDown.load() || (chargeInputActive
                && localSyncedState().chargeScope() == chargeScope && localSyncedState().chargeReady())),
        blockAim);
    if (gun && gun->entry->data.heat) gun->state.heat = syncedHeat(gun->state.gunId, player->getSelectedItemSlot(), gun->state.heat.value_or(gun::HeatState{}));
    // Observe every frame before shooting can consume a newly synced chambered round.
    boltLatch.observeItem(mainHand.has_value(), mainHand && mainHand->barrel);
    // Completed-tick marker is published AFTER tickStateLock. No engine/item/
    // sound/network work runs in that listener. Java LocalPlayerBolt reads only
    // its post-evaluation lock, local latch and main-hand item, not synced values.
    auto completedTick = clientTickCount.load(std::memory_order_acquire);
    if (completedTick && autoBoltTickGate.tryAcquire(completedTick)) tickAutoBolt(mainHand);
    if (inGameplay()) measureFrameRate();
    anim::movementTick();

    // Consume unload before pending-cycle presentation and charge forwarding.
    bool wantsUnload=unloadPressed.exchange(false);
    if (wantsUnload && gun) unload(*gun,*player);
    bool wantsMelee=meleeInput.take();
    bool choseMelee=!wantsUnload && wantsMelee && gun && melee(*gun,*player);
    auto clockNow = Clock::now();
    for (size_t i = 0; i < pendingShots.size();) {
        if (timedUnloadLock() || meleeResponseLock()) break;
        if (pendingShots[i].due > clockNow) {
            ++i;
            continue;
        }
        if (gun) if (auto inspect = displaySound(*gun, "inspect")) sound::stopTemporary(*inspect);
        if (pendingShots[i].sound && !player->isSilent()) {
            char const* soundKey = gun::shootSoundKey(pendingShots[i].silenced);
            float const soundVolume = pendingShots[i].silenced ? 0.6f : 0.8f;
            sound::playGunSound(
                pendingShots[i].gunId,
                pendingShots[i].displayId,
                soundKey,
                soundVolume,
                pendingShots[i].pitch,
                false,
                true
            );
        }
        if (gun) recoil::shot(gun->entry->data.recoil, gun->state.gunId, pendingShots[i].triggerTimestamp, true);
        anim::shoot();
        if (gun && pendingShots[i].muzzleEpoch) anim::presentedShot(gun->state.gunId,pendingShots[i].muzzleEpoch);
        pendingShots.erase(pendingShots.begin() + static_cast<std::ptrdiff_t>(i));
    }

    bool wantsReload     = reloadKeyPressed.exchange(false);
    bool wantsFireSelect = fireSelectPressed.exchange(false);
    bool wantsRefitFireSelect = refitFireSelect.exchange(false);
    bool wantsInspect = inspectPressed.exchange(false);
    bool wantsZoom = zoomKeyPressed.exchange(false);
    bool releasedSinceFrame = triggerReleased.exchange(false);
    lastShotSucceeded = gun::clientShotSucceededAfterInput(lastShotSucceeded, triggerDown.load(), releasedSinceFrame);
    if (gun && gun->entry->data.chargeDataFor(gun->state.fireMode) && !timedUnloadLock() && !meleeResponseLock() && !choseMelee) {
        bool active = inGameplay() && appFocused.load() && life.usable;
        if (!active && chargeInputActive) { clearChargeView(); triggerDown = false; }
        // Forward a retained release before a fast repress, so the existing server
        // semi-auto latch observes both edges too. No progress/grant is invented.
        if (releasedSinceFrame && chargeInputHeld.value_or(false)) chargeInput(*gun, player->getSelectedItemSlot(), active, false);
        chargeInput(*gun, player->getSelectedItemSlot(), active, active && triggerDown.load());
    }
    auto selectFireMode = [&] {
        if (!player->isSilent() && displaySound(*gun, "fire_select")) {
            sound::playGunSound(gun->state.gunId, gun->state.displayId, "fire_select", 1.0f, 1.0f);
        }
        net::FireSelectPacket{}.sendToServer();
        gun->state.fireMode = gun::nextFireMode(gun->entry->data.fireModes, gun->state.fireMode);
        clearChargeView();
        predictedMode = PredictedMode{gun->state.gunId, player->getSelectedItemSlot(), gun->state.fireMode, Clock::now()};
        anim::fireSelect();
    };
    // The refit screen's S button (GunRefitScreen -> LocalPlayerFireSelect.fireSelect): the screen is open, so
    // inGameplay() is false, but Java only refuses while the state lock or a charge is active.
    if (wantsRefitFireSelect && gun && !choseMelee && !player->isSpectator() && !stateLocked()
        && !localSyncedState().isCharging() && !inGameplay()) {
        selectFireMode();
        return;
    }
    if (!inGameplay() || player->isSpectator()) return;
    if (!gun) {
        lastShotSucceeded = false;
        return;
    }
    if (choseMelee) return; // one newly accepted action this frame, before charge forwarding
    if (wantsZoom && (aim::snapshot().aiming || localSyncedState().isAiming())) {
        auto const& packs = TaczMod::getInstance().gunPacks();
        if (pack::installedScope(packs, gun->entry->data, gun->state.attachments)) {
            int const baseZoom = gun->state.scopeZoomNumber;
            int const curZoom = aim::snapshot().gun == gun->state.gunId
                ? aim::snapshot().scopeZoomNumber
                : baseZoom;
            int const nextZoom = (curZoom + 1) % (std::numeric_limits<int>::max() - 1);
            net::ZoomPacket{}.sendToServer();
            aim::predictZoom(gun->state.gunId, player->getSelectedItemSlot(), baseZoom, nextZoom);
        }
    }
    if (wantsFireSelect && !stateLocked()) {
        selectFireMode();
        return; // one accepted new action per frame; do not also reload/inspect/shoot
    }
    if (wantsReload) {
        reload(*gun);
        if (stateLocked()) return;
    }
    // Inspect checks at execution (reload above can acquire), but never acquires.
    if (wantsInspect && !stateLocked()) {
        bool empty = gun->entry->data.bolt == pack::Bolt::OpenBolt ? gun->state.ammo <= 0 : !gun->state.barrel;
        if (gun->entry->data.reload.type == pack::FeedType::Inventory && gun->entry->data.bolt == pack::Bolt::OpenBolt)
            empty = nbt::gunReserve(*player, gun->state, gun->entry->data, !player->isCreative()) <= 0;
        sound::stopTemporary(); // LocalPlayerInspect.java:51
        if (!player->isSilent()) {
            sound::playGunSound(gun->state.gunId, gun->state.displayId, empty ? "inspect_empty" : "inspect", 1.f, 1.f, true);
        }
        anim::inspect();
        return;
    }

    bool const shouldConsumeAmmo = !player->isCreative() || config::activeServerConfig().creativePlayerConsumeAmmo;
    bool chargeGun = gun->entry->data.chargeDataFor(gun->state.fireMode) != nullptr;
    if (shouldConsumeAmmo && config::clientConfig().autoReload
        && !chargeGun
        && !triggerDown.load()
        && !autoReloadSuppressed
        && !stateLocked()
        && !pendingNonShootLock()
        && !localSyncedState().isCharging()
        && !boltLatch.isBolting
        && !meleeResponseLock()
        && !timedUnloadLock()
        && pendingShots.empty()
        && gun->entry->data.reload.type != pack::FeedType::Inventory
        && gun::availableRounds(*gun->entry->data.bolt, {gun->state.ammo, gun->state.barrel}) < 1) {
        reload(*gun);
        if (stateLocked()) return;
        autoReloadSuppressed = true;
    }
    if (shouldConsumeAmmo && chargeGun && triggerDown && dryFireArmed
        && gun::availableRounds(*gun->entry->data.bolt, {gun->state.ammo, gun->state.barrel}) < 1) {
        if (!player->isSilent() && displaySound(*gun, "dry_fire")) {
            sound::playGunSound(gun->state.gunId, gun->state.displayId, "dry_fire", 1.f, soundPitch());
        }
        dryFireArmed = false;
    }
    if (!triggerDown) {
        lastShotSucceeded = false;
        dryFireArmed      = true;
        if (!chargeGun) return;
    }
    bool continuous = gun::firesContinuously(gun->entry->data, gun->state.fireMode);
    auto actions = gun::clientChargeActions(gun->entry->data.chargeDataFor(gun->state.fireMode),
        triggerDown.load(), continuous, lastShotSucceeded, localSyncedState().chargeReady(),
        localSyncedState().chargeScope(), chargeScope, localSyncedState().chargeSequence(), consumedChargeSequence,
        gun::isReloading(reloadType()), reloadCancelTickGate, clientTickCount.load(std::memory_order_relaxed));
    // Java's shoot attempts/cancellation run once per client tick (ShootKey.java:
    // 40-43, LocalPlayerMixin.java:169-172). Only cancel side effects are tick-gated;
    // retain frame-driven shooting and success-only semi-auto press consumption.
    if (actions.cancelReload) {
        net::CancelReloadPacket{}.sendToServer();
        anim::cancelReload();
    }
    if (!actions.attemptShoot) return;
    if (shoot(*gun, nowMs(), continuous && lastShotSucceeded)) lastShotSucceeded = true;
}

class SyncedShooterDataHandler final : public ll::network::PacketHandlerBase<SyncedShooterDataHandler, net::SyncedShooterDataPacket> {
public:
    void handlePacket(NetworkIdentifier const&, NetEventCallback&, ll::network::PacketSide, net::SyncedShooterDataPacket const& packet) const {
        auto world = worldSession.current();
        if (!world) return;
        auto decoded = packet.transportError == gun::sync::DecodeError::None
            ? gun::sync::decode(packet.payload) : gun::sync::DecodeResult{packet.transportError, {}};
        if (!decoded) return; // preserve whole-packet rejection; acceptance sync logs retired
        std::lock_guard lock(serverStateMutex);
        if (worldSession.accepts(world)) serverDataInbox.push_back({std::move(decoded.message), world});
    }
};

class UnloadResultHandler final : public ll::network::PacketHandlerBase<UnloadResultHandler,net::UnloadResultPacket> {
public:
    void handlePacket(NetworkIdentifier const&, NetEventCallback&, ll::network::PacketSide, net::UnloadResultPacket const& packet) const {
        auto world=worldSession.current();
        if (!world || !packet.result) return;
        std::lock_guard lock(serverStateMutex);
        if (worldSession.accepts(world) && unloadInbox.size()<256) unloadInbox.push_back({world,*packet.result});
    }
};
class MeleeActionHandler final : public ll::network::PacketHandlerBase<MeleeActionHandler,net::MeleeActionPacket> {
public:
    void handlePacket(NetworkIdentifier const&,NetEventCallback&,ll::network::PacketSide,net::MeleeActionPacket const& packet) const {
        auto world=worldSession.current(); if (!world || !packet.result) return;
        std::lock_guard lock(serverStateMutex);
        if (worldSession.accepts(world) && meleeInbox.size()<256) meleeInbox.push_back({world,*packet.result});
    }
};
class ServerConfigSyncHandler final : public ll::network::PacketHandlerBase<ServerConfigSyncHandler, net::ServerConfigSyncPacket> {
public:
    void handlePacket(NetworkIdentifier const&, NetEventCallback&, ll::network::PacketSide side, net::ServerConfigSyncPacket const& packet) const {
        if (side != ll::network::PacketSide::Client) return;
        debug::debugMode.store(packet.debugMode, std::memory_order_release);
        if (!packet.payloadJson.empty()) {
            if (auto parsed = model::config::decodeServerConfig(packet.payloadJson)) {
                parsed->debugMode = packet.debugMode;
                config::applySyncedServerConfig(*parsed, packet.canEditServerConfig, worldSession.current());
            }
        }
    }
};

void updateCameraRecoil() {
    if (!worldSession.current()) { recoil::clear(); return; }
    auto client = ll::service::getClientInstance();
    if (!client || &*client != joinedClient.load()) { recoil::clear(); return; }
    auto* player = client->getLocalPlayer();
    if (player) recoil::update(*client, *player);
    else recoil::clear();
}

// Main-thread, frame-accurate adapter. This is OUTSIDE MinecraftGame::update's native
// registry scopes; animations must not construct engine inventory objects here.
LL_TYPE_INSTANCE_HOOK(ShooterFrameHook, ll::memory::HookPriority::Normal, MinecraftGame, &MinecraftGame::$update, void) {
    origin();
    try {
        frame();
        updateCameraRecoil();
        anim::update();
        if (auto world = worldSession.current()) {
            auto client = ll::service::getClientInstance();
            if (client && ownsClient(&*client)) render::syncRuntimeParticles(*client, world);
        }
        render::diagnoseFrame();
    } catch (std::exception const& e) {
        logger().error("Shooter frame failed: {}", e.what());
    } catch (...) {
        logger().error("Shooter frame failed");
    }
}

void clearSyncedData() {
    {
        std::lock_guard lock(serverStateMutex);
        serverDataInbox.clear();
        unloadInbox.clear();
        meleeInbox.clear();
    }
    syncedEntities.clear();
    syncRequestedAtTick.clear();
    localRuntimeId = 0;
    clientTickCount.store(0, std::memory_order_relaxed);
    reloadCancelTickGate.reset();
    autoBoltTickGate.reset();
    boltLatch.reset();
    clearChargeView();
    unloadCursor.reset(); autoReloadSuppressed=false; inventoryOwner=nullptr;
    meleeCursor.clear(); meleeInput.clear();
    reloadTypePublished = 0;
    aimingProgressPublished = 0;
    isAimingPublished = false;
    {
        std::lock_guard lock(stateLockMutex);
        stateLock.reset();
        lockSyncedState = {};
        remoteAimProgress.clear();
        lockWorld = 0;
    }
}

void endWorld(IClientInstance const* client) {
    if (!worldSession.current() || !client || joinedClient.load() != client) return;
    // Do not look up the primary client here: it can already have been detached from the
    // global service when exit callbacks arrive. Request-leave runs before that teardown.
    sound::stopAllTracked(); // SoundPlayManager:315-322, before world token closes
    reload::resetLocalSequence();
    bullet::clear();
    holes::clear();
    hitinput::clear();
    crawlprobe::clear();
    crawltrial::clear();
    crawlintent::clear();
    worldSession.close();
    clearSyncedData();
    config::clearSyncedServerConfig();
    turn::clear();
    nbt::releaseStackLimitProbe();
    hud::releaseWorld(client);
    recoil::requestClear();
    render::releaseWorld(client);
    joinedClient = nullptr;
    physicalLeft = false;
    aim::resetPhysical();
    triggerDown = false;
    resetPending = true;
    interactKeyDown = false;
    if (pendingInteractReleaseTicks.exchange(0) > 0) {
        inputhandoff::releaseVanilla(MouseAction::ActionRight);
    }
    for (auto& down : actionKeyDown) down = false;
    logger().info("[world] exit: queued work invalidated; GPU cache released");
}

// Covers both synchronous and async leave requests before native world/resource teardown;
// ClientExitLevelEvent remains an idempotent fallback (not all leave paths logged it in 0.3.8).
LL_TYPE_INSTANCE_HOOK(LeaveWorldHook, ll::memory::HookPriority::Normal, ClientInstance,
    &ClientInstance::_requestLeaveGameImpl, void, bool switchScreen, bool sync) {
    endWorld(this);
    origin(switchScreen, sync);
}

bool                                  hooked = false;
bool leaveHooked = false;
std::array<ll::event::ListenerPtr, 6> listeners;

} // namespace

gun::ReloadStateType reloadState() { return static_cast<gun::ReloadStateType>(reloadTypePublished.load()); }
float syncedAimingProgress() { return worldSession.current() ? aimingProgressPublished.load() : 0; }
float syncedAimingProgress(uint64_t runtimeId) {
    auto const world = worldSession.current();
    if (!world || !runtimeId) return 0.f;
    std::lock_guard lock(stateLockMutex);
    if (lockWorld != world) return 0.f;
    auto it = remoteAimProgress.find(runtimeId);
    return it == remoteAimProgress.end() ? 0.f : it->second;
}
bool syncedIsAiming() { return worldSession.current() && isAimingPublished.load(); }
gun::HeatState syncedHeat(pack::ResourceId const& gunId, int slot, gun::HeatState fallback) {
    auto world = worldSession.current();
    if (!world) return {};
    std::lock_guard lock(stateLockMutex);
    if (lockWorld != world) return {};
    auto const& state = lockSyncedState;
    return state.heatIdentity() == gun::heatIdentity(gunId, slot)
        ? gun::HeatState{state.heatAmount(), state.isOverheatLocked()} : fallback;
}
uint64_t worldToken() { return worldSession.current(); }
bool ownsClient(IClientInstance const* client) { return worldSession.current() && client && joinedClient.load()==client; }
void configureUnloadKey(std::string const& text) {
    std::lock_guard lock(keyBindMutex);
    unloadKey = gun::unload::parseKey(text).value_or(gun::unload::KeyBinding{});
}
void configureMeleeKey(std::string const& text) {
    std::lock_guard lock(keyBindMutex);
    meleeKey = gun::melee::parseBinding(text, unloadKey).value_or(gun::melee::Binding{});
}
void configureCrawlKey(std::string const& text) {
    std::lock_guard lock(keyBindMutex);
    if (text=="Disabled") { crawlKeyEnabled=false; crawlKey={'C',0}; return; }
    crawlKeyEnabled=true;
    crawlKey=gun::unload::parseKey(text).value_or(gun::unload::KeyBinding{'C',0});
}
void applyClientKeyConfig(model::config::ClientConfig const& cfg) {
    std::lock_guard lock(keyBindMutex);
    reloadKey     = gun::unload::parseKey(cfg.reloadKey).value_or(gun::unload::KeyBinding{'R', 0});
    fireSelectKey = gun::unload::parseKey(cfg.fireSelectKey).value_or(gun::unload::KeyBinding{'G', 0});
    inspectKey    = gun::unload::parseKey(cfg.inspectKey).value_or(gun::unload::KeyBinding{'H', 0});
    zoomKey       = gun::unload::parseKey(cfg.zoomKey).value_or(gun::unload::KeyBinding{'V', 0});
}
void configureInteract(gun::interact::InteractConfig const& cfg) {
    std::lock_guard lock(interactCfgMutex);
    interactCfg = cfg;
}
gun::interact::InteractConfig interactConfig() {
    std::lock_guard lock(interactCfgMutex);
    return interactCfg;
}
InteractTarget currentInteractTarget() {
    return inspectInteractTarget(interactConfig());
}
void requestFireSelect() { refitFireSelect = true; }
std::optional<pack::FireMode> displayedFireMode(pack::ResourceId const& gun, int slot, std::optional<pack::FireMode> actual) {
    if (!predictedMode) return actual;
    auto const& p = *predictedMode;
    if (p.gun != gun || p.slot != slot || p.mode == actual || Clock::now() - p.at > std::chrono::milliseconds(250)) return actual;
    return p.mode; // same window as heldGun(true): Java switches the mode locally before the server answers
}
bool tooltipShiftHeld() {
    DWORD process=0;
    auto foreground=GetForegroundWindow();
    if (foreground) GetWindowThreadProcessId(foreground,&process);
    return worldToken() && process==GetCurrentProcessId()
        && ((GetAsyncKeyState(VK_LSHIFT)|GetAsyncKeyState(VK_RSHIFT))&0x8000)!=0;
}

void inputFocusLost() {
    std::lock_guard lock(inputhandoff::mutex());
    physicalLeft=false;
    crawltrial::clear();
    crawlintent::onFocusLost();
    appFocused=false; triggerDown=false; unloadPressed=unloadKeyDown=false;
    interactKeyDown=false;
    if (pendingInteractReleaseTicks.exchange(0) > 0) {
        inputhandoff::releaseVanilla(MouseAction::ActionRight);
    }
    meleeInput.clear();
    reloadKeyPressed=fireSelectPressed=inspectPressed=false;
    for (auto& down:actionKeyDown) down=false;
    localInventorySerial.fetch_add(1);
}
void inventoryAction(Player const& player,int slot) {
    if (inventoryOwner.load()==&player && slot>=0) localInventorySerial.fetch_add(1);
}
void carriedItemSent(IClientInstance const* client) {
    if (ownsClient(client)) localInventorySerial.fetch_add(1);
}

AnimationTiming animationTiming() {
    AnimationTiming result;
    if (auto gun = heldGun(true)) {
        if (auto charge = gun->entry->data.chargeDataFor(gun->state.fireMode)) {
            result.charging = localSyncedState().chargeScope() == chargeScope && localSyncedState().isCharging();
            result.chargeProgress = localSyncedState().chargeScope() == chargeScope ? localSyncedState().chargeProgress() : 0;
            result.maxCharge = charge->maxCharge;
            result.chargeThreshold = charge->fireThreshold;
        }
        auto heat = gun->state.heat.value_or(gun::HeatState{}).amount;
        result.interval = gun::triggerIntervalMs(gun->entry->data, gun->state.fireMode, heat, rpmOf(*gun));
        result.cooldown = gun::clientCooldownMs(gun->entry->data, gun->state.fireMode, nowMs(), lastShot, heat, rpmOf(*gun));
        result.fireMode = gun->state.fireMode ? static_cast<int>(*gun->state.fireMode) : 3;
    }
    result.lastShootTimestamp = previousShotTimestamp.value_or(-1);
    return result;
}
void adjustShootInterval(int64_t delta) {
    for (auto t : {lastShot, shotTimestamp}) {
        if (t && ((delta > 0 && *t > std::numeric_limits<int64_t>::max() - delta)
            || (delta < 0 && *t < std::numeric_limits<int64_t>::min() - delta))) {
            throw std::overflow_error("animation shoot timestamp overflow");
        }
    }
    if (lastShot) *lastShot += delta;
    if (shotTimestamp) *shotTimestamp += delta;
}

static void maybeShowDisplayCaseHintOnUse(IClientInstance* ci) {
    if (!ci) return;
    auto* player = ci->getLocalPlayer();
    auto* level  = ci->getLevel();
    auto* region = ci->getRegion();
    if (!player || !level || !region || player->isSpectator() || block::workbench::isShiftInputHeld(*player)
        || !player->getSelectedItem().isNull()) {
        return;
    }
    auto const& hit = level->getHitResult();
    if (hit.mType == HitResultType::Tile) {
        Block const& b = region->getBlock(hit.mBlock);
        if (model::blocks::isDisplayCaseBlockName(b.getTypeName())) {
            hud::showDisplayCaseHint(readBlockStateBool(b, "tacz:locked", true));
        }
    }
}

static bool isUseMouseButton(IClientInstance const* ci, char actionButtonId) {
    if (ci) {
        if (auto remapping = ci->getOptions().getCurrentKeyboardRemapping()) {
            auto const& keys = remapping->getKeymappingByAction("key.use").mKeys.get();
            if (!keys.empty()) {
                for (int k : keys) {
                    if ((actionButtonId == MouseAction::ActionLeft && k == -99)
                        || (actionButtonId == MouseAction::ActionRight && k == -98)
                        || (actionButtonId == MouseAction::ActionMiddle && k == -97)) {
                        return true;
                    }
                }
                return false;
            }
        }
    }
    return actionButtonId == MouseAction::ActionRight;
}

static bool isUseKeyboardKey(IClientInstance const* ci, int keyCode) {
    if (!ci || keyCode <= 0) return false;
    if (auto remapping = ci->getOptions().getCurrentKeyboardRemapping()) {
        for (int k : remapping->getKeymappingByAction("key.use").mKeys.get()) {
            if (k == keyCode) return true;
        }
    }
    return false;
}

void enable() {
    inputhandoff::enable();
    crawlprobe::enable();
    crawlintent::enable();
    auto& bus = ll::event::EventBus::getInstance();

    listeners[0] = bus.emplaceListener<ll::event::input::MouseInputEvent>([](ll::event::input::MouseInputEvent& event) {
        std::lock_guard lock(inputhandoff::mutex());
        if (inputhandoff::synthetic()) return; // native up must pass without changing physical/TACZ latches
        bool const down = event.buttonData() == MouseAction::DataDown;
        bool const gameplay = inGameplay();
        if (down && gameplay && !hasMainHandGun()) {
            auto ci = ll::service::getClientInstance();
            IClientInstance* clientPtr = ci ? &*ci : nullptr;
            if (isUseMouseButton(clientPtr, event.actionButtonId())) {
                maybeShowDisplayCaseHintOnUse(clientPtr);
            }
        }
        if (event.actionButtonId() == MouseAction::ActionRight) {
            bool gunHeld = down && gameplay && heldGun().has_value();
            bool interactHeld = interactKeyDown.load(std::memory_order_acquire);
            bool itemFrameInteraction = down && gameplay && (gunHeld || hasMainHandGun()) && (targetsItemFrame() || interactHeld);
            if (aim::mouse(down && !itemFrameInteraction, gameplay, gunHeld && !itemFrameInteraction)) event.cancel();
            return;
        }
        if (event.actionButtonId() != MouseAction::ActionLeft) return;
        physicalLeft = down && inGameplay();
        if (!down) { triggerDown = false; triggerReleased = true; } // retain release even across a fast repress
        bool swallowPress = down && gameplay && hasMainHandGun();
        // A press is swallowed while a gun is held (no mining, no attack); its release is
        // swallowed only if that press was, so a press made empty-handed is never left held in vanilla.
        auto decision = gun::swallowDecision(down, swallowPress, leftSwallowed.load());
        leftSwallowed = decision.pressSwallowed;
        if (decision.cancel) event.cancel();
        if (swallowPress) triggerDown = true;
    });

    // TACZ's default keys: G fire select, R reload, H inspect.
    listeners[1] = bus.emplaceListener<ll::event::input::KeyInputEvent>([](ll::event::input::KeyInputEvent& event) {
        int key = event.keyCode();
        gun::unload::KeyBinding uKey, cKey, rKey, gKey, hKey, zKey;
        gun::melee::Binding mKey;
        bool cEnabled = true;
        {
            std::lock_guard lock(keyBindMutex);
            uKey = unloadKey; mKey = meleeKey; cKey = crawlKey; cEnabled = crawlKeyEnabled;
            rKey = reloadKey; gKey = fireSelectKey; hKey = inspectKey; zKey = zoomKey;
        }
        auto matchesAction = [](gun::unload::KeyBinding const& b, int code, unsigned mods) {
            if (b.key != code) return false;
            return b.modifiers == 0 ? (mods & (gun::unload::Alt | gun::unload::Ctrl)) == 0 : b.matches(code, mods);
        };
        if (!event.isDown()) {
            if (key == gKey.key) actionKeyDown[0] = false;
            if (key == rKey.key) actionKeyDown[1] = false;
            if (key == hKey.key) actionKeyDown[2] = false;
        } else if (!event.controller().mTextboxIsFocused && inGameplay() && !hasMainHandGun()) {
            auto ci = ll::service::getClientInstance();
            IClientInstance* clientPtr = ci ? &*ci : nullptr;
            if (isUseKeyboardKey(clientPtr, key)) {
                maybeShowDisplayCaseHintOnUse(clientPtr);
            }
        }
        auto held=[](int code) { return (GetKeyState(code)&0x8000)!=0; };
        unsigned modifiers=(held(VK_LMENU)||held(VK_RMENU) ? gun::unload::Alt : 0)
            | (held(VK_LCONTROL)||held(VK_RCONTROL) ? gun::unload::Ctrl : 0)
            | (held(VK_LSHIFT)||held(VK_RSHIFT) ? gun::unload::Shift : 0);
        auto const iCfg = interactConfig();
        if (iCfg.enabled && key == iCfg.key.key) {
            if (!event.isDown()) {
                interactKeyDown.store(false, std::memory_order_release);
                if (pendingInteractReleaseTicks.exchange(0) > 0) {
                    inputhandoff::releaseVanilla(MouseAction::ActionRight);
                }
                if (key != uKey.key && !(mKey.enabled && key == mKey.key.key) && key != cKey.key
                    && key != rKey.key && key != gKey.key && key != hKey.key && key != zKey.key) {
                    return;
                }
            } else if (iCfg.key.matches(key, modifiers)) {
                bool const wasDown = interactKeyDown.exchange(true, std::memory_order_acq_rel);
                DWORD process = 0;
                auto foreground = GetForegroundWindow();
                if (foreground) GetWindowThreadProcessId(foreground, &process);
                appFocused = foreground && process == GetCurrentProcessId();
                if (!event.controller().mTextboxIsFocused && inGameplay() && appFocused && hasMainHandGun()) {
                    event.cancel();
                    if (!wasDown) {
                        auto const target = inspectInteractTarget(iCfg);
                        if (target.kind == gun::interact::InteractTargetKind::AmmoStorage) {
                            if (auto ci = ll::service::getClientInstance()) {
                                if (auto* level = ci->getLevel()) {
                                    auto const& hit = level->getHitResult();
                                    if (hit.mType == HitResultType::Tile
                                        && net::AmmoStorageInteractPacket::canSendToServer()) {
                                        net::AmmoStorageInteractPacket{hit.mBlock.x, hit.mBlock.y, hit.mBlock.z}
                                            .sendToServer();
                                    }
                                }
                            }
                        } else if (target.kind == gun::interact::InteractTargetKind::DisplayCase && !target.valid) {
                            if (auto ci = ll::service::getClientInstance()) {
                                auto* level  = ci->getLevel();
                                auto* region = ci->getRegion();
                                if (level && region) {
                                    auto const& hit = level->getHitResult();
                                    if (hit.mType == HitResultType::Tile) {
                                        Block const& b = region->getBlock(hit.mBlock);
                                        if (model::blocks::isDisplayCaseBlockName(b.getTypeName())
                                            && readBlockStateBool(b, "tacz:locked", true)) {
                                            hud::showDisplayCaseHint(true);
                                        }
                                    }
                                }
                            }
                        } else if (target.valid) {
                            if (pendingInteractReleaseTicks.load() == 0) {
                                inputhandoff::pressVanilla(MouseAction::ActionRight);
                            }
                            pendingInteractReleaseTicks.store(2, std::memory_order_release);
                        }
                    }
                    return;
                }
            }
        }
        if (key == cKey.key) {
            // Existing configurable bindings win. The experimental key does not
            // consume events or change melee/unload configuration.
            bool conflict = uKey.matches(key,modifiers) || (mKey.enabled && mKey.matches(key,modifiers));
            bool textboxFocused = event.controller().mTextboxIsFocused;
            bool gameplay = inGameplay();
            crawltrial::key(event.isDown(),!conflict && modifiers==0 && !textboxFocused && gameplay,
                {conflict,modifiers,textboxFocused,gameplay});
        }
        if (cEnabled && key == cKey.key) {
            bool conflict = uKey.matches(key,modifiers) || (mKey.enabled && mKey.matches(key,modifiers))
                || matchesAction(rKey,key,modifiers) || matchesAction(gKey,key,modifiers)
                || matchesAction(hKey,key,modifiers) || zKey.matches(key,modifiers)
                || (iCfg.enabled && iCfg.key.matches(key,modifiers));
            if (auto rfParsed = gun::unload::parseKey(config::clientConfig().refitKey)) {
                if (rfParsed->matches(key, modifiers)) conflict = true;
            }
            bool textboxFocused = event.controller().mTextboxIsFocused;
            bool gameplay = inGameplay();
            bool matching = gun::crawlintent::matchesCrawlKey(cKey,key,modifiers);
            bool eligible = !conflict && (matching || !event.isDown()) && !textboxFocused && gameplay;
            crawlintent::key(event.isDown(),eligible,{conflict,matching ? 0u : modifiers,textboxFocused,gameplay});
        }
        bool const isMeleeBind = mKey.enabled && key == mKey.key.key;
        bool const isZoomKey   = zKey.matches(key, modifiers);
        if (isMeleeBind || isZoomKey) {
            bool const aimingNow = aim::snapshot().aiming || isAimingPublished.load(std::memory_order_acquire);
            if (aimingNow && isZoomKey) {
                if (isMeleeBind) meleeInput.edge(false, false);
                if (event.isDown() && !event.controller().mTextboxIsFocused && inGameplay() && heldGun()) {
                    DWORD process = 0;
                    auto foreground = GetForegroundWindow();
                    if (foreground) GetWindowThreadProcessId(foreground, &process);
                    appFocused = foreground && process == GetCurrentProcessId();
                    if (appFocused) {
                        event.cancel();
                        zoomKeyPressed = true;
                    }
                }
                return;
            }
        }
        if (mKey.enabled && key == mKey.key.key) {
            bool matching = mKey.matches(key,modifiers);
            auto gun = heldGun();
            bool eligible = matching && !event.controller().mTextboxIsFocused && inGameplay() && appFocused && gun
                && pack::resolveGunMelee(TaczMod::getInstance().gunPacks(), gun->entry->data, gun->state.attachments).has_value();
            meleeInput.edge(event.isDown(),eligible);
            if (!event.isDown() && key != uKey.key) return;
            if (event.isDown() && matching) { if (eligible) event.cancel(); return; }
        }
        if (key == uKey.key) {
            bool was = unloadKeyDown.exchange(event.isDown());
            if (!event.isDown()) {
                if (key == rKey.key) actionKeyDown[1] = false;
                if (key == gKey.key) actionKeyDown[0] = false;
                if (key == hKey.key) actionKeyDown[2] = false;
                return;
            }
            DWORD process=0;
            auto foreground=GetForegroundWindow();
            if (foreground) GetWindowThreadProcessId(foreground,&process);
            appFocused=foreground && process==GetCurrentProcessId();
            if (uKey.matches(key,modifiers)) {
                if (key == rKey.key) actionKeyDown[1] = true;
                if (key == gKey.key) actionKeyDown[0] = true;
                if (key == hKey.key) actionKeyDown[2] = true;
                if (!event.controller().mTextboxIsFocused && inGameplay() && appFocused && heldGun()) {
                    event.cancel(); if (!was) unloadPressed=true;
                }
                return; // never fall through to reload/fire_select/inspect for the same chord
            }
        }
        bool const matchG = matchesAction(gKey, key, modifiers);
        bool const matchR = matchesAction(rKey, key, modifiers);
        bool const matchH = matchesAction(hKey, key, modifiers);
        if (!matchG && !matchR && !matchH) return;
        int const actionIdx = matchG ? 0 : matchR ? 1 : 2;
        bool wasDown = actionKeyDown[actionIdx].exchange(event.isDown());
        if (!event.isDown() || event.controller().mTextboxIsFocused) return;
        if (!inGameplay() || !heldGun()) return;
        event.cancel();
        if (wasDown) return;
        (matchG ? fireSelectPressed : matchH ? inspectPressed : reloadKeyPressed) = true;
    });

    listeners[2] = bus.emplaceListener<ll::event::ClientExitLevelEvent>([](ll::event::ClientExitLevelEvent& event) {
        endWorld(&event.self());
    });
    listeners[3] = bus.emplaceListener<ll::event::ClientLevelTickEvent>([](ll::event::ClientLevelTickEvent& event) {
        holes::tick();
        if (int ticks = pendingInteractReleaseTicks.load(std::memory_order_acquire); ticks > 0) {
            if (ticks == 1) {
                if (pendingInteractReleaseTicks.compare_exchange_strong(ticks, 0)) {
                    inputhandoff::releaseVanilla(MouseAction::ActionRight);
                }
            } else {
                pendingInteractReleaseTicks.compare_exchange_strong(ticks, ticks - 1);
            }
        }
        aim::tick();
        tickStateLock(); // LocalPlayerMixin.java:109-113; real client tick, never frame cadence
        if (worldSession.current()) clientTickCount.fetch_add(1, std::memory_order_release);
        turn::tick(); // one fixed bob step per real client tick, even without a gun
        anim::captureMovementTick();
        crawltrial::refresh();
        crawltrial::tick(event.level(),clientTickCount.load(std::memory_order_acquire));
        crawlintent::refresh();
        crawlintent::tick(event.level(),clientTickCount.load(std::memory_order_acquire));
        crawlprobe::tick(event.level(),clientTickCount.load(std::memory_order_acquire));
    });
    listeners[4] = bus.emplaceListener<ll::event::ClientJoinLevelEvent>([](ll::event::ClientJoinLevelEvent& event) {
        auto client = ll::service::getClientInstance();
        if (!client || &*client != &event.self()) return;
        // Also retire a previous generation if a native transfer bypassed the leave event.
        endWorld(joinedClient.load());
        joinedClient = &event.self();
        clientTickCount.store(0, std::memory_order_relaxed);
        uint64_t world;
        {
            std::lock_guard lock(serverStateMutex);
            serverDataInbox.clear();
            world = worldSession.open();
        }
        resetPending = true;
        logger().info("[world] local player loaded: generation {}", world);
    });
    listeners[5] = bus.emplaceListener<ll::event::ClientStartJoinLevelEvent>([](ll::event::ClientStartJoinLevelEvent& event) {
        endWorld(&event.self());
    });

    hooked = ShooterFrameHook::hook() == 0;
    applyClientKeyConfig(config::clientConfig());
    if (!shooterConfigListenerId) shooterConfigListenerId = config::addClientListener(applyClientKeyConfig);
    aim::enable();
    recoil::enable();
    sound::enable();
    leaveHooked = LeaveWorldHook::hook() == 0;
    if (!leaveHooked) logger().warn("Cannot hook request-leave; event and GPU-generation fallbacks remain active");
    if (!hooked) logger().warn("Cannot hook MinecraftGame::update; guns cannot fire");
}

void disable() {
    if (shooterConfigListenerId) {
        config::removeClientListener(shooterConfigListenerId);
        shooterConfigListenerId = 0;
    }
    inputhandoff::disable();
    crawlprobe::disable();
    crawlintent::disable();
    aim::disable();
    if (hooked) ShooterFrameHook::unhook();
    if (leaveHooked) LeaveWorldHook::unhook();
    recoil::disable();
    sound::disable();
    hooked = false;
    leaveHooked = false;
    auto& bus = ll::event::EventBus::getInstance();
    for (auto& listener : listeners) {
        if (listener) bus.removeListener(listener);
        listener = nullptr;
    }
    triggerDown  = false;
    leftSwallowed = false;
    physicalLeft = false;
    sound::stopAllTracked(); // disable is full sound teardown, not tmpSoundInstance cancellation
    reload::resetLocalSequence();
    hitinput::clear();
    worldSession.close();
    clearSyncedData();
    config::clearSyncedServerConfig();
    turn::clear();
    joinedClient = nullptr;
    resetPending = true;
    anim::clear();
}

} // namespace tacz::client::shooter
