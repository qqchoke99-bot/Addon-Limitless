#include "client/animation/GunAnimation.h"

#include <chrono>
#include <cmath>
#include <map>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>
#include <random>
#include <set>

#include "ll/api/io/Logger.h"
#include "mc/deps/core/utility/optional_ref.h"
#include "ll/api/service/TargetedBedrock.h"

#include "mc/client/game/ClientInstance.h"
#include "mc/client/options/IOptionRegistry.h"
#include "mc/client/player/LocalPlayer.h"
#include "mc/deps/nbt/CompoundTag.h"
#include "mc/deps/nbt/CompoundTagVariant.h"
#include "mc/entity/components/MoveInputComponent.h"
#include "mc/world/actor/provider/ActorMovement.h"
#include "mc/world/item/ItemStack.h"

#include "client/gameplay/ClientShooter.h"
#include "client/gameplay/ClientAim.h"
#include "client/sound/GunSound.h"
#include "lua/AnimationStateMachine.h"
#include "gun/DrawRules.h"
#include "gun/LaserColor.h"
#include "gun/SlotAdapters.h"
#include "model/WalkDistance.h"
#include "model/FunctionalBones.h"
#include "model/AttachmentRenderState.h"
#include "pack/GunPackParser.h"
#include "debug/RenderDebug.h"
#include "mod/TaczMod.h"
#include "nbt/AmmoItem.h"
#include "nbt/InventoryAmmo.h"
#include "nbt/GunItem.h"
#include "pack/GunAnimations.h"
#include "pack/AttachmentEffects.h"

namespace tacz::client::anim {
namespace {
using Clock = std::chrono::steady_clock;
double nowSeconds() { return std::chrono::duration<double>(Clock::now().time_since_epoch()).count(); }
int64_t timestamp() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}
ll::io::Logger& logger() { return TaczMod::getInstance().getSelf().getLogger(); }

struct Session {
    // Animation owns DATA, not an engine ItemStack/ItemRegistry/slot reference. Native
    // ItemStack's copy ctor resolves the thread-local registry, which is out of scope
    // after MinecraftGame::update returns (0.3.7 world-join crash).
    std::optional<nbt::GunItemState> itemState;
    std::unique_ptr<CompoundTag> itemNbt;
    pack::RenderAttachments attachments{};
    pack::RenderAttachments slotAdapters{};
    std::optional<int> gunLaserColor;
    std::array<std::optional<int>, gun::RenderAttachmentSlots> attachmentLaserColors{};
    uint64_t attachmentGeneration=0;
    lua::AnimationContext context;
    std::shared_ptr<pack::GunPackRegistry const> packs;
    pack::GunEntry const* entry = nullptr;
    animation::AnimationFile const* clips = nullptr;
    std::unique_ptr<lua::AnimationStateMachine> machine;
    bool loggedHidden = false;
    int dimension=0;
    uintptr_t renderClient = 0;
    uintptr_t posePlayer = 0;
    uint64_t poseWorld = 0;
    bool cameraAllowed = false;
    float cameraZoom = 1;
    int scopeZoomNumber = 0;
    int ammoCount = 0;
    std::string measuredTrack;
    double measuredPhase = 0, measuredAt = 0;
    float measuredWalk = 0;
    double measuredCycles = 0, measuredSeconds = 0;
};

// VM/cache belong exclusively to the client frame thread. Packets only enqueue requests;
// the renderer reads immutable published poses under the snapshot lock.
std::map<pack::ResourceId, animation::AnimationFile> cache;
uint64_t cacheGeneration = 0;
std::optional<pack::ResourceId> currentGun;
gun::HandSwitch hand;
animation::WalkDistance walk;
struct MovementSample {
    double distance;
    float native;
    std::string input;
    uint64_t world;
};
std::vector<MovementSample> movementSamples;
std::mutex movementMutex;
std::optional<glm::dvec2> lastPosition;
float previousNative = 0;
uint64_t movementWorld = 0;
double diagnosticDistance = 0;
float diagnosticNative = 0;
unsigned diagnosticTicks = 0;
double diagnosticStart = 0;
std::unique_ptr<Session> session;
std::mutex mutex;
Snapshot published;
std::optional<pack::ResourceId> publishedGun;
model::shell::Mailbox shellMailbox;
model::shell::DiagnosticBudget shellDiagnostics;
model::muzzle::Mailbox muzzleMailbox;
std::vector<int64_t> worldMuzzleShots, firstPersonMuzzleShots;
model::shell::DiagnosticBudget muzzleDiagnostics;
uint64_t muzzleSerial=0;
uint64_t shellEpoch=1;
std::optional<int> shellDimension;
std::set<pack::ResourceId> missingShellSettings,missingShellLocators;
void resetShells() {
    std::lock_guard lock(mutex);
    ++shellEpoch; shellMailbox.clear();
    shellDiagnostics={};
    muzzleMailbox.clear(); muzzleDiagnostics={};
    worldMuzzleShots.clear();
    firstPersonMuzzleShots.clear();
}

nlohmann::json readNbt(std::vector<std::string> const& path, std::string const& key, int mode) {
    return nbt::readNbt(session ? session->itemNbt.get() : nullptr, path, key, mode);
}

void refresh() {
    if (!session || !session->entry) return;
    auto client = ll::service::getClientInstance();
    auto player = client ? client->getLocalPlayer() : nullptr;
    if (!player) return;
    int dimension=static_cast<int>(player->getDimensionId());
    if (shellDimension && *shellDimension!=dimension) resetShells();
    shellDimension=dimension;
    session->dimension=dimension;
    auto gun = hand.puttingAway ? session->itemState : nbt::readGun(player->getSelectedItem());
    if (!gun || gun->gunId != currentGun) return;
    session->renderClient = reinterpret_cast<uintptr_t>(static_cast<IClientInstance*>(&*client));
    session->cameraAllowed = client->getScreenName().starts_with("hud_screen") && player->isAlive() && !player->isSpectator();
    if (session->entry->index.display) {
        auto const* display = TaczMod::getInstance().gunPacks().gunDisplay(*session->entry->index.display);
        session->cameraZoom = gun::scopeView(pack::installedScope(TaczMod::getInstance().gunPacks(),session->entry->data,gun->attachments),
            display ? display->ironZoom : 1.f,display ? display->zoomModelFov : 70.f, gun->scopeZoomNumber).zoom;
    }
    session->scopeZoomNumber = gun->scopeZoomNumber;
    auto& c = session->context;
    auto const& data = session->entry->data;
    c.allowedAttachmentTypes = &data.allowAttachmentTypes;
    auto heat = gun->heat.value_or(gun::HeatState{});
    if (!hand.puttingAway) heat = shooter::syncedHeat(gun->gunId, player->getSelectedItemSlot(), heat);
    c.overHeat = data.heat && heat.locked;
    c.heatProgress = data.heat ? gun::heatProgress(*data.heat, heat.amount) : 0.f;
    c.ammo = gun->ammo;
    if (data.reload.type == pack::FeedType::Inventory)
        c.ammo = nbt::gunReserve(*player, *gun, data, !player->isCreative());
    c.barrel = data.bolt != pack::Bolt::OpenBolt && gun->barrel;
    session->ammoCount = c.ammo + (c.barrel ? 1 : 0);
    c.maxAmmo = nbt::maxAmmoCount(*gun,data);
    c.magExtent = nbt::magazineLevel(*gun,data);
    c.ammoToConsume = player->isCreative() || data.reload.infinite || nbt::gunReserve(*player, *gun, data, true) > 0;
    if (!hand.puttingAway) {
        session->itemState = gun;
        auto const& tag = player->getSelectedItem().mUserData;
        gun::NbtReader read = [&](auto const& path, auto const& key, int mode) { return nbt::readNbt(tag.get(), path, key, mode); };
        session->gunLaserColor = gun::laser::stored(read, "");
        // Compare the attachment and adapter compounds against our immutable snapshot.
        // Native inventory writes can replace user data even when only ammo changes.
        auto const& packs=TaczMod::getInstance().gunPacks();
        auto generation=packs.generation();
        auto previous=session->itemNbt.get();
        auto compoundChanged=[&](std::string const& key) {
            bool before=previous && previous->contains(key,Tag::Compound);
            bool after=tag && tag->contains(key,Tag::Compound);
            return before!=after || (before && !(*previous)[key].get<CompoundTag>().equals((*tag)[key].get<CompoundTag>()));
        };
        bool changed=session->attachmentGeneration!=generation || compoundChanged(std::string(gun::adapter::StoreKey));
        for (size_t i=0;!changed && i<gun::RenderAttachmentSlots;++i) {
            changed=compoundChanged("Attachment"+std::string(gun::AttachmentTypes[i].constant));
        }
        if (changed) {
            auto installed=gun::readInstalledAttachments(&data.allowAttachmentTypes,read);
            session->attachments=pack::resolveRenderAttachments(packs,data,installed);
            session->slotAdapters={};
            auto gunId=gun->gunId.toString();
            static std::set<std::string> warned;
            for (size_t i=0;i<installed.size();++i) {
                auto slotType=gun::AttachmentTypes[i].constant;
                session->attachmentLaserColors[i] = session->attachments[i]
                    ? gun::laser::stored(read, slotType) : std::nullopt;
                if (session->attachments[i]) {
                    auto effective=gun::adapter::effective(gunId,slotType,session->attachments[i]->toString(),
                        read,packs.ruleTags(),packs.adapterRules());
                    auto id=effective ? pack::ResourceId::parse(*effective) : std::nullopt;
                    if (id && packs.slotAdapter(*id)) session->slotAdapters[i]=std::move(id);
                }
                if (!installed[i].empty() && !session->attachments[i] && warned.insert(installed[i]).second)
                    logger().warn("[attachment-unavailable] id={} unknown or wrong slot; retaining default geometry (once)",installed[i]);
            }
            session->attachmentGeneration=generation;
        }
        session->itemNbt = tag ? tag->clone() : nullptr;
        auto timing = shooter::animationTiming();
        c.fireMode = timing.fireMode;
        c.charging = timing.charging;
        c.chargeProgress = timing.chargeProgress;
        c.maxCharge = timing.maxCharge;
        c.chargeThreshold = timing.chargeThreshold;
        c.shootInterval = timing.interval;
        c.shootCooldown = timing.cooldown;
        c.lastShootTimestamp = timing.lastShootTimestamp;
        c.reloadState = static_cast<int>(shooter::reloadState());
    }
    c.timestamp = timestamp();
    if (hand.puttingAway) { c.charging = false; c.chargeProgress = 0; }
    auto aiming = aim::snapshot();
    c.aiming = !hand.puttingAway && aiming.gun == currentGun && aiming.aiming;
    c.aimingProgress = !hand.puttingAway && aiming.gun == currentGun ? aiming.progress : 0;
    c.putAwayTime = data.putAwayTime;
    c.partialTicks = client->getFrameAlpha();
    c.crouching = player->isSneaking();
    c.canSlide = data.canSlide;
    c.crawling = gun::nativeCrawl(player->isCrawling(), player->isSwimming());
    session->posePlayer = reinterpret_cast<uintptr_t>(player);
    session->poseWorld = shooter::worldToken();
    c.movingSlowly = c.crouching || c.crawling;
    c.sprinting = player->isSprinting();
    c.onGround = player->isOnGround();
    auto& entity = player->getEntityContext();
    c.walkDist = walk.predicted(c.partialTicks);
    c.inputUp = c.inputDown = c.inputLeft = c.inputRight = c.inputJumping = false;
    c.inputAvailable = false;
    c.moveMagnitude = 0;
    if (auto move = entity.tryGetComponent<MoveInputComponent>()) {
        c.inputAvailable = true;
        auto const& movement = move->mMove.get();
        c.moveMagnitude = std::sqrt(movement.x * movement.x + movement.y * movement.y);
        auto const& raw = move->mRawInputState.get();
        auto flag = [&](MoveInputState::Flag f) { return raw.mFlagValues->test(static_cast<size_t>(f)); };
        c.inputUp = flag(MoveInputState::Flag::Up) || flag(MoveInputState::Flag::UpLeft) || flag(MoveInputState::Flag::UpRight);
        c.inputDown = flag(MoveInputState::Flag::Down) || flag(MoveInputState::Flag::DownLeft) || flag(MoveInputState::Flag::DownRight);
        c.inputLeft = flag(MoveInputState::Flag::Left) || flag(MoveInputState::Flag::UpLeft) || flag(MoveInputState::Flag::DownLeft);
        c.inputRight = flag(MoveInputState::Flag::Right) || flag(MoveInputState::Flag::UpRight) || flag(MoveInputState::Flag::DownRight);
        // Analogue stick/touch input has the same directional meaning as the digital flags.
        auto const& analog = raw.mAnalogMoveVector.get();
        if (!c.inputUp && !c.inputDown) { c.inputUp = analog.y > 0.01f; c.inputDown = analog.y < -0.01f; }
        if (!c.inputLeft && !c.inputRight) { c.inputLeft = analog.x > 0.01f; c.inputRight = analog.x < -0.01f; }
        c.inputJumping = flag(MoveInputState::Flag::JumpDown) || flag(MoveInputState::Flag::JumpInputCurrentlyDown);
    }
}

void playSounds(std::string const& name, double from, double to) {
    if (!session || !session->clips || from == to) return;
    auto it = session->clips->find(name);
    if (it == session->clips->end() || it->second.sounds.empty()) return;
    auto const& keys = it->second.sounds;
    // ObjectAnimationSoundChannel.computeIndex includes an exact lower boundary too.
    auto range = [&](double a, double b) {
        for (auto const& key : keys) if (key.time >= a && key.time <= b) sound::play(key.sound, 1.f, 1.f, sound::Category::HighFrequency);
    };
    if (from > to && from <= keys.back().time) {
        range(0, to);
        to = keys.back().time;
    }
    range(from, to);
}

void trigger(std::string const& input) {
    if (!session || !session->machine || hand.puttingAway) return;
    refresh();
    session->machine->setTime(nowSeconds());
    session->machine->trigger(input);
}
} // namespace

void reveal() {
    sound::stopTemporary(); // AnimateGeoItemRenderer.triggerDraw:372
    session.reset();
    currentGun = hand.visible.gun;
    auto const& gun = currentGun;
    if (!gun) return;
    auto packsPtr = TaczMod::getInstance().gunPacksSnapshot();
    auto const& packs = *packsPtr;
    if (cacheGeneration != packs.generation()) {
        cache.clear();
        missingShellSettings.clear();
        missingShellLocators.clear();
        cacheGeneration = packs.generation();
    }
    auto entry = packs.gun(*gun);
    if (!entry || !entry->index.display) return;
    auto display = packs.gunDisplay(*entry->index.display);
    if (!display) return;
    auto [it, inserted] = cache.try_emplace(*entry->index.display);
    if (inserted) it->second = pack::loadGunAnimations(packs, *display, [](auto const& msg) { logger().warn("{}", msg); });
    session = std::make_unique<Session>();
    session->packs = std::move(packsPtr);
    session->entry = entry;
    session->clips = &it->second;
    session->context.params = display->stateMachineParam;
    session->context.adjustShootInterval = shooter::adjustShootInterval;
    session->context.print = [](auto const& message) { logger().debug("{}", message); };
    session->context.readNbt = readNbt;
    refresh();
    auto script = display->stateMachine.value_or(pack::ResourceId{"tacz", "default_state_machine"});
    session->machine = std::make_unique<lua::AnimationStateMachine>(
        packs, *session->clips, script, session->context,
        [](auto const& msg) { logger().warn("{}", msg); }, playSounds
    );
    // Listener recovery and contiguous shell windows use the same CPU geometry.
    size_t shellWindows=0;
    try {
        if (display->model) if (auto text = packs.readFile(pack::assetPath(*display->model,"geo_models",".json"),pack::ResourceLookup::Direct)) {
            auto geometry = model::parseGeoModel(pack::parseJsonText(*text));
            session->machine->controller().setInitialPose(model::functionalInitialPose(geometry));
            shellWindows=model::shell::windows(geometry).size();
        }
    } catch (std::exception const& e) { logger().warn("[anim] functional-bone recovery defaults unavailable: {}",e.what()); }
    // The Lua call, not a shot/pellet observer, timestamps and samples each shell.
    session->context.emitShell=[settings=display->shell,shellWindows,gun=*gun](int window) {
        if (hand.puttingAway) return; // selected-item switch already invalidated this model's effects
        int64_t at=timestamp();
        std::lock_guard lock(mutex);
        bool diagnostic=shellDiagnostics.take(shooter::worldToken(),at);
        if (!settings || !model::shell::valid(*settings)) {
            if (missingShellSettings.insert(gun).second) logger().info("[shell-unavailable] gun={} missing/invalid display shell settings",gun.toString());
            if (diagnostic) logger().info("[shell-request] gun={} locator={} origin=unresolved lifetime=unavailable status=no-settings",gun.toString(),window);
            return;
        }
        static std::mt19937_64 rng{std::random_device{}()}; // animation-frame thread only
        static std::uniform_real_distribution<double> unit(0.,1.);
        auto offset=model::shell::randomOffset(*settings,{unit(rng),unit(rng),unit(rng)});
        at=timestamp(); // Java samples all three random components before timestamping
        model::shell::Request request{window,at,offset,diagnostic};
        if (diagnostic) logger().info("[shell-request] gun={} locator={} requestMs={} lifetimeMs={} origin=awaiting-first-visible-render",
            gun.toString(),window ? "shell_"+std::to_string(window) : "shell",at,model::shell::lifetime(*settings));
        if (!shellMailbox.push(request,shellWindows) && missingShellLocators.insert(gun).second) {
            logger().info("[shell-unavailable] gun={} missing shell locator index={}",gun.toString(),window);
        }
    };
    session->machine->initialize(nowSeconds());
    session->machine->trigger("draw");
    if (auto client = ll::service::getClientInstance(); !client || !client->getLocalPlayer() || !client->getLocalPlayer()->isSilent()) {
        auto displayId = session->itemState ? session->itemState->displayId : std::nullopt;
        sound::playGunSound(*gun, displayId, "draw", 1.f, 1.f, true);
    }
    logger().info("[anim] {}: Lua {}, {} clips", gun->toString(), script.toString(), session->clips->size());
}

bool held(std::optional<pack::ResourceId> const& gun, int slot) {
    if (slot < 0) { if (session || currentGun) clear(); return false; }
    auto const& packs = TaczMod::getInstance().gunPacks();
    if (cacheGeneration && cacheGeneration != packs.generation()) clear();
    auto next = gun ? packs.gun(*gun) : nullptr;
    auto selection = gun::HandSelection{gun, slot};
    bool changed = selection != hand.selected;
    if (changed) resetShells();
    auto now = static_cast<int64_t>(nowSeconds() * 1000);
    auto event = hand.select(selection, now,
        session ? gun::animationMillis(session->entry->data.putAwayTime) : 0,
        next ? gun::animationMillis(next->data.drawTime) : 0);
    if (event == gun::HandSwitch::Event::PutAway) {
        sound::stopTemporary(); // LocalPlayerDraw:84 / renderer.triggerPutAway:382
        std::optional<pack::ResourceId> oldDisplayId;
        if (session && session->machine) {
            refresh(); // uses the immutable old item, not the incoming selected slot
            if (session->itemState) oldDisplayId = session->itemState->displayId;
            session->machine->setTime(nowSeconds());
            session->machine->trigger("put_away");
            session->machine->exit(); // controller continues updating after states exit
        }
        if (currentGun) {
            if (auto client = ll::service::getClientInstance(); !client || !client->getLocalPlayer() || !client->getLocalPlayer()->isSilent()) {
                sound::playGunSound(*currentGun, oldDisplayId, "put_away", 1.f, 1.f, true);
            }
        }
        logger().info("[hand] put-away {}: {} ms + 50 ms guard; vanilla hidden",
            currentGun ? currentGun->toString() : "none", hand.putAwayEnd - now);
    }
    if (hand.advance(now) == gun::HandSwitch::Event::Reveal || event == gun::HandSwitch::Event::Reveal) {
        reveal();
        logger().info("[hand] reveal {} slot {}; draw {} ms", gun ? gun->toString() : "vanilla", slot,
            next ? gun::animationMillis(next->data.drawTime) : 0);
    }
    if (!changed) refresh();
    return changed;
}

void update() {
    auto world = shooter::worldToken();
    if (!world) return;
    if (cacheGeneration && cacheGeneration != TaczMod::getInstance().gunPacks().generation()) clear();
    animation::Pose pose;
    if (session) {
        refresh();
        auto now = nowSeconds();
        pose = session->machine->update(now);
        auto& controller = session->machine->controller();
        auto track = controller.info(controller.getTrack(2, 0));
        auto clip = session->clips->find(track.name);
        if (!hand.puttingAway && !track.transitioning && !track.stopped && clip != session->clips->end()
            && clip->second.duration > 0 && (track.name == "run" || track.name.starts_with("walk_"))) {
            double phase = track.progress / clip->second.duration;
            if (session->measuredTrack == track.name) {
                double delta = phase - session->measuredPhase;
                // Unwrap using displacement, allowing multiple complete cycles at low FPS.
                delta += std::round((session->context.walkDist - session->measuredWalk) / 2 - delta);
                session->measuredCycles += delta;
                session->measuredSeconds += now - session->measuredAt;
            }
            session->measuredTrack = track.name;
            session->measuredPhase = phase;
            session->measuredWalk = session->context.walkDist;
            session->measuredAt = now;
        } else session->measuredTrack.clear();
        auto& c = session->context;
        if (c.hideCrossHair != session->loggedHidden) {
            logger().info("[anim] shouldHideCrossHair={}", c.hideCrossHair);
            session->loggedHidden = c.hideCrossHair;
        }
    }
    std::lock_guard lock(mutex);
    ++published.frame;
    published.shellEpoch=shellEpoch;
    published.dimension=session ? session->dimension : 0;
    published.hideCrosshair = session && session->context.hideCrossHair;
    published.client = session ? session->renderClient : 0;
    published.cameraAllowed = session && session->cameraAllowed;
    published.cameraAim = session ? session->context.aimingProgress : 0;
    published.cameraZoom = session ? session->cameraZoom : 1;
    published.scopeZoomNumber = session ? session->scopeZoomNumber : 0;
    published.ammoCount = session ? session->ammoCount : 0;
    published.muzzleFlashScale=session && session->itemState
        ? pack::attachmentFlashScale(TaczMod::getInstance().gunPacks(),session->entry->data,session->itemState->attachments) : 1.f;
    if (debug::freezePose && currentGun == publishedGun && published.world == world) return;
    // Colour changes do not invalidate the gun's geometry or animated bone frame.
    published.gunLaserColor = session ? session->gunLaserColor : std::nullopt;
    published.attachmentLaserColors = session ? session->attachmentLaserColors : decltype(published.attachmentLaserColors){};
    model::GunRenderState renderState;
    pack::RenderAttachments attachments{};
    pack::RenderAttachments slotAdapters{};
    if (session) {
        renderState.bulletInBarrel=session->context.barrel;
        renderState.ammoCount=session->context.ammo;
        renderState.extendedMagLevel=session->context.magExtent;
        renderState.additionalMagazine=model::additionalMagazineKeyed(pose);
        attachments=session->attachments;
        slotAdapters=session->slotAdapters;
        model::applyAttachmentRenderState(renderState,TaczMod::getInstance().gunPacks(),attachments);
    }
    if (pose != published.pose || renderState != published.renderState || attachments != published.attachments
        || slotAdapters != published.slotAdapters || currentGun != publishedGun || hand.puttingAway != published.puttingAway || published.world != world) {
        published.world = world;
        published.gun = currentGun;
        published.puttingAway = hand.puttingAway;
        published.pose = std::move(pose);
        published.renderState=renderState;
        published.attachments=std::move(attachments);
        published.slotAdapters=std::move(slotAdapters);
        ++published.revision;
        publishedGun = currentGun;
    }
}

void shoot() { trigger("shoot"); }
void bolt() { trigger("blot"); } // Java GunAnimationConstant.INPUT_BOLT (intentional spelling)
bool hasStateMachine() { return session && session->machine; }
void reload() { trigger("reload"); }
void cancelReload() { trigger("cancel_reload"); }
void inspect() { trigger("inspect"); }
void interruptInspect() { trigger("inspect_break_out"); }
void fireSelect() { trigger("fire_select"); }
void meleeStart(gun::melee::Source source,bool stock) {
    // Java INPUT_BAYONET_*; only the gun-body (Default) source exists until M5.
    trigger(source==gun::melee::Source::Muzzle ? "bayonet_muzzle" : stock ? "bayonet_stock" : "bayonet_push");
}
void meleeAction(bool accepted,gun::melee::Source source,uint64_t sequence) {
    // Minimal M3 event seam. Inspect exits only after authority accepts;
    // bayonet_* animation and melee_* sounds belong to M4.
    (void)source; (void)sequence;
    if (accepted) interruptInspect();
}
void movementTick() {
    std::vector<MovementSample> samples;
    { std::lock_guard lock(movementMutex); samples.swap(movementSamples); }
    // Consume each tick's displacement, not N copies of the last frame's sample.
    for (auto const& sample : samples) {
        if (sample.world != shooter::worldToken()) continue;
        walk.tick(sample.distance);
        diagnosticDistance += sample.distance;
        diagnosticNative += sample.native;
        ++diagnosticTicks;
        refresh();
        if (session && !hand.puttingAway) {
            session->machine->setTime(nowSeconds());
            session->machine->trigger(sample.input);
        }
    }
    auto now = nowSeconds();
    if (!diagnosticStart) diagnosticStart = now;
    if (now - diagnosticStart >= 1 && diagnosticTicks) {
        double elapsed = now - diagnosticStart;
        if (session && diagnosticDistance > .01) logger().info(
            "[walk-rate] {} speed={:.3f} blocks/s ticks={} javaDelta={:.5f}/tick nativeDelta={:.5f}/tick distancePhase={:.4f} controllerRate={:.4f} cycles/s sampled={:.2f}s",
            session->context.sprinting ? "run" : "walk", diagnosticDistance / elapsed, diagnosticTicks,
            diagnosticDistance * .6 / diagnosticTicks, diagnosticNative / diagnosticTicks, diagnosticDistance * .3 / elapsed,
            session->measuredSeconds > 0 ? session->measuredCycles / session->measuredSeconds : 0, session->measuredSeconds);
        if (session) session->measuredCycles = session->measuredSeconds = 0;
        diagnosticStart = now;
        diagnosticTicks = 0;
        diagnosticDistance = diagnosticNative = 0;
    }
}

void captureMovementTick() {
    auto world = shooter::worldToken();
    if (!world) return;
    auto client = ll::service::getClientInstance();
    auto player = client ? client->getLocalPlayer() : nullptr;
    if (!player) return;
    auto const& pos = player->getPosition();
    glm::dvec2 position{pos.x, pos.z};
    auto native = ActorMovement::getPredictedWalkDist(player->getEntityContext(), 0);
    // Capture the classification on this tick too, rather than replaying the last frame's
    // input N times. No Lua is called from the tick callback.
    lua::AnimationContext movement;
    movement.sprinting = player->isSprinting();
    movement.crawling = gun::nativeCrawl(player->isCrawling(), player->isSwimming());
    movement.movingSlowly = player->isSneaking() || movement.crawling;
    if (auto move = player->getEntityContext().tryGetComponent<MoveInputComponent>()) {
        movement.inputAvailable = true;
        auto const& m = move->mMove.get();
        movement.moveMagnitude = std::hypot(m.x, m.y);
    }
    std::lock_guard lock(movementMutex);
    if (world != shooter::worldToken()) return;
    if (movementWorld != world) {
        movementSamples.clear();
        lastPosition.reset();
        movementWorld = world;
    }
    if (lastPosition) movementSamples.push_back({glm::length(position - *lastPosition), native - previousNative,
        std::string(lua::movementInput(movement)), world});
    lastPosition = position;
    previousNative = native;
}

bool actionsBlocked() { return hand.blocked(static_cast<int64_t>(nowSeconds() * 1000)); }
bool aimAllowed() { return currentGun && !hand.puttingAway && hand.visible == hand.selected; }
bool crawling(uint64_t world, uintptr_t client, uintptr_t player, pack::ResourceId const& gun) {
    return world && world == shooter::worldToken() && session && !hand.puttingAway
        && currentGun == gun && session->poseWorld == world && session->renderClient == client
        && session->posePlayer == player && session->context.crawling;
}

Snapshot snapshot() {
    std::lock_guard lock(mutex);
    return published.world && published.world == shooter::worldToken() ? published : Snapshot{};
}
std::optional<std::vector<model::shell::Request>> takeShellRequests(uint64_t world,uint64_t epoch) {
    std::lock_guard lock(mutex);
    if (!world || world!=shooter::worldToken() || epoch!=shellEpoch) return std::nullopt;
    return shellMailbox.take();
}
void discardShellRequests() {
    std::lock_guard lock(mutex);
    shellMailbox.clear(); muzzleMailbox.clear(); // resource reload invalidates both effects
    worldMuzzleShots.clear();
    firstPersonMuzzleShots.clear();
}
void armShellDiagnostics(int count) {
    std::lock_guard lock(mutex);
    shellDiagnostics.arm(shooter::worldToken(),count,timestamp());
}
uint64_t presentedShot(pack::ResourceId const& gun,uint64_t expectedEpoch) {
    if (!shooter::worldToken() || hand.puttingAway || currentGun!=gun) return 0;
    // Java timestamps first, then samples rotation; do not use the cadence/packet clock.
    auto at=timestamp();
    static std::mt19937_64 rng{std::random_device{}()}; // presentation/frame thread only
    static std::uniform_real_distribution<double> unit(0.,1.);
    float rotation=static_cast<float>(unit(rng)*360.);
    auto client = ll::service::getClientInstance();
    bool ownsClient = client && shooter::ownsClient(&*client);
    bool firstPerson = ownsClient && client->getOptions().getPlayerViewPerspective() == 0;
    std::lock_guard lock(mutex);
    if (expectedEpoch && expectedEpoch!=shellEpoch) return 0; // no old-dimension scheduled burst flash
    bool diagnostic=muzzleDiagnostics.take(shooter::worldToken(),at);
    model::muzzle::Request shot{++muzzleSerial,at,rotation,diagnostic};
    muzzleMailbox.event(model::muzzle::Mailbox::Event::Shot,shot); // Java's shared onShoot mark
    // Retain each burst round for the render pass active when the shot was fired.
    if (ownsClient) {
        constexpr size_t MaxPendingWorldShots = 32;
        auto& shots = firstPerson ? firstPersonMuzzleShots : worldMuzzleShots;
        if (shots.size() >= MaxPendingWorldShots) shots.erase(shots.begin());
        shots.push_back(at);
    }
    if (diagnostic) logger().info("[muzzle-request] gun={} serial={} triggerMs={} rotation={} origin=awaiting-first-render",
        gun.toString(),shot.serial,at,rotation);
    return shellEpoch;
}
bool effectScopeCurrent(uint64_t world,uint64_t epoch) {
    std::lock_guard lock(mutex);
    return world && world==shooter::worldToken() && epoch==shellEpoch;
}
std::optional<model::muzzle::Request> takeMuzzleRequest(uint64_t world,uint64_t epoch) {
    std::lock_guard lock(mutex);
    if (!world || world!=shooter::worldToken() || epoch!=shellEpoch) return {};
    return muzzleMailbox.take();
}
std::vector<int64_t> takeWorldMuzzleShots(uint64_t world, pack::ResourceId const& gun, bool firstPerson) {
    std::lock_guard lock(mutex);
    if (!world || world != shooter::worldToken() || published.world != world || published.shellEpoch != shellEpoch
        || published.puttingAway || published.gun != gun) return {};
    return std::exchange(firstPerson ? firstPersonMuzzleShots : worldMuzzleShots, {});
}
void armMuzzleDiagnostics(int count) {
    std::lock_guard lock(mutex);
    muzzleDiagnostics.arm(shooter::worldToken(),count,timestamp());
}
HudState hudState() {
    std::lock_guard lock(mutex);
    if (!published.world || published.world!=shooter::worldToken()) return {};
    return {published.world,published.client,published.gun,published.puttingAway,published.hideCrosshair};
}

void clear() {
    // No extra tmp-sound cancellation on cache/session disposal. Java's explicit
    // draw/put-away actions above stop tmp; world/disable cleanup stops all voices.
    session.reset();
    currentGun.reset();
    hand.clear();
    walk = {};
    {
        std::lock_guard lock(movementMutex);
        movementSamples.clear();
        lastPosition.reset();
        previousNative = 0;
        movementWorld = 0;
    }
    diagnosticStart = diagnosticDistance = diagnosticNative = 0;
    diagnosticTicks = 0;
    cache.clear();
    cacheGeneration = 0;
    std::lock_guard lock(mutex);
    ++shellEpoch; shellMailbox.clear(); shellDimension.reset();
    shellDiagnostics={};
    muzzleMailbox.clear(); muzzleDiagnostics={};
    worldMuzzleShots.clear();
    firstPersonMuzzleShots.clear();
    missingShellSettings.clear(); missingShellLocators.clear();
    published.pose.clear();
    published.gun.reset();
    published.puttingAway = false;
    published.world = 0;
    ++published.revision;
    publishedGun.reset();
}

} // namespace tacz::client::anim
