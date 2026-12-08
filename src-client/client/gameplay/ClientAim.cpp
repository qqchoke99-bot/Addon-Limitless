#include "client/gameplay/ClientAim.h"

#include <atomic>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <mutex>
#include <type_traits>

#include "ll/api/io/Logger.h"
#include "ll/api/memory/Hook.h"
#include "ll/api/service/TargetedBedrock.h"
#include "mc/client/game/IClientInstance.h"
#include "mc/client/game/ClientInstance.h"
#include "mc/client/game/MinecraftGame.h"
#include "mc/client/player/LocalPlayer.h"
#include "mc/client/renderer/game/LevelRendererPlayer.h"
#include "mc/client/entity/systems/ClientInputUpdateSystem.h"
#include "mc/entity/components/MoveInputComponent.h"
#include "mc/entity/components/RawMoveInputComponent.h"
#include "mc/deps/vanilla_components/ActorDataFlagComponent.h"
#include "mc/world/actor/ActorFlags.h"
#include "mc/network/LoopbackPacketSender.h"
#include "mc/network/packet/PlayerAuthInputPacket.h"
#include "mc/network/packet/PlayerActionPacket.h"
#include "mc/network/packet/MobEquipmentPacket.h"
#include "mc/deps/ecs/gamerefs_entity/EntityContext.h"
#include "mc/deps/core/math/Vec2.h"
#include "client/gameplay/ClientShooter.h"
#include "client/gameplay/ClientRecoil.h"
#include "client/animation/GunAnimation.h"
#include "client/CrawlIntent.h"
#include "client/HitInput.h"
#include "client/CrawlProbe.h"
#include "client/CrawlTrial.h"
#include "model/Aiming.h"
#include "model/CrawlPitch.h"
#include "model/SprintInput.h"
#include "gun/NativeCrawl.h"
#include "gun/Sprint.h"
#include "gun/InteractKey.h"
#include "gun/UnloadKey.h"
#include "gun/MeleeProtocol.h"
#include "gun/InputSwallow.h"
#include "gun/InputHandoff.h"
#include "client/gameplay/ClientInputHandoff.h"
#include "mc/deps/input/MouseAction.h"
#include "mod/TaczMod.h"
#include "config/RuntimeConfig.h"
#include "nbt/GunItem.h"
#include "pack/AttachmentEffects.h"
#include "mc/world/item/ItemStack.h"
#include "net/GunPackets.h"

namespace tacz::client::aim {
namespace {
using Clock = std::chrono::steady_clock;
using FovSignature = float (LevelRendererPlayer::*)(float, bool) const;
using TurnSignature = void (LocalPlayer::*)(Vec2 const&);
using FocusSignature = void (MinecraftGame::*)();
static_assert(std::is_same_v<decltype(&LevelRendererPlayer::getFov), FovSignature>);
static_assert(std::is_same_v<decltype(&LocalPlayer::_applyTurnDelta), TurnSignature>);
static_assert(std::is_same_v<decltype(&MinecraftGame::$onAppFocusLost), FocusSignature>);
static_assert(std::is_same_v<decltype(&LocalPlayer::$setSprinting), void (LocalPlayer::*)(bool)>);

std::atomic<bool> rightDown{false}, swallowed{false}, focusReset{false};
std::atomic<bool> physicalRight{false};
std::atomic<unsigned> togglePresses{0};
std::atomic<bool> holdToAimAtomic{true};
std::atomic<float> screenDistanceAtomic{1.33f}, sensitivityMultiplierAtomic{1.f};
size_t aimConfigListenerId = 0;
size_t aimServerConfigListenerId = 0;
std::atomic<uintptr_t> sprintInput{0}, sprintPlayerOwner{0};
std::atomic<bool> sprintBlocked{false}, crawlTickBlocked{false};
std::atomic<uintptr_t> sprintSenderOwner{0};
std::atomic<SubClientId> sprintSubId{};
std::atomic<uint64_t> rawSprintFiltered{0}, authSprintFiltered{0}, actionSprintFiltered{0};
std::atomic<uint64_t> nativeResumeOffered{0};
bool sprintHooked = false, inputHooked = false, rawHooked=false, packetHooked=false;
bool toggled = false, target = false, tickValid = false;
bool toggleHandoffPending = false; // frame-owned; retain this new click through draw/put-away
bool loggedFull = false;
uint64_t aimResources=0;
uint64_t aimResetSerial=0;
gun::ShootSprintIntent shootSprintIntent;
float previous = 0, current = 0, adsSeconds = .2f;
std::optional<Clock::time_point> lastTick, lastFrame;
model::AimDynamics view;
std::mutex publishMutex;
Snapshot published;

struct PredictedZoom {
    pack::ResourceId gun;
    int slot = -1;
    int observedNbtZoom = 0;
    int predictedZoom = 0;
    Clock::time_point until{};
};
std::optional<PredictedZoom> predictedZoom;

std::mutex cameraMutex;
uint64_t cameraWorld = 0;
uint64_t cameraResources=0;
uint64_t cameraResetSerial=0;
model::WorldAimFov worldFov;
std::optional<Clock::time_point> fovAt;
std::optional<float> lastRenderedFov;
uintptr_t fovClient=0;
std::optional<pack::ResourceId> fovGun;
bool fovHooked = false, turnHooked = false, focusHooked = false;
bool loggedFov = false;

void setTarget(bool value) {
    if (value == target) return;
    target = value;
    if (!value) loggedFull = false;
    net::AimPacket{value}.sendToServer();
    TaczMod::getInstance().getSelf().getLogger().info("[ads] world={} aiming={}", shooter::worldToken(), value);
}

// Same typed hook point used by Lamium CameraSessions; compose with origin rather than
// overwrite the user's FOV option. No lookup of primary client/player/level in this hook.
LL_TYPE_INSTANCE_HOOK(AimFovHook, ll::memory::HookPriority::Normal, LevelRendererPlayer,
    &LevelRendererPlayer::getFov, float, float alpha, bool variable) {
    auto base = origin(alpha, variable);
    float frozenBase=base;
    // Preserve every existing early return and release cameraMutex before observation.
    auto returned = [&]() -> float {
    if (!shooter::worldToken() || !variable) return base;
    auto state = snapshot();
    if (!state.world || !state.gun || state.client != reinterpret_cast<uintptr_t>(&mClientInstance)) return base;
    if (!std::isfinite(base) || base <= 0 || base >= 180) return base;
    std::lock_guard lock(cameraMutex);
    auto now = Clock::now();
    if (cameraWorld != state.world || fovClient!=state.client || cameraResources!=state.resources || cameraResetSerial!=state.resetSerial || fovGun!=state.gun
        || !fovAt || now - *fovAt > std::chrono::seconds(1)) {
        worldFov.reset();
        cameraWorld = state.world;
        cameraResources=state.resources;
        cameraResetSerial=state.resetSerial;
        fovAt = now;
        loggedFov = false;
    }
    auto curve=state.ads.fov ? state.ads.fov->world : std::nullopt;
    auto value=worldFov.update(base,state.ironZoom,state.progress,state.aiming,curve,
        std::chrono::duration<double>(now - *fovAt).count());
    frozenBase=worldFov.base();
    auto desired = model::worldAimFov(frozenBase,state.ironZoom,state.progress,curve);
    fovAt = now;
    if (state.progress <= 0) loggedFov = false;
    if (state.progress >= 1 && !loggedFov) {
        TaczMod::getInstance().getSelf().getLogger().info(
            "[ads-fov] world={} base={:.2f} frozenBase={:.2f} ironZoom={:.3f} target={:.2f} smoothed={:.2f} variable={}",
            state.world, base, frozenBase, state.ironZoom, desired, value, variable);
        loggedFov = true;
    }
    lastRenderedFov=std::clamp(value,1.f,179.f);
    fovClient=state.client; fovGun=state.gun;
    return *lastRenderedFov;
    }();
    return returned;
}
LL_TYPE_INSTANCE_HOOK(AimSensitivityHook, ll::memory::HookPriority::Normal, LocalPlayer,
    &LocalPlayer::_applyTurnDelta, void, Vec2 const& delta) {
    // Camera recoil is already in degrees with its own ADS modifier, NOT mouse motion.
    // Scope is tied to this exact player/call and restores automatically on exceptions.
    if (recoil::isApplyingTurn(*this)) { origin(delta); return; }
    if (!shooter::worldToken()) { origin(delta); return; }
    auto state = snapshot();
    if (!state.world || state.player != reinterpret_cast<uintptr_t>(this)) { origin(delta); return; }
    if (!state.gun) {
        origin(delta);
        return;
    }
    auto const activeSrv = config::activeServerConfig();
    model::CrawlPitchLimits const liveCrawlPitch{
        static_cast<float>(activeSrv.crawlMaxUpAngle),
        static_cast<float>(activeSrv.crawlMaxDownAngle)
    };
    std::optional<float> base;
    { std::lock_guard lock(cameraMutex);
        if (cameraWorld==state.world && fovClient==state.client && fovGun==state.gun
            && cameraResources==state.resources && cameraResetSerial==state.resetSerial
            && fovAt && Clock::now()-*fovAt<=std::chrono::seconds(1)) base=worldFov.base();
    }
    // MouseHandlerMixin.java:60-70: synced progress for sensitivity ONLY. FOV,
    // model pose, recoil and crosshair still use the locally predicted snapshot.
    auto scale = base ? model::aimingSensitivity(*base, state.ironZoom, shooter::syncedAimingProgress(),
        screenDistanceAtomic.load(std::memory_order_relaxed),
        sensitivityMultiplierAtomic.load(std::memory_order_relaxed)) : 1.f;
    // Native turn is degrees with reversed pitch (0.3.15 measured adapter), not
    // Java Entity.turn's mouse units * 0.15F. Clamp AFTER the existing ADS scale,
    // even without a fresh FOV base (hip fire / first frame after switching).
    bool crawling = anim::crawling(state.world, state.client, state.player, *state.gun);
    auto applied = model::crawlMouseTurn({delta.x, delta.z}, scale, getRotation().x, liveCrawlPitch, true, crawling);
    if (state.world != shooter::worldToken()) { origin(delta); return; }
    origin(Vec2{applied.pitch, applied.yaw});
}
bool crawlFlagActive(ActorDataFlagComponent const& flags) noexcept {
    return gun::nativeCrawl(
        flags.mValue.test(static_cast<size_t>(ActorFlags::Crawling)),
        flags.mValue.test(static_cast<size_t>(ActorFlags::Swimming))
    );
}

using InputSignature = void (*)(MovementAbilitiesComponent const&, MobEffectsComponent const&, ActorDataFlagComponent const&,
    ActorOwnerComponent&, MoveInputComponent&, Optional<PassengerComponent const>, Optional<WasInWaterFlagComponent const>);
static_assert(std::is_same_v<decltype(&ClientInputUpdateSystem::inputHandlerUpdatePlayerState), InputSignature>);
static_assert(sizeof(MoveInputComponent)==0x64);
static_assert(offsetof(MoveInputComponent,mRawInputState)==0x10);
static_assert(entt::type_hash<MoveInputComponent>::value()==0x018b1887u);
LL_STATIC_HOOK(AimSprintInput, ll::memory::HookPriority::Normal,
    &ClientInputUpdateSystem::inputHandlerUpdatePlayerState, void,
    MovementAbilitiesComponent const& abilities, MobEffectsComponent const& effects, ActorDataFlagComponent const& flags,
    ActorOwnerComponent& actor, MoveInputComponent& input, Optional<PassengerComponent const> riding,
    Optional<WasInWaterFlagComponent const> water) {
    crawlprobe::input("inputHandler-pre",input,flags);
    struct ProbePost {
        MoveInputComponent const& input;
        ActorDataFlagComponent const& flags;
        ~ProbePost() { crawlprobe::input("inputHandler-post",input,flags); }
    } probePost{input,flags};
    auto world=shooter::worldToken();
    if (!world || sprintInput.load() != reinterpret_cast<uintptr_t>(&input)) {
        origin(abilities,effects,flags,actor,input,riding,water);
        return;
    }
    thread_local model::SprintInputGate gate;
    thread_local uint64_t gateWorld=0;
    thread_local uintptr_t gateOwner=0;
    auto owner=reinterpret_cast<uintptr_t>(&input);
    if (world!=gateWorld || owner!=gateOwner) { gate={}; gateWorld=world; gateOwner=owner; }
    bool const crawlBlocked = crawlintent::isOverrideActive() || crawlFlagActive(flags);
    crawlTickBlocked.store(crawlBlocked, std::memory_order_release);
    bool const blocked = sprintBlocked.load() || crawlBlocked;
    auto decision=gate.sample(blocked,input.mRawInputState->mFlagValues->test(static_cast<size_t>(MoveInputState::Flag::SprintDown)),
        input.mFlagValues->test(static_cast<size_t>(MoveInputComponent::Flag::Sprinting)));
    if (!blocked) {
        if (decision.resumed) {
            ++nativeResumeOffered;
            input.mInputState->mFlagValues->set(static_cast<size_t>(MoveInputState::Flag::SprintDown), false);
        }
        origin(abilities,effects,flags,actor,input,riding,water);
        return;
    }
    model::withSprintMasked(*input.mRawInputState->mFlagValues,*input.mInputState->mFlagValues,
        static_cast<size_t>(MoveInputState::Flag::SprintDown),[&] {
        input.mFlagValues->set(static_cast<size_t>(MoveInputComponent::Flag::Sprinting),decision.sprint);
        origin(abilities,effects,flags,actor,input,riding,water);
        input.mFlagValues->set(static_cast<size_t>(MoveInputComponent::Flag::Sprinting),false);
    });
    // Both native latches are restored for hold/toggle callbacks. Later prediction
    // and packet consumers have their OWN gates; do not erase intent to stop leaks.
}
using RawSignature = void (*)(MovementAbilitiesComponent const&,MoveInputComponent const&,ActorDataFlagComponent const&,
    RawMoveInputComponent&,Optional<SneakingComponent const>,Optional<WasInWaterFlagComponent const>);
static_assert(std::is_same_v<decltype(&ClientInputUpdateSystem::extractRawHIDInput),RawSignature>);
LL_STATIC_HOOK(AimSprintRaw,ll::memory::HookPriority::Normal,&ClientInputUpdateSystem::extractRawHIDInput,void,
    MovementAbilitiesComponent const& abilities,MoveInputComponent const& input,ActorDataFlagComponent const& flags,
    RawMoveInputComponent& raw,Optional<SneakingComponent const> sneak,Optional<WasInWaterFlagComponent const> water) {
    origin(abilities,input,flags,raw,sneak,water);
    crawlprobe::input("raw-post-native",input,flags,&raw);
    if (!shooter::worldToken() || sprintInput.load()!=reinterpret_cast<uintptr_t>(&input)) return;
    bool const crawlBlocked = crawlintent::isOverrideActive() || crawlFlagActive(flags);
    crawlTickBlocked.store(crawlBlocked, std::memory_order_release);
    if (!sprintBlocked.load() && !crawlBlocked) return;
    auto bit=static_cast<size_t>(MoveInputState::Flag::SprintDown);
    if (raw.mRawInput->mFlagValues->test(bit)) ++rawSprintFiltered;
    raw.mRawInput->mFlagValues->set(bit,false); // separate native prediction consumer
}
using SendSignature=void (LoopbackPacketSender::*)(Packet&);
static_assert(std::is_same_v<decltype(&LoopbackPacketSender::$sendToServer),SendSignature>);
LL_TYPE_INSTANCE_HOOK(AimSprintPacket,ll::memory::HookPriority::Normal,LoopbackPacketSender,
    &LoopbackPacketSender::$sendToServer,void,Packet& packet) {
    crawltrial::inject(*static_cast<PacketSender*>(this),packet);
    crawlprobe::packet("send-pre",*static_cast<PacketSender*>(this),packet);
    if (shooter::worldToken()
        && (sprintBlocked.load() || crawlTickBlocked.load() || crawlintent::isOverrideActive())
        && sprintPlayerOwner.load()
        && sprintSenderOwner.load()==reinterpret_cast<uintptr_t>(static_cast<PacketSender*>(this))
        && packet.mSenderSubId==sprintSubId.load()) {
        if (packet.getId()==MinecraftPacketIds::PlayerAuthInputPacket) {
            auto& flags=static_cast<PlayerAuthInputPacket&>(packet).mInputData->mContainer;
            using Bit=PlayerAuthInputPacketPayload::InputData;
            auto down=static_cast<size_t>(Bit::SprintDown), sprint=static_cast<size_t>(Bit::Sprinting), start=static_cast<size_t>(Bit::StartSprinting);
            if (flags.test(down) || flags.test(sprint) || flags.test(start)) ++authSprintFiltered;
            model::suppressSprintRequests(flags,down,sprint,start);
        } else if (packet.getId()==MinecraftPacketIds::PlayerAction
            && static_cast<PlayerActionPacket&>(packet).mAction==PlayerActionType::StartSprinting) {
            ++actionSprintFiltered;
            return; // this standalone packet contains only the prohibited start action
        }
    }
    origin(packet); // mutable, fully constructed native packet; no copy/const-cast
    if (packet.getId()==MinecraftPacketIds::PlayerEquipment) {
        // Existing transport hook observes even rapid A->B->A hotbar changes.
        auto client=ll::service::getClientInstance();
        if (client && &client->getPacketSender()==static_cast<PacketSender*>(this)) shooter::carriedItemSent(&*client);
    }
    hitinput::sent(*this, packet); // observe existing send hook; no new native hook
}
LL_TYPE_INSTANCE_HOOK(AimSprintState, ll::memory::HookPriority::Normal, LocalPlayer,
    &LocalPlayer::$setSprinting, void, bool value) {
    if (shooter::worldToken()
        && (sprintBlocked.load() || crawlTickBlocked.load() || crawlintent::isOverrideActive())
        && sprintPlayerOwner.load() == reinterpret_cast<uintptr_t>(this)) {
        value = false;
    }
    origin(value);
}
LL_TYPE_INSTANCE_HOOK(AimFocusHook, ll::memory::HookPriority::Normal, MinecraftGame,
    &MinecraftGame::$onAppFocusLost, void) {
    resetPhysical();
    focusReset = true; // do not send gameplay packets or mutate frame-owned state here
    shooter::inputFocusLost();
    origin();
}
}

bool mouse(bool down, bool gameplay, bool gunHeld) {
    physicalRight = down && gameplay;
    bool was = rightDown.exchange(down && gameplay);
    bool swallowPress = down && gameplay && gunHeld;
    auto decision = gun::swallowDecision(down, swallowPress, swallowed.load());
    swallowed = decision.pressSwallowed;
    if (swallowPress && !was) ++togglePresses;
    return decision.cancel;
}
void resetPhysical() {
    std::lock_guard lock(inputhandoff::mutex());
    physicalRight = rightDown = false;
    togglePresses = 0;
}
void handoff(bool switchedToGun, bool gameplay) {
    std::lock_guard lock(inputhandoff::mutex());
    auto decision = input::handoffDecision(physicalRight.load(), swallowed.load(), switchedToGun,
        gameplay && !focusReset.load(), inputhandoff::enabled(), inputhandoff::synthetic());
    if (decision.releaseVanilla) inputhandoff::releaseVanilla(MouseAction::ActionRight);
    if (decision.takeOver) {
        rightDown = true;
        swallowed = true;
        ++togglePresses;
        toggleHandoffPending = true;
    }
}
void predictZoom(pack::ResourceId const& gun, int slot, int baseZoomNumber, int nextZoomNumber) {
    std::lock_guard lock(publishMutex);
    int const observed = (predictedZoom && predictedZoom->gun == gun && predictedZoom->slot == slot)
        ? predictedZoom->observedNbtZoom
        : baseZoomNumber;
    predictedZoom = PredictedZoom{
        gun,
        slot,
        observed,
        std::max(0, nextZoomNumber),
        Clock::now() + std::chrono::milliseconds(500)
    };
}
bool nativeSprintIntent(LocalPlayer& player) {
    if (!shooter::worldToken() || focusReset.load()) return false;
    if (gun::nativeCrawl(player.isCrawling(), player.isSwimming()) || crawlintent::isOverrideActive()) return false;
    auto input = player.getEntityContext().tryGetComponent<MoveInputComponent>();
    // Existing input hook restores this native latch after its temporary mask.
    // RawMoveInput/auth packet bits are separate, already-filtered consumers.
    return player.isSprinting() || (input && (
        input->mRawInputState->mFlagValues->test(static_cast<size_t>(MoveInputState::Flag::SprintDown))
        || input->mFlagValues->test(static_cast<size_t>(MoveInputComponent::Flag::Sprinting))));
}
void frame(IClientInstance& client, LocalPlayer& player, std::optional<pack::ResourceId> gun,
    pack::GunData const* data, pack::GunDisplay const* display, bool selectionChanged, bool allowed, bool stopSprint,
    bool blockAim) {
    auto now = Clock::now();
    double elapsed = lastFrame ? std::chrono::duration<double>(now - *lastFrame).count() : 0;
    lastFrame = now;
    bool gameplay = client.getScreenName().starts_with("hud_screen") && player.isAlive() && !player.isDead() && !player.isSpectator();
    bool reset = focusReset.exchange(false);
    auto publishStop = [](std::optional<bool> changed) {
        if (changed && shooter::worldToken()) net::ShootSprintPacket{*changed}.sendToServer();
    };
    publishStop(shootSprintIntent.observe({reinterpret_cast<uintptr_t>(&player), static_cast<int>(player.getDimensionId()), gameplay && !reset}, selectionChanged));
    stopSprint = stopSprint && gameplay && !reset;
    // LocalPlayer::setSprinting(false) plus filtered auth requests does not guarantee
    // Java's vanilla STOP_SPRINTING transport. Publish intent to the SAME server gate as ADS.
    publishStop(shootSprintIntent.update(stopSprint));
    auto resources=TaczMod::getInstance().gunPacks().generation();
    bool resourcesChanged=resources!=aimResources;
    aimResources=resources;
    if (!inputhandoff::enabled() || reset || resourcesChanged || !gameplay || (selectionChanged && !gun))
        toggleHandoffPending = false;
    if (selectionChanged || reset || resourcesChanged) {
        ++aimResetSerial;
        setTarget(false);
        previous = current = 0;
        view.reset();
        lastTick = now;
        if (!toggleHandoffPending) toggled = false;
    }
    auto presses = togglePresses.exchange(0);
    if (!gameplay || reset) { resetPhysical(); toggled = false; }
    else if (presses % 2) toggled = !toggled;
    if (!allowed && !toggleHandoffPending) toggled = false;
    bool usable = gameplay && !reset && gun && data && display && allowed;
    auto held=usable ? nbt::readGun(player.getSelectedItem()) : std::nullopt;
    int nbtZoom = held ? held->scopeZoomNumber : 0;
    int effectiveZoom = nbtZoom;
    {
        std::lock_guard lock(publishMutex);
        if (predictedZoom) {
            if (!usable || selectionChanged || reset || resourcesChanged
                || predictedZoom->gun != *gun
                || predictedZoom->slot != player.getSelectedItemSlot()
                || nbtZoom != predictedZoom->observedNbtZoom
                || Clock::now() > predictedZoom->until) {
                predictedZoom.reset();
            } else {
                effectiveZoom = predictedZoom->predictedZoom;
            }
        }
    }
    auto scope=gun::scopeView((held && data) ? pack::installedScope(TaczMod::getInstance().gunPacks(),*data,held->attachments) : nullptr,
        display ? display->ironZoom : 1.f,display ? display->zoomModelFov : 70.f, effectiveZoom);
    if (usable) toggleHandoffPending = false;
    if (blockAim) { toggled = false; toggleHandoffPending = false; }
    setTarget(usable && !blockAim && (holdToAimAtomic.load(std::memory_order_relaxed) ? rightDown.load() : toggled));
    tickValid = usable;
    adsSeconds = data ? model::effectiveAdsTime(held ? nbt::adsTime(*held,*data) : data->aimTime) : .2f;
    if (!usable) {
        previous = current = 0;
        view.reset();
        std::lock_guard lock(cameraMutex);
        cameraWorld = 0;
        worldFov.reset();
        fovAt.reset(); // UI/put-away must not resurrect a previous zoom on re-entry
    }
    // Suppress both the extracted request AND attempts to re-enter sprint between frames.
    auto reload = shooter::reloadState();
    // ShootKey.stopSprint applies even during draw, with no display, or on a
    // refused/dry/semi-auto held trigger. Reuse all existing input/state/wire gates.
    // LocalPlayerSprint.java:27-29: synced intent, not target/progress>0. Keep
    // native/input/wire latch gates even while local put-away disallows ADS.
    bool blockSprint = gun::blocksSprint(stopSprint, shooter::syncedIsAiming(), reload);
    bool const crawlBlocked = crawlintent::isOverrideActive()
        || gun::nativeCrawl(player.isCrawling(), player.isSwimming());
    auto input = player.getEntityContext().tryGetComponent<MoveInputComponent>();
    sprintPlayerOwner = gameplay ? reinterpret_cast<uintptr_t>(&player) : 0;
    sprintInput = gameplay && input ? reinterpret_cast<uintptr_t>(&*input) : 0;
    sprintBlocked = blockSprint;
    sprintSenderOwner = gameplay ? reinterpret_cast<uintptr_t>(&client.getPacketSender()) : 0;
    sprintSubId = client.getClientSubId();
    if (blockSprint || crawlBlocked) player.setSprinting(false);
    static auto sprintLogAt=Clock::now();
    if (now-sprintLogAt>=std::chrono::seconds(1)) {
        auto raw=rawSprintFiltered.exchange(0),auth=authSprintFiltered.exchange(0),action=actionSprintFiltered.exchange(0);
        auto resume=nativeResumeOffered.exchange(0);
        if (raw || auth || action || resume) TaczMod::getInstance().getSelf().getLogger().info(
            "[ads-sprint] blocked={} rawRequests={} authPacketsFiltered={} legacyStartsDropped={} nativeResumeOffers={} filteredWireSprintDown/State/Start=false retainedNativeLatch=true",
            blockSprint,raw,auth,action,resume);
        sprintLogAt=now;
    }
    float progress = std::lerp(previous, current, std::clamp(client.getFrameAlpha(), 0.f, 1.f));
    float visual = view.update(progress, elapsed);
    if (progress >= 1 && !loggedFull && gun) {
        TaczMod::getInstance().getSelf().getLogger().info(
            "[ads] world={} gun={} full progress=1 adsSeconds={:.3f} ironZoom={:.3f} modelFov={:.2f}",
            shooter::worldToken(), gun->toString(), adsSeconds, scope.zoom,scope.modelFov);
        loggedFull = true;
    }
    Snapshot next;
    if (gameplay && gun && data && display && allowed) {
        next = {shooter::worldToken(), reinterpret_cast<uintptr_t>(&client), reinterpret_cast<uintptr_t>(&player),
            gun, target, progress, visual, scope.zoom, scope.modelFov};
        next.ads=display->ads;
        next.resources=resources;
        next.resetSerial=aimResetSerial;
        next.scopeZoomNumber=effectiveZoom;
        next.scopeViewIndex=scope.viewIndex;
        if (held) next.attachments=held->attachments;
    }
    std::lock_guard lock(publishMutex);
    published = std::move(next);
}
void tick() {
    if (!shooter::worldToken()) return;
    auto now = Clock::now();
    double elapsed = lastTick ? std::chrono::duration<double, std::milli>(now - *lastTick).count() : 50;
    lastTick = now;
    previous = current;
    current = tickValid ? model::advanceAimProgress(current, target, elapsed, adsSeconds) : 0;
}
Snapshot snapshot() {
    auto world = shooter::worldToken();
    if (!world) return {};
    std::lock_guard lock(publishMutex);
    return published.world == world ? published : Snapshot{};
}
std::optional<float> worldRenderFov() {
    auto state=snapshot();
    std::lock_guard lock(cameraMutex);
    if (!state.world || state.world!=cameraWorld || state.client!=fovClient || state.gun!=fovGun
        || state.resources!=cameraResources || state.resetSerial!=cameraResetSerial || !fovAt) return {};
    return lastRenderedFov;
}
void clear() {
    // clear() may run after teardown: never send into a retired world; server cleanup
    // covers disconnect/world stop. Active-session selection/life changes publish releases above.
    shootSprintIntent = {};
    sprintInput = sprintPlayerOwner = 0;
    sprintBlocked=false;
    crawlTickBlocked=false;
    sprintSenderOwner=0;
    rawSprintFiltered=authSprintFiltered=actionSprintFiltered=0;
    nativeResumeOffered=0;
    resetPhysical();
    swallowed = false;
    togglePresses = 0;
    focusReset = false;
    target = toggled = tickValid = false;
    toggleHandoffPending = false;
    loggedFull = false;
    previous = current = 0;
    lastTick.reset(); lastFrame.reset();
    view.reset();
    { std::lock_guard lock(publishMutex); published = {}; predictedZoom.reset(); }
    { std::lock_guard lock(cameraMutex); cameraWorld = 0; fovAt.reset(); worldFov.reset();
        lastRenderedFov.reset(); fovClient=0; fovGun.reset(); }
}
void applyInteractConfig(model::config::ClientConfig const& cfg, model::config::ServerGameplayConfig const& srv) {
    gun::interact::InteractConfig interactCfg;
    if (cfg.interactKey == "Disabled") {
        interactCfg.enabled = false;
        interactCfg.key = {'O', 0};
    } else if (auto parsed = gun::interact::parseInteractKey(cfg.interactKey)) {
        interactCfg.enabled = true;
        interactCfg.key = *parsed;
    }
    interactCfg.disableHudText = cfg.disableInteractHudText;
    interactCfg.whitelistBlocks = srv.interactKeyWhitelistBlocks;
    interactCfg.blacklistBlocks = srv.interactKeyBlacklistBlocks;
    interactCfg.whitelistEntities = srv.interactKeyWhitelistEntities;
    interactCfg.blacklistEntities = srv.interactKeyBlacklistEntities;
    shooter::configureInteract(interactCfg);
}
void applyClientAimConfig(model::config::ClientConfig const& cfg) {
    holdToAimAtomic.store(cfg.holdToAim, std::memory_order_relaxed);
    float const sd = (std::isfinite(static_cast<float>(cfg.screenDistanceCoefficient)) && cfg.screenDistanceCoefficient >= 0.0)
        ? static_cast<float>(cfg.screenDistanceCoefficient) : 1.33f;
    float const sm = std::isfinite(static_cast<float>(cfg.zoomSensitivityBaseMultiplier))
        ? std::clamp(static_cast<float>(cfg.zoomSensitivityBaseMultiplier), 0.f, 2.f) : 1.f;
    screenDistanceAtomic.store(sd, std::memory_order_relaxed);
    sensitivityMultiplierAtomic.store(sm, std::memory_order_relaxed);

    auto unloadBinding = gun::unload::parseKey(cfg.unloadKey).value_or(gun::unload::KeyBinding{});
    shooter::configureUnloadKey(unloadBinding.text());

    auto meleeParsed = gun::melee::parseConfigurableBinding(cfg.meleeKey);
    auto meleeSelected = meleeParsed.value_or(gun::melee::Binding{});
    if (meleeSelected.enabled && meleeSelected.key.key == unloadBinding.key && meleeSelected.key.modifiers == unloadBinding.modifiers) {
        meleeSelected.enabled = false;
    }
    shooter::configureMeleeKey(meleeSelected.text());

    applyInteractConfig(cfg, config::activeServerConfig());
}

void enable() {
    clear();
    auto& mod = TaczMod::getInstance();
    applyClientAimConfig(config::clientConfig());
    aimConfigListenerId = config::addClientListener(applyClientAimConfig);
    aimServerConfigListenerId = config::addServerListener([](model::config::ServerGameplayConfig const& srv) {
        applyInteractConfig(config::clientConfig(), srv);
    });

    fovHooked = AimFovHook::hook() == 0;
    turnHooked = AimSensitivityHook::hook() == 0;
    focusHooked = AimFocusHook::hook() == 0;
    sprintHooked = AimSprintState::hook() == 0;
    inputHooked = AimSprintInput::hook() == 0;
    rawHooked = AimSprintRaw::hook() == 0;
    packetHooked = AimSprintPacket::hook() == 0;
    crawlprobe::installed(inputHooked,rawHooked,packetHooked);
    mod.getSelf().getLogger().info("[ads-input] sprintState/input/raw/packetHooks={}/{}/{}/{} MDV={} zoomSensitivity={}",
        sprintHooked, inputHooked, rawHooked, packetHooked,
        screenDistanceAtomic.load(std::memory_order_relaxed),
        sensitivityMultiplierAtomic.load(std::memory_order_relaxed));
    auto const srvCfg = config::activeServerConfig();
    mod.getSelf().getLogger().info("[crawl-pitch] mouse limits up={} down={} degrees",
        srvCfg.crawlMaxUpAngle, srvCfg.crawlMaxDownAngle);
    mod.getSelf().getLogger().info("[ads] holdToAim={} worldFovHook={} sensitivityHook={} focusHook={}",
        holdToAimAtomic.load(std::memory_order_relaxed), fovHooked, turnHooked, focusHooked);
}
void disable() {
    if (aimConfigListenerId) {
        config::removeClientListener(aimConfigListenerId);
        aimConfigListenerId = 0;
    }
    if (aimServerConfigListenerId) {
        config::removeServerListener(aimServerConfigListenerId);
        aimServerConfigListenerId = 0;
    }
    if (packetHooked) AimSprintPacket::unhook();
    if (rawHooked) AimSprintRaw::unhook();
    packetHooked=rawHooked=false;
    if (inputHooked) AimSprintInput::unhook();
    if (sprintHooked) AimSprintState::unhook();
    inputHooked = sprintHooked = false;
    if (fovHooked) AimFovHook::unhook();
    if (turnHooked) AimSensitivityHook::unhook();
    if (focusHooked) AimFocusHook::unhook();
    fovHooked = turnHooked = focusHooked = false;
    clear();
}
} // namespace tacz::client::aim
