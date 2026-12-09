#include "client/render/SkinTextureSource.h"
#include "client/render/SkinBindingSnapshot.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <mutex>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>
#include <fmt/format.h>
#include "ll/api/io/Logger.h"
#include "ll/api/memory/Hook.h"
#include "ll/api/service/TargetedBedrock.h"
#include "mc/client/components/ClientSkin.h"
#include "mc/client/game/IClientInstance.h"
#include "mc/client/game/ClientInstance.h"
#include "mc/client/multiplayer/ClientLevel.h"
#include "mc/client/player/LocalPlayer.h"
#include "mc/deps/core/image/Image.h"
#include "mc/world/actor/player/PlayerListEntry.h"
#include "mc/world/level/Level.h"
#include "client/gameplay/ClientShooter.h"
#include "model/SkinThreadReport.h"
#include "mod/TaczMod.h"

namespace tacz::client::render {
namespace {
using Clock = std::chrono::steady_clock;
using namespace skinsnapshot;
using UpdateSkinSignature = void (ClientSkinInfoData::*)(SerializedSkinRef const&, mce::Image const*, mce::Image const*);
static_assert(std::is_same_v<decltype(&ClientSkinInfoData::$updateSkin), UpdateSkinSignature>);
static_assert(std::is_same_v<decltype(&ClientSkinInfoData::$dtor), void (ClientSkinInfoData::*)()>);
static_assert(sizeof(ClientSkin) == 384 && sizeof(ClientSkinInfoData) == 328);
static_assert(static_cast<unsigned>(mce::ImageFormat::RGBA8Unorm) == model::skinRgba8Format);
static_assert(static_cast<unsigned>(mce::ImageUsage::Data) == 2);
static_assert(static_cast<unsigned>(mce::AlphaUsage::Transparent) == 2);
static_assert(static_cast<unsigned>(SharedTypes::persona::ArmSizeType::Slim)
    == static_cast<unsigned>(model::SkinArmSize::Slim));
static_assert(static_cast<unsigned>(SharedTypes::persona::ArmSizeType::Wide)
    == static_cast<unsigned>(model::SkinArmSize::Wide));

std::mutex sourceMutex, observerDiagnosticMutex;
std::atomic<uint64_t> revision = 0;
std::atomic<unsigned> updatesInProgress = 0;
std::atomic<bool> observersReady = false;
std::atomic<uint64_t> diagnosticRequest = 0;
std::atomic<uint64_t> pixelUploads = 0, pixelReleases = 0, pixelUnloads = 0;
thread_local char const* pixelUploadReason = "await-upload";
bool hooked = false, lifetimeHooked = false, layoutHealthy = true;
bool metadataStrict = false;
std::string lastMetadataDiagnostic;
uint64_t lifetimeGeneration = 0, destructorCalls = 0, candidateRevocations = 0, clearGeneration = 0;
std::thread::id renderThread, lastUpdateThread;
uint64_t observedUpdates = 0;
int diagnosticRemaining = 0;
Clock::time_point diagnosticUntil, nextAutomaticLog;
std::string diagnosticKey, automaticKey;
std::weak_ptr<void> diagnosticOwner;
ClientSkinInfoData const* candidateInfo = nullptr;
uintptr_t candidatePlayer = 0;
uint64_t candidateWorld = 0;
uint64_t candidateGeneration = 0;

struct RenderEvaluationCache {
    model::SkinEvaluationCache policy;
    RenderSkinTexture result, unavailable;
    ClientSkinInfoData const* info = nullptr; // compare/read only under sourceMutex and matching revision
    SkinEvaluationMetrics metrics;
    uint64_t state = 1, snapshotState = 0, loggedState = 0, handledRequest = 0;
    RenderSkinTexture const* diagnosticSource = nullptr;
    char const* diagnosticReason = nullptr;
    uint64_t diagnosticWorld = 0, diagnosticRevision = 0;
    Clock::time_point nextDiagnosticCheck;
    std::string diagnosticText;
};
thread_local RenderEvaluationCache renderEvaluation;
double milliseconds(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}
bool sameDecision(RenderSkinTexture const& a, RenderSkinTexture const& b) {
    return a.fullId == b.fullId && a.geometry == b.geometry && a.reason == b.reason
        && a.width == b.width && a.height == b.height && a.slim == b.slim && a.armRaw == b.armRaw
        && a.strict == b.strict && a.metadataRead == b.metadataRead && a.storedMetadataRead == b.storedMetadataRead
        && a.metadata == b.metadata && a.storedMetadata == b.storedMetadata
        && a.metadataDecision == b.metadataDecision && a.storedMetadataDecision == b.storedMetadataDecision
        && a.pixels == b.pixels && a.pixelHash == b.pixelHash
        && a.pixelHeaderRead == b.pixelHeaderRead && a.pixelCopyOk == b.pixelCopyOk
        && a.associationDiagnostic == b.associationDiagnostic && a.storedPixels == b.storedPixels;
}

// Identity only: preserve page/SEH checks, but never retain or dereference the
// owner on a fallback hit. These two bounded reads are measured separately.
bool localIdentity(LocalPlayer const* player, model::SkinEvaluationKey& key) noexcept {
    if (!field(player, offsetof(Player, mSkin), key.skinRef)) return false;
    SharedHeader header{};
    if (key.skinRef && !field(reinterpret_cast<void const*>(key.skinRef),
        offsetof(SerializedSkinRef, mSkinImpl), header)) return false;
    key.owner = header.object; key.control = header.control;
    return true;
}

bool timedMetadata(Owner const& owner, Metadata& out) {
    auto start = Clock::now();
    auto ok = metadata(owner, out);
    renderEvaluation.metrics.metadataMs += milliseconds(start);
    return ok;
}

// A bounded callback catalog, not an ECS search. No native info is dereferenced
// until its retained serialized owner matches the current local player exactly.
// Entries are removed by update/dtor and mod disable. Resource clears revoke the
// selected candidate but retain observed live addresses so re-entry/reload does
// not depend on a redundant native updateSkin callback.
struct Observation {
    ClientSkinInfoData const* info;
    Owner owner;
    std::thread::id thread;
    uint64_t generation;
    std::string fullId;
};
std::vector<Observation> observations;

auto& logger() { return TaczMod::getInstance().getSelf().getLogger(); }
std::string metadataDiagnostic(model::SkinMetadataFields const& fields, bool read,
    model::SkinMetadataDecision decision) {
    ++renderEvaluation.metrics.formats;
    return fmt::format("read={} persona={} imagesEmpty={} piecesEmpty={} animationEmpty={} geometryEmpty={} mutableEmpty={} geometryType={} geometrySize={} mutableType={} mutableSize={} allowed={} relaxed={}",
        read, fields.persona, fields.imagesEmpty, fields.piecesEmpty, fields.animationEmpty,
        fields.geometryEmpty, fields.mutableEmpty, fields.geometryType, fields.geometrySize,
        fields.mutableType, fields.mutableSize, decision.allowed, model::skinMetadataRelaxation(decision));
}
void revokeCandidate() {
    if (!candidateInfo) return;
    ++candidateRevocations;
    candidateInfo = nullptr;
    candidatePlayer = 0; candidateWorld = 0;
    candidateGeneration = 0;
    ++lifetimeGeneration;
}
void forget(ClientSkinInfoData const* info) {
    if (candidateInfo == info) revokeCandidate();
    std::erase_if(observations, [info](auto const& item) { return item.info == info; });
}
void failLayout() {
    layoutHealthy = false;
    revokeCandidate();
    observations.clear();
}

LL_TYPE_INSTANCE_HOOK(ObserveClientSkinTexture, ll::memory::HookPriority::Normal, ClientSkinInfoData,
    &ClientSkinInfoData::$updateSkin, void, SerializedSkinRef const& skin,
    mce::Image const* image, mce::Image const* cape) {
    ++updatesInProgress; ++revision;
    uint64_t began = 0, generation = 0;
    {
        std::lock_guard lock(sourceMutex);
        forget(this); began = clearGeneration; generation = ++lifetimeGeneration;
        if (observersReady.load() && layoutHealthy) {
            if (observations.size() >= 128) failLayout();
            else observations.push_back({this, {}, std::this_thread::get_id(), generation});
        }
    }
    struct EndUpdate { ~EndUpdate() { ++revision; --updatesInProgress; } } endUpdate;
    {
        std::lock_guard lock(observerDiagnosticMutex);
        lastUpdateThread = std::this_thread::get_id(); ++observedUpdates;
    }
    origin(skin, image, cape);
    std::lock_guard lock(sourceMutex);
    if (!observersReady.load() || !layoutHealthy
        || !model::canPublishSkinObservation(hooked, lifetimeHooked, began, clearGeneration, false)) return;
    auto pending = std::find_if(observations.begin(), observations.end(), [&](auto const& item) {
        return item.info == this && item.generation == generation;
    });
    // An intervening dtor or recursive/newer update removes this exact ticket.
    if (pending == observations.end()) return;
    Owner retained;
    // The callback supplies a live ref; retain only after the bounded ABI probe.
    SharedHeader incoming{};
    if (!copy(&incoming, &skin.mSkinImpl, sizeof(incoming))) { failLayout(); return; }
    if (!incoming.object && !incoming.control) {
        // A native empty/clearing update is a normal withdrawal, not ABI failure.
        forget(this);
        return;
    }
    if (!owner(&skin, retained)) { failLayout(); return; }
    std::string updateId;
    if (!string(retained.get(), offsetof(SerializedSkinImpl, mFullId), updateId)) { failLayout(); return; }
    pending->owner = std::move(retained);
    pending->fullId = std::move(updateId);
}

LL_TYPE_INSTANCE_HOOK(ObserveClientSkinDestruction, ll::memory::HookPriority::Normal,
    ClientSkinInfoData, &ClientSkinInfoData::$dtor, void) {
    {
        std::lock_guard lock(sourceMutex);
        ++destructorCalls; ++lifetimeGeneration; ++revision;
        forget(this);
    }
    origin();
}

} // namespace

void armSkinDiagnostics(int count) {
    std::lock_guard lock(sourceMutex);
    diagnosticRemaining = std::clamp(count, 0, 64);
    diagnosticUntil = Clock::now() + std::chrono::seconds(30);
    diagnosticKey.clear(); diagnosticOwner.reset();
    ++diagnosticRequest;
    logger().info("[arm-skin] diag hooks update={} dtor={} ready={} selfcheck={} lifecycle={} candidateGeneration={} dtorCalls={} revocations={} observations={} vqIntercepts={} sehIntercepts={} snapshotRejects={} selected={}",
        hooked, lifetimeHooked, observersReady.load(), layoutHealthy, lifetimeGeneration,
        candidateGeneration, destructorCalls, candidateRevocations, observations.size(), queryIntercepts.load(), sehIntercepts.load(), snapshotRejects.load(), candidateInfo != nullptr);
    logger().info("[arm-skin] diag strict={} metadataSnapshot=last-render {}", metadataStrict,
        lastMetadataDiagnostic.empty() ? "unavailable (await owning render draw)" : lastMetadataDiagnostic);
    logger().info("[arm-skin] pixels counters uploadCount={} releaseCount={} unloadCount={} live={} engineHandle=unused",
        pixelUploads.load(), pixelReleases.load(), pixelUnloads.load(), pixelUploads.load() - pixelReleases.load());
}

void setSkinMetadataStrict(bool strict) {
    std::lock_guard lock(sourceMutex);
    metadataStrict = strict;
    ++revision;
    revokeCandidate();
    diagnosticKey.clear(); automaticKey.clear(); lastMetadataDiagnostic.clear();
    nextAutomaticLog = {};
    logger().info("[arm-skin] strict={} policy={}", strict, strict ? "json-empty-required" : "classic-json-relaxed");
}

bool diagnoseSkinThreads() {
    auto const world = shooter::worldToken();
    if (!world) return false;
    auto client = ll::service::getClientInstance();
    if (!client || !shooter::ownsClient(&*client)) return false;
    auto* level = client->getLevel();
    auto* player = client->getLocalPlayer();
    if (!level || !player) return false;

    auto const commandThread = std::this_thread::get_id();
    std::thread::id recordedRender, recordedUpdate;
    {
        std::lock_guard lock(sourceMutex);
        recordedRender = renderThread; // existing render observation; no new per-frame work
    }
    {
        std::lock_guard lock(observerDiagnosticMutex);
        recordedUpdate = lastUpdateThread; // global observer, possibly another player's skin
    }
    auto const hash = [](std::thread::id id) -> uint64_t {
        return id == std::thread::id{} ? 0 : std::hash<std::thread::id>{}(id);
    };
    auto const markers = [&](SerializedSkinRef const* ref) {
        model::SkinThreadMarkers result;
        result.renderObserved = recordedRender != std::thread::id{};
        if (!ref) return result;
        auto const& owner = ref->mSkinImpl;
        result.present = bool(owner);
        result.useCount = owner.use_count(); // reference only: sampling does not increment it
        if (!owner) return result;
        // Game ThreadOwner now only contains mObject. SDK thread fields are stale.
        // This command samples shared ownership only; /taczskin probe reads mObject.
        return result;
    };

    auto const* localRef = player->mSkin.get();
    auto const path1 = markers(localRef);
    // Virtual const access to the player list; no MCNAPI manager helper or entry copy.
    auto const& list = std::as_const(*level).getPlayerList();
    auto const entry = list.find(player->getUuid());
    bool const found = entry != list.end();
    auto const* listRef = found ? &entry->second.mSkin.get() : nullptr;
    auto const path2 = markers(listRef);
    bool const bothPresent = path1.present && path2.present;
    bool sameControlBlock = false, samePointer = false;
    if (bothPresent) {
        auto const& first = localRef->mSkinImpl;
        auto const& second = listRef->mSkinImpl;
        sameControlBlock = !first.owner_before(second) && !second.owner_before(first);
        samePointer = first.get() == second.get();
    }
    if (shooter::worldToken() != world) return false;
    TaczMod::getInstance().getSelf().getLogger().info(
        "[skin-thread] world={} commandThreadHash={} renderThreadHash={} renderObserved={} commandSameRender={} lastGlobalUpdateThreadHash={} updateObserved={} commandSameGlobalUpdate={} path1=[skinRefPresent={} {}] path2=[tableSize={} found={} {} sameControlBlock={} samePointer={} relation={}] metadataRead=0",
        world, hash(commandThread), hash(recordedRender), recordedRender != std::thread::id{},
        recordedRender != std::thread::id{} && commandThread == recordedRender,
        hash(recordedUpdate), recordedUpdate != std::thread::id{},
        recordedUpdate != std::thread::id{} && commandThread == recordedUpdate,
        localRef != nullptr, model::formatSkinThreadMarkers(path1), list.size(), found,
        model::formatSkinThreadMarkers(path2), sameControlBlock, samePointer,
        model::skinThreadOwnerRelation(bothPresent, sameControlBlock, samePointer));
    return true;
}

void clearSkinTextureSource() {
    std::lock_guard lock(sourceMutex);
    ++revision; ++clearGeneration; ++lifetimeGeneration; revokeCandidate(); renderThread = {};
    lastMetadataDiagnostic.clear();
    std::erase_if(observations, [](auto const& observed) { return !observed.owner; });
    // Keep the explicit diagnostic window alive across a resource/dimension clear.
    diagnosticKey.clear(); automaticKey.clear();
}

void enableSkinTextureSource() {
    if (hooked || lifetimeHooked) return;
    lifetimeHooked = ObserveClientSkinDestruction::hook() == 0;
    hooked = ObserveClientSkinTexture::hook() == 0;
    observersReady.store(hooked && lifetimeHooked);
    logger().info("[arm-skin] hooks update={} dtor={} ready={} sizeofClientSkin={} sizeofInfo={} reason={}",
        hooked, lifetimeHooked, observersReady.load(), sizeof(ClientSkin), sizeof(ClientSkinInfoData),
        observersReady.load() ? "layout-probe-pending" : "skin-lifetime-observer-unavailable");
    logger().info("[arm-skin] layout offsets infoSkin={} subclient={} texture={} dirty={} valid={} fullId={} geometry={} arm={} persona={} sharedPtrBytes={} threadFieldsRead=0",
        offsetof(ClientSkinInfoData, mSkin), offsetof(ClientSkinInfoData, mSubClientId),
        offsetof(ClientSkinInfoData, mSkinTexture), offsetof(ClientSkinInfoData, mIsDirty),
        offsetof(ClientSkinInfoData, mValid), offsetof(SerializedSkinImpl, mFullId),
        offsetof(SerializedSkinImpl, mDefaultGeometryName), offsetof(SerializedSkinImpl, mArmSizeType),
        offsetof(SerializedSkinImpl, mIsPersona), sizeof(SharedHeader));
}

void disableSkinTextureSource() {
    observersReady.store(false);
    if (hooked) ObserveClientSkinTexture::unhook();
    if (lifetimeHooked) ObserveClientSkinDestruction::unhook();
    std::lock_guard lock(sourceMutex);
    hooked = lifetimeHooked = false;
    ++revision; ++clearGeneration; revokeCandidate(); observations.clear(); renderThread = {};
    diagnosticRemaining = 0; diagnosticKey.clear(); automaticKey.clear();
    lastMetadataDiagnostic.clear();
}

// Must run under sourceMutex on the verified render thread. Headers and bytes
// are bounded protected snapshots; neither data nor deleter escapes this scope.
static void copySkinPixels(RenderSkinTexture& out, Owner const& owner) {
    ImageHeader header{}, after{};
    auto object = static_cast<void const*>(owner.get());
    auto offset = offsetof(SerializedSkinImpl, mSkinImage);
    if (!field(object, offset, header)) { out.reason = "pixels-header-unreadable"; return; }
    out.pixelHeaderRead = true;
    out.pixels = {header.format, header.width, header.height, header.depth, header.usage, header.alpha, header.bytes};
    if (auto reason = model::skinPixelRejection(out.pixels)) { out.reason = reason; return; }
    if (header.width != out.width || header.height != out.height) { out.reason = "pixels-size-changed"; return; }
    if (!model::addressRangeLooksValid(header.data, static_cast<size_t>(header.bytes))) {
        out.reason = "pixels-pointer-invalid"; return;
    }
    out.rgba.resize(static_cast<size_t>(header.bytes));
    ++renderEvaluation.metrics.pixelCopies;
    if (!skinmemory::copy(out.rgba.data(), reinterpret_cast<void const*>(header.data), out.rgba.size())) {
        out.rgba.clear(); out.reason = "pixels-data-unreadable"; return;
    }
    renderEvaluation.metrics.pixelBytes += out.rgba.size();
    if (!field(object, offset, after) || std::memcmp(&header, &after, sizeof(header))) {
        out.rgba.clear(); out.reason = "pixels-header-changed"; return;
    }
    out.pixelHash = model::skinPixelHash(out.rgba);
    out.pixelOwner = identity(owner);
    out.pixelCopyOk = true;
    out.reason = "pixels-ready";
}

static RenderSkinTexture evaluateRenderSkinTexture(IClientInstance& client, LocalPlayer& player) {
    RenderSkinTexture out;
    auto world = shooter::worldToken();
    if (!world || !shooter::ownsClient(&client) || client.getLocalPlayer() != &player) {
        out.reason = "inactive-or-other-player"; return out;
    }
    out.revision = revision.load();
    out.strict = metadataStrict;
    auto thread = std::this_thread::get_id();
    if (renderThread == std::thread::id{}) renderThread = thread;
    if (auto reason = model::skinBindingGate(observersReady.load(), layoutHealthy,
        updatesInProgress.load() != 0, renderThread == thread)) { out.reason = reason; return out; }
    out.ownerScope = "local"; out.ownerState = "protected-mobject";
    uintptr_t refAddress = 0;
    Owner localOwner;
    if (!field(&player, offsetof(Player, mSkin), refAddress)
        || !owner(reinterpret_cast<SerializedSkinRef const*>(refAddress), localOwner)) {
        out.reason = "local-owner-unreadable"; revokeCandidate(); return out;
    }
    Metadata local;
    if (!timedMetadata(localOwner, local)) { out.reason = "local-layout-selfcheck-failed"; failLayout(); return out; }
    out.fullId = local.id; out.geometry = local.geometry;
    out.armRaw = local.arm;
    out.width = local.width; out.height = local.height;
    out.pixels = local.image; out.pixelHeaderRead = true;
    out.metadata = local; out.metadataRead = true;
    out.metadataDecision = model::classicSkinMetadata(local, local.geometry, local.width, local.height, out.strict);
    out.widthSource = model::classicSkinWidthSource(local.geometry);
    out.slim = model::classicArmWidth(static_cast<model::SkinArmSize>(local.arm), local.geometry).value_or(false);
    if (!model::classicSkinTextureSize(local.width, local.height)) {
        out.width = local.width; out.height = local.height;
        out.reason = local.width == 64 && local.height == 32 ? "legacy-skin-default-arms" : "texture-layout-unsupported";
        revokeCandidate(); return out;
    }
    if (!out.metadataDecision.allowed) { out.reason = "nonclassic-or-animated-or-custom-geometry"; revokeCandidate(); return out; }
    Observation const* match = nullptr;
    auto localIdentity = identity(localOwner);
    for (auto const& observed : observations) {
        if (!model::skinBindingMatchesById(localIdentity, identity(observed.owner), local.id, observed.fullId)) continue;
        if (match) { out.reason = "skin-association-ambiguous"; revokeCandidate(); return out; }
        match = &observed;
    }
    if (!match) {
        out.reason = "skin-update-not-observed"; revokeCandidate();
        // One line per failed evaluation (already limited by the 500 ms failure cache).
        ++renderEvaluation.metrics.formats;
        out.associationDiagnostic = fmt::format("local=[id={} object={:x} control={:x}] observations={}",
            local.id, localIdentity.object, localIdentity.control, observations.size());
        size_t listed = 0;
        for (auto const& observed : observations) {
            if (++listed > 8) break;
            auto id = identity(observed.owner);
            out.associationDiagnostic += fmt::format(" [info={:x} id={} object={:x} control={:x} gen={} miss={} objectChanged={}]",
                reinterpret_cast<uintptr_t>(observed.info), observed.fullId, id.object, id.control, observed.generation,
                model::skinAssociationMissName(model::skinAssociationMiss(localIdentity, id, local.id, observed.fullId)),
                model::skinAssociationObjectChanged(localIdentity, id));
        }
        return out;
    }
    if (match->thread != thread) { out.reason = "skin-update-thread-unverified"; revokeCandidate(); return out; }
    auto info = match->info;
    Owner storedOwner;
    Metadata stored;
    uint8_t valid = 0, dirty = 0, subclient = 0;
    bool animatedEmpty = false;
    if (!readable(info, sizeof(ClientSkinInfoData))
        || !owner(&info->mSkin.get(), storedOwner) || !timedMetadata(storedOwner, stored)
        || !field(info, offsetof(ClientSkinInfoData, mValid), valid) || !model::boolLooksValid(valid)
        || !field(info, offsetof(ClientSkinInfoData, mIsDirty), dirty) || !model::boolLooksValid(dirty)
        || !field(info, offsetof(ClientSkinInfoData, mSubClientId), subclient)
        || !emptyVector(info, offsetof(ClientSkinInfoData, mSkinAnimatedTextures), sizeof(BedrockTexture), animatedEmpty)) {
        out.reason = "info-layout-selfcheck-failed"; failLayout(); return out;
    }
    out.storedMetadata = stored; out.storedMetadataRead = true;
    out.storedPixels = stored.image;
    out.storedMetadataDecision = model::classicSkinMetadata(stored, stored.geometry, stored.width, stored.height, out.strict);
    if (!model::skinBindingMatchesById(localIdentity, identity(storedOwner), local.id, stored.id)
        || stored.geometry != local.geometry || !out.storedMetadataDecision.allowed || stored.width != local.width || stored.height != local.height) {
        out.reason = "skin-owner-id-metadata-mismatch"; revokeCandidate(); return out;
    }
    if (subclient != static_cast<uint8_t>(client.getClientSubId())) {
        out.reason = "skin-subclient-mismatch"; revokeCandidate(); return out;
    }
    if (candidateInfo != info || candidatePlayer != reinterpret_cast<uintptr_t>(&player) || candidateWorld != world) {
        revokeCandidate(); candidateInfo = info; candidatePlayer = reinterpret_cast<uintptr_t>(&player); candidateWorld = world;
        candidateGeneration = match->generation;
    }
    if (!valid) { out.reason = "skin-invalid"; return out; }
    if (dirty) { out.reason = "skin-publication-pending"; return out; }
    if (!animatedEmpty) { out.reason = "nonclassic-or-animated"; return out; }
    // The info's own image header may differ from the local one after the engine swaps the local
    // skin object (0.4.93 log). Pixels are copied and validated from the local skin, so no equality is required.
    copySkinPixels(out, localOwner);
    return out;
}

SkinEvaluationMetrics skinEvaluationMetrics() { return renderEvaluation.metrics; }
void recordSkinEvaluationCallSite(double elapsed) { renderEvaluation.metrics.callSiteMs += elapsed; }
uint64_t skinTextureRevision() { return revision.load(); }
void discardRenderSkinPixels() {
    auto& cache = renderEvaluation;
    cache.policy.invalidate(); cache.info = nullptr;
    std::vector<uint8_t>().swap(cache.result.rgba);
    cache.result.pixelCopyOk = false;
    ++cache.state;
}
void recordSkinPixelTextureEvent(bool upload, bool unloaded) {
    if (upload) ++pixelUploads;
    else { ++pixelReleases; if (unloaded) ++pixelUnloads; }
    ++renderEvaluation.state;
}
void setSkinPixelUploadReason(char const* reason) {
    if (pixelUploadReason != reason) { pixelUploadReason = reason; ++renderEvaluation.state; }
}

static RenderSkinTexture const& refreshCachedSkinTexture(RenderEvaluationCache& cache,
    IClientInstance& client, LocalPlayer& player, model::SkinEvaluationKey const& key,
    uint64_t now, model::SkinEvaluationWork work) {
    auto world = key.world;
    ++cache.metrics.lockAttempts;
    auto lockStart = Clock::now();
    std::unique_lock lock(sourceMutex, std::try_to_lock);
    cache.metrics.lockMs += milliseconds(lockStart);
    auto& unavailable = cache.unavailable;
    if (!lock.owns_lock()) { ++cache.metrics.lockBusy; unavailable.reason = "skin-evaluation-busy"; return unavailable; }
    // An observer may have invalidated the ticket while acquiring the lock.
    if (revision.load() != key.revision || updatesInProgress.load()) {
        cache.policy.invalidate(); unavailable.reason = "skin-observer-updating"; return unavailable;
    }
    if (work == model::SkinEvaluationWork::RevalidateNative) {
        ++cache.metrics.nativeChecks;
        uint8_t valid = 0, dirty = 1;
        if (!cache.info || !observersReady.load() || !layoutHealthy || renderThread != std::this_thread::get_id()
            || !field(cache.info, offsetof(ClientSkinInfoData, mValid), valid) || valid > 1
            || !field(cache.info, offsetof(ClientSkinInfoData, mIsDirty), dirty) || dirty > 1) {
            cache.result.rgba.clear(); cache.result.pixelCopyOk = false;
            failLayout(); cache.policy.publish(key, now, false); cache.result.reason = "info-layout-selfcheck-failed";
            ++cache.state; return cache.result;
        }
        if (!valid || dirty) {
            cache.result.rgba.clear(); cache.result.pixelCopyOk = false;
            cache.result.reason = dirty ? "skin-publication-pending" : "skin-invalid";
            cache.policy.publish(key, now, false, true);
            ++cache.state;
        }
    } else {
        ++cache.metrics.fullEvaluations;
        auto result = evaluateRenderSkinTexture(client, player);
        if (!sameDecision(cache.result, result) || cache.policy.key.world != world) ++cache.state;
        cache.result = std::move(result);
        cache.info = candidateInfo;
        cache.policy.publish(key, now, cache.result.pixelCopyOk, true);
    }
    auto current = key;
    if (!localIdentity(&player, current) || current != key || shooter::worldToken() != world
        || revision.load() != key.revision || updatesInProgress.load()) {
        cache.result.rgba.clear(); cache.result.pixelCopyOk = false; cache.policy.invalidate();
        unavailable.reason = "skin-update-during-selection"; return unavailable;
    }
    return cache.result;
}

RenderSkinTexture const& findRenderSkinTexture(IClientInstance& client, LocalPlayer& player) {
    auto& cache = renderEvaluation;
    auto start = Clock::now();
    ++cache.metrics.calls;
    struct Finish {
        RenderEvaluationCache& cache;
        Clock::time_point start;
        uint64_t reads = skinmemory::readCalls;
        uint64_t queries = skinmemory::queryCalls;
        double readMs = skinmemory::readMilliseconds;
        bool measuring = skinmemory::measureReads;
        Finish(RenderEvaluationCache& c, Clock::time_point s) : cache(c), start(s) { skinmemory::measureReads = true; }
        ~Finish() {
            skinmemory::measureReads = measuring;
            cache.metrics.totalMs += milliseconds(start);
            cache.metrics.readCalls += skinmemory::readCalls - reads;
            cache.metrics.queryCalls += skinmemory::queryCalls - queries;
            cache.metrics.protectedReadMs += skinmemory::readMilliseconds - readMs;
        }
    } finish(cache, start);
    auto world = shooter::worldToken();
    auto& unavailable = cache.unavailable;
    if (!world || !shooter::ownsClient(&client) || client.getLocalPlayer() != &player) {
        cache.policy.invalidate(); unavailable.reason = "inactive-or-other-player"; return unavailable;
    }
    model::SkinEvaluationKey key{world, revision.load(), reinterpret_cast<uintptr_t>(&client),
        reinterpret_cast<uintptr_t>(&player)};
    if (!localIdentity(&player, key)) {
        cache.policy.invalidate(); unavailable.reason = "local-owner-unreadable"; return unavailable;
    }
    auto now = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(start.time_since_epoch()).count());
    RenderSkinTexture const* selected = &cache.result;
    auto work = model::evaluateSkinWhenNeeded(cache.policy, key, now, [&](model::SkinEvaluationWork next) {
        selected = &refreshCachedSkinTexture(cache, client, player, key, now, next);
    });
    if (work == model::SkinEvaluationWork::CachedFallback) ++cache.metrics.cacheHits;
    return *selected;
}

void diagnoseArmSkin(RenderSkinTexture const& skin, uint64_t world) {
    auto& cache = renderEvaluation;
    auto currentRevision = revision.load();
    if (cache.diagnosticSource != &skin || cache.diagnosticReason != skin.reason
        || cache.diagnosticWorld != world || cache.diagnosticRevision != currentRevision) {
        ++cache.state;
        cache.diagnosticSource = &skin; cache.diagnosticReason = skin.reason;
        cache.diagnosticWorld = world; cache.diagnosticRevision = currentRevision;
    }
    auto request = diagnosticRequest.load();
    if (!model::skinDiagnosticNeedsWork(cache.state, cache.loggedState, request, cache.handledRequest)) return;
    auto now = Clock::now();
    if (request == cache.handledRequest && now < cache.nextDiagnosticCheck) return;
    ++cache.metrics.lockAttempts;
    auto lockStart = Clock::now();
    std::unique_lock lock(sourceMutex, std::try_to_lock);
    cache.metrics.lockMs += milliseconds(lockStart);
    if (!lock.owns_lock()) {
        ++cache.metrics.lockBusy;
        cache.nextDiagnosticCheck = now + std::chrono::milliseconds(500);
        return;
    }
    auto diagnosticStart = Clock::now();
    struct DiagnosticTimer {
        Clock::time_point start;
        ~DiagnosticTimer() { renderEvaluation.metrics.diagnosticMs += milliseconds(start); }
    } timer{diagnosticStart};
    if (cache.snapshotState != cache.state || request != cache.handledRequest) {
        auto formatStart = Clock::now();
        ++cache.metrics.formats;
        auto pixelText = fmt::format("format={} usage={} alpha={} width={} height={} depth={} bytes={} hash={:016x} headerRead={} copyOk={} copies={} copiedBytes={} uploadCount={} releaseCount={} unloadCount={} sourceReason={} uploadReason={} engineHandle=unused",
            skin.pixels.format, skin.pixels.usage, skin.pixels.alpha, skin.pixels.width, skin.pixels.height,
            skin.pixels.depth, skin.pixels.bytes, skin.pixelHash, skin.pixelHeaderRead, skin.pixelCopyOk,
            cache.metrics.pixelCopies, cache.metrics.pixelBytes, pixelUploads.load(), pixelReleases.load(),
            pixelUnloads.load(), skin.reason, pixelUploadReason);
        ++cache.metrics.formats;
        auto metadataText = fmt::format("world={} reason={} size={}x{} strict={} widthSource={} armRaw={} slim={} geometry={} local=[{}] stored=[{}] pixels=[{}]",
            world, skin.reason, skin.width, skin.height, skin.strict, skin.widthSource, skin.armRaw, skin.slim, skin.geometry,
            metadataDiagnostic(skin.metadata, skin.metadataRead, skin.metadataDecision),
            metadataDiagnostic(skin.storedMetadata, skin.storedMetadataRead, skin.storedMetadataDecision), pixelText);
        if (skin.storedMetadataRead) metadataText += fmt::format(" storedImage=[format={} usage={} alpha={} width={} height={} depth={} bytes={} sameAsLocal={}]",
            skin.storedPixels.format, skin.storedPixels.usage, skin.storedPixels.alpha, skin.storedPixels.width,
            skin.storedPixels.height, skin.storedPixels.depth, skin.storedPixels.bytes, skin.storedPixels == skin.pixels);
        if (!skin.associationDiagnostic.empty()) metadataText += " association=[" + skin.associationDiagnostic + "]";
        lastMetadataDiagnostic = metadataText;
        cache.diagnosticText = std::to_string(world) + ':' + skin.fullId + ':' + skin.reason
            + ':' + std::to_string(skin.width) + 'x' + std::to_string(skin.height) + ':' + metadataText;
        cache.snapshotState = cache.state;
        cache.metrics.formatMs += milliseconds(formatStart);
    }
    auto const& key = cache.diagnosticText;
    bool explicitLog = diagnosticRemaining && now <= diagnosticUntil && key != diagnosticKey;
    bool automaticLog = key != automaticKey && now >= nextAutomaticLog;
    cache.handledRequest = request;
    if (!explicitLog && !automaticLog) {
        if (key == automaticKey) cache.loggedState = cache.state;
        else cache.nextDiagnosticCheck = nextAutomaticLog;
        return;
    }
    if (explicitLog) { --diagnosticRemaining; diagnosticKey = key; }
    automaticKey = key; nextAutomaticLog = now + std::chrono::seconds(2);
    cache.loggedState = cache.state;
    cache.nextDiagnosticCheck = {};
    ++cache.metrics.formats;
    logger().info("[arm-skin] path=update-observer-single-info world={} source={} reason={} class={} size={}x{} slim={} armRaw={} ready={} hooksUpdate={} hooksDtor={} selfcheck={} lifecycle={} candidateGeneration={} candidate={} revocations={} observations={} dtorCalls={} revision={} vqIntercepts={} sehIntercepts={} snapshotRejects={} geometry={} {}",
        world, skin.pixelCopyOk ? "pixels" : "default", skin.reason, model::skinFallbackClass(skin.reason),
        skin.width, skin.height, skin.slim, skin.armRaw, skin.pixelCopyOk, hooked, lifetimeHooked, layoutHealthy,
        lifetimeGeneration, candidateGeneration, candidateInfo != nullptr, candidateRevocations, observations.size(), destructorCalls,
        skin.revision, queryIntercepts.load(), sehIntercepts.load(), snapshotRejects.load(), skin.geometry, lastMetadataDiagnostic);
}
} // namespace tacz::client::render
