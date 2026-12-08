#include "client/sound/GunSound.h"
#include "client/BulletExperiment.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <type_traits>
#include <unordered_set>
#include <vector>
#include <Windows.h>

#include "ll/api/io/Logger.h"
#include "ll/api/memory/Hook.h"
#include "ll/api/network/packet/Packet.h"
#include "ll/api/service/TargetedBedrock.h"
#include "mc/client/game/ClientInstance.h"
#include "mc/client/multiplayer/ClientLevel.h"
#include "mc/client/player/LocalPlayer.h"
#include "mc/client/sound/SoundEngine.h"
#include "mc/deps/audio/ServerSoundHandle.h"
#include "mc/deps/audio/SoundEvent.h"
#include "mc/deps/audio/SoundSystemBase.h"
#include "mc/deps/audio/fmod/SoundSystemFMOD.h"
#include "mc/deps/core/sound/SoundItem.h"
#include "mc/deps/core/file/Path.h"
#include "mc/deps/shared_types/legacy/actor/ActorLocation.h"
#include "mc/legacy/ActorRuntimeID.h"
#include "mc/platform/UUID.h"
#include "mc/world/actor/Actor.h"

#include "client/gameplay/ClientShooter.h"
#include "client/render/GunRenderer.h"
#include "client/render/TaczBlockRenderer.h"
#include "config/RuntimeConfig.h"
#include "mod/TaczMod.h"
#include "net/GunPackets.h"
#include "pack/GunDisplay.h"

namespace tacz::client::sound {
namespace {

ll::io::Logger& logger() { return TaczMod::getInstance().getSelf().getLogger(); }

std::mutex mutex;
std::mutex remoteInboxMutex;
struct RemoteSoundItem {
    uint64_t               world = 0;
    net::ServerSoundPacket packet;
};
constexpr size_t MaxRemoteSoundInbox = 128;
std::deque<RemoteSoundItem> remoteInbox;

tacz::sound::SoundPlaybackState playback;
tacz::sound::SoundCleanupCadence cleanupCadence;
Bedrock::NonOwnerPointer<SoundEngine> trackedEngine;
uint64_t trackedWorld = 0;
struct Owner { uint64_t runtimeId; mce::UUID uuid; };
std::optional<Owner> trackedOwner;

struct FmodVec {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};
constexpr unsigned int FmodMode3D = 0x00000010u;

struct FmodCFunctions {
    using GetMasterChannelGroupFn     = int(*)(void* system, void** channelgroup);
    using Get3DListenerAttrsFn        = int(*)(void* system, int listener, FmodVec* pos, FmodVec* vel, FmodVec* forward, FmodVec* up);
    using GroupGetNumChannelsFn       = int(*)(void* group, int* numchannels);
    using GroupGetChannelFn           = int(*)(void* group, int index, void** channel);
    using GroupGetNumGroupsFn         = int(*)(void* group, int* numgroups);
    using GroupGetGroupFn             = int(*)(void* group, int index, void** child);
    using ChannelIsPlayingFn          = int(*)(void* channel, int* isplaying);
    using ChannelGetCurrentSoundFn    = int(*)(void* channel, void** sound);
    using ChannelGetModeFn            = int(*)(void* channel, unsigned int* mode);
    using ChannelGet3DAttrsFn         = int(*)(void* channel, FmodVec* pos, FmodVec* vel);
    using ChannelSet3DAttrsFn         = int(*)(void* channel, FmodVec const* pos, FmodVec const* vel);
    using ChannelGetMinMaxFn          = int(*)(void* channel, float* mindistance, float* maxdistance);
    using ChannelSet3DLevelFn         = int(*)(void* channel, float level);
    using ChannelSet3DSpreadFn        = int(*)(void* channel, float angle);

    bool                        attempted = false;
    bool                        ready     = false;
    GetMasterChannelGroupFn     getMasterChannelGroup  = nullptr;
    Get3DListenerAttrsFn        get3DListenerAttrs     = nullptr;
    GroupGetNumChannelsFn       groupGetNumChannels    = nullptr;
    GroupGetChannelFn           groupGetChannel        = nullptr;
    GroupGetNumGroupsFn         groupGetNumGroups      = nullptr;
    GroupGetGroupFn             groupGetGroup          = nullptr;
    ChannelIsPlayingFn          channelIsPlaying       = nullptr;
    ChannelGetCurrentSoundFn    channelGetCurrentSound = nullptr;
    ChannelGetModeFn            channelGetMode         = nullptr;
    ChannelGet3DAttrsFn         channelGet3DAttributes = nullptr;
    ChannelSet3DAttrsFn         channelSet3DAttributes = nullptr;
    ChannelGetMinMaxFn          channelGetMinMax       = nullptr;
    ChannelSet3DLevelFn         channelSet3DLevel      = nullptr;
    ChannelSet3DSpreadFn        channelSet3DSpread     = nullptr;
};
FmodCFunctions fmodApi;

bool ensureFmodApiLocked() {
    if (fmodApi.attempted) return fmodApi.ready;
    fmodApi.attempted = true;
    HMODULE mod = GetModuleHandleW(L"fmod.dll");
    if (!mod) mod = GetModuleHandleW(L"fmodL.dll");
    if (!mod) return false;
    auto loadFn = [&](auto& dst, char const* name) {
        dst = reinterpret_cast<std::remove_reference_t<decltype(dst)>>(GetProcAddress(mod, name));
        return dst != nullptr;
    };
    loadFn(fmodApi.get3DListenerAttrs, "FMOD_System_Get3DListenerAttributes");
    loadFn(fmodApi.channelSet3DLevel, "FMOD_Channel_Set3DLevel");
    loadFn(fmodApi.channelSet3DSpread, "FMOD_Channel_Set3DSpread");
    fmodApi.ready = loadFn(fmodApi.getMasterChannelGroup, "FMOD_System_GetMasterChannelGroup")
                 && loadFn(fmodApi.groupGetNumChannels, "FMOD_ChannelGroup_GetNumChannels")
                 && loadFn(fmodApi.groupGetChannel, "FMOD_ChannelGroup_GetChannel")
                 && loadFn(fmodApi.groupGetNumGroups, "FMOD_ChannelGroup_GetNumGroups")
                 && loadFn(fmodApi.groupGetGroup, "FMOD_ChannelGroup_GetGroup")
                 && loadFn(fmodApi.channelIsPlaying, "FMOD_Channel_IsPlaying")
                 && loadFn(fmodApi.channelGetCurrentSound, "FMOD_Channel_GetCurrentSound")
                 && loadFn(fmodApi.channelGetMode, "FMOD_Channel_GetMode")
                 && loadFn(fmodApi.channelGet3DAttributes, "FMOD_Channel_Get3DAttributes")
                 && loadFn(fmodApi.channelSet3DAttributes, "FMOD_Channel_Set3DAttributes")
                 && loadFn(fmodApi.channelGetMinMax, "FMOD_Channel_Get3DMinMaxDistance");
    return fmodApi.ready;
}

void collectPlaying3DChannelsLocked(void* group, int depth, std::vector<void*>& out) {
    if (!group || depth > 4) return;
    int numChannels = 0;
    if (fmodApi.groupGetNumChannels(group, &numChannels) == 0 && numChannels > 0) {
        for (int i = 0; i < numChannels; ++i) {
            void* ch = nullptr;
            if (fmodApi.groupGetChannel(group, i, &ch) != 0 || !ch) continue;
            int          playing = 0;
            unsigned int mode    = 0;
            if (fmodApi.channelIsPlaying(ch, &playing) == 0 && playing
                && fmodApi.channelGetMode(ch, &mode) == 0 && (mode & FmodMode3D) != 0) {
                out.push_back(ch);
            }
        }
    }
    int numGroups = 0;
    if (fmodApi.groupGetNumGroups(group, &numGroups) == 0 && numGroups > 0) {
        for (int i = 0; i < numGroups; ++i) {
            void* child = nullptr;
            if (fmodApi.groupGetGroup(group, i, &child) == 0 && child) {
                collectPlaying3DChannelsLocked(child, depth + 1, out);
            }
        }
    }
}

constexpr float PureDirectionalMinD = 10000.0f;
constexpr float PureDirectionalMaxD = 20000.0f;

SoundEvent const& playerSoundEvent() {
    static SoundEvent const* const ev = [] {
        auto* e = new SoundEvent{};
        e->mCategory = "player";
        return e;
    }();
    return *ev;
}

unsigned liveLimit(Category category) {
    auto const cfg = config::clientConfig();
    return tacz::sound::concurrencyLimit(
        category,
        static_cast<unsigned>(std::max(0, cfg.hitSoundConcurrencyLimit)),
        static_cast<unsigned>(std::max(0, cfg.defaultSoundConcurrencyLimit)),
        static_cast<unsigned>(std::max(0, cfg.highFrequencySoundConcurrencyLimit))
    );
}

struct Tracked3DVoice {
    uint64_t  handle         = 0;
    uint64_t  ownerRuntimeId = 0;
    glm::vec3 initialPos{};
    FmodVec   lastPos{};
    float     minD         = PureDirectionalMinD;
    float     maxD         = PureDirectionalMaxD;
    int64_t   createdAtMs  = 0;
    void*     channel      = nullptr;
    void*     sound        = nullptr;
    int       bindAttempts = 0;
};
constexpr size_t MaxTracked3DVoices = 64;
std::deque<Tracked3DVoice> tracked3DVoices;
std::unordered_set<std::string> loadedMemoryCachePaths;

constexpr bool isValidSoundHandle(uint64_t h) {
    return h != 0 && h != UINT64_MAX;
}

int64_t steadyNowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()
    ).count();
}

// Caller holds mutex. Never send old handles to a newly looked-up engine.
void stopAllLocked() {
    playback.clear([](auto handle) { if (auto engine = trackedEngine.get()) engine->stop(handle); });
    tracked3DVoices.clear();
    loadedMemoryCachePaths.clear();
    trackedEngine = {}; trackedWorld = 0; trackedOwner.reset();
}
void ensureScope(SoundEngine& engine, uint64_t world, LocalPlayer& player) {
    auto runtimeId = player.getRuntimeID().rawID;
    if (trackedWorld == world && trackedEngine.get() == &engine && trackedOwner
        && trackedOwner->runtimeId == runtimeId && trackedOwner->uuid == player.getUuid()) return;
    // A new local player/world/engine cannot inherit the old owner's voices.
    stopAllLocked();
    trackedEngine = Bedrock::NonOwnerPointer<SoundEngine>(engine);
    trackedWorld = world;
    trackedOwner = Owner{runtimeId, player.getUuid()};
    playback.scope(world, reinterpret_cast<uintptr_t>(&engine), [](auto) {});
}

// The engine may stream from these bytes after playFromMemory returns. Keep
// one shared immutable Ogg buffer per logical id alive for the process lifetime.
// A null entry marks a missing file so it is reported only once per cache load.
auto& cache = *new std::map<pack::ResourceId, std::shared_ptr<std::string const>>;
uint64_t cachePackGeneration = 0;

void retireCacheLocked() {
    // Stopping a handle does not prove that native code has released its buffer.
    static auto& retired = *new std::vector<std::shared_ptr<std::string const>>;
    for (auto& [id, data] : cache) if (data) retired.push_back(std::move(data));
    cache.clear();
    loadedMemoryCachePaths.clear();
}

std::shared_ptr<std::string const> load(pack::ResourceId const& id) {
    auto const& packs = TaczMod::getInstance().gunPacks();
    auto const generation = packs.generation();
    std::lock_guard lock(mutex);
    if (cachePackGeneration != generation) {
        retireCacheLocked();
        cachePackGeneration = generation;
    }
    if (auto it = cache.find(id); it != cache.end()) return it->second;
    auto bytes = packs.readFile(pack::assetPath(id, "tacz_sounds", ".ogg"), pack::ResourceLookup::Listed);
    if (!bytes) logger().info("Sound {} is not in any gun pack; skipped", id.toString());
    auto data = bytes ? std::make_shared<std::string const>(std::move(*bytes)) : nullptr;
    cache.emplace(id, data);
    return data;
}

uint64_t playMemoryInternal(
    SoundEngine&       engine,
    Core::Path const&  path,
    std::string const& data,
    bool               is3D,
    glm::vec3          pos,
    float              volume,
    float              pitch
) {
    if (engine.mMuted || !engine.mSoundsReady) return 0;
    auto* sys = engine.mSoundSystem.get().get().get();
    if (!sys) {
        if (is3D) return 0;
        return engine.playFromMemory(path, data.data(), data.size(), false, 1.0f, 16.0f, volume, pitch, false, false);
    }
    std::string const pathStr = path.getUtf8StdString();
    float const       minD    = is3D ? PureDirectionalMinD : 0.0f;
    float const       maxD    = is3D ? PureDirectionalMaxD : 0.0f;
    auto              tryPlay = [&](uint64_t h) -> uint64_t {
        if (!h) return 0;
        uint64_t const res = sys->playAt(
            path,
            &playerSoundEvent(),
            pathStr,
            h,
            pos.x,
            pos.y,
            pos.z,
            volume,
            pitch,
            is3D,
            minD,
            maxD,
            /*useLegacyMaxDistance=*/false,
            /*isTTS=*/false,
            std::nullopt,
            /*loopCount=*/0,
            /*volumeBase=*/1.0f
        );
        return isValidSoundHandle(res) ? res : 0;
    };

    if (loadedMemoryCachePaths.contains(pathStr)) {
        if (uint64_t const hit = tryPlay(sys->getNewSoundHandle())) {
            return hit;
        }
    }
    if (!sys->loadFromMemory(path, data.data(), data.size())) return 0;
    loadedMemoryCachePaths.insert(pathStr);
    return tryPlay(sys->getNewSoundHandle());
}

uint64_t playMemory2D(
    SoundEngine&       engine,
    Core::Path const&  path,
    std::string const& data,
    float              volume,
    float              pitch
) {
    return playMemoryInternal(engine, path, data, false, glm::vec3{0.0f}, volume, pitch);
}

uint64_t playMemory3D(
    SoundEngine&       engine,
    Core::Path const&  path,
    std::string const& data,
    glm::vec3          pos,
    float              volume,
    float              pitch
) {
    return playMemoryInternal(engine, path, data, true, pos, volume, pitch);
}

class ServerSoundHandler final : public ll::network::PacketHandlerBase<ServerSoundHandler, net::ServerSoundPacket> {
public:
    void handlePacket(NetworkIdentifier const&, NetEventCallback&, ll::network::PacketSide, net::ServerSoundPacket const& packet) const {
        auto world = shooter::worldToken();
        if (!world) return;
        std::lock_guard lock(remoteInboxMutex);
        if (remoteInbox.size() >= MaxRemoteSoundInbox) remoteInbox.pop_front();
        remoteInbox.push_back({world, packet});
    }
};

void cleanupTick(ClientLevel& level) {
    auto client = ll::service::getClientInstance();
    if (!client || !shooter::ownsClient(&*client) || client->getLevel() != &level) return;
    std::lock_guard lock(mutex);
    auto world = shooter::worldToken();
    if (!world) { stopAllLocked(); return; }
    bool cleanupDue = cleanupCadence.tick(); // count real ticks even with no tracked voices
    if (world != trackedWorld) { stopAllLocked(); return; }
    if (!cleanupDue) return;
    auto engine = trackedEngine.get();
    if (!engine) { stopAllLocked(); return; }
    auto player = client->getLocalPlayer();
    bool localValid = player && player->isAlive() && !player->isDead() && trackedOwner
        && player->getRuntimeID().rawID == trackedOwner->runtimeId && player->getUuid() == trackedOwner->uuid;
    playback.cleanup(
        [&](auto h) { return engine->isPlayingSound(h); },
        [&](auto owner) {
            if (trackedOwner && owner == trackedOwner->runtimeId) return localValid;
            auto* entity = level.getRuntimeEntity(ActorRuntimeID{owner}, false);
            return entity && entity->isAlive() && !entity->isDead();
        },
        [&](auto h) { engine->stop(h); }
    );
}

// LL's ClientLevelTickEvent publishes BEFORE origin(). Java uses END, so use
// the same native tick target but run sound cleanup AFTER origin(), not per frame.
static_assert(std::is_same_v<decltype(&ClientLevel::$_subTick), void (ClientLevel::*)()>);
LL_TYPE_INSTANCE_HOOK(SoundCleanupTickHook, ll::memory::HookPriority::Normal, ClientLevel,
    &ClientLevel::$_subTick, void) {
    origin();
    cleanupTick(*this);
    bullet::tick(*this); // shared POST-subTick checkpoint; no extra native tick hook
    blockrender::tick(*this);
    render::tickTargetMinecarts(*this);
}
bool hooked = false;

pack::GunDisplay const* resolveGunDisplay(
    pack::GunPackRegistry const&            packs,
    pack::ResourceId const&                 gunId,
    std::optional<pack::ResourceId> const&  gunDisplayId
) {
    if (gunDisplayId && *gunDisplayId != pack::ResourceId{"tacz", "default"}) {
        if (auto const* d = packs.gunDisplay(*gunDisplayId)) return d;
    }
    auto const* gun = packs.gun(gunId);
    if (!gun || !gun->index.display) return nullptr;
    return packs.gunDisplay(*gun->index.display);
}

void resolveDisplaySoundParams(
    pack::GunDisplay const& display,
    std::string const&      key,
    float&                  volume,
    float&                  pitch
) {
    if (auto data = display.soundData.find(key); data != display.soundData.end()) {
        thread_local std::mt19937 random{std::random_device{}()};
        std::uniform_real_distribution<float> unit(0.f, 1.f);
        volume = data->second.resolveVolume(volume, unit(random));
        pitch = data->second.resolvePitch(pitch, unit(random));
    }
}

} // namespace

bool play(pack::ResourceId const& soundId, float volume, float pitch, Category category, bool temporaryBase) {
    auto world = shooter::worldToken();
    if (!world) return false;
    auto client = ll::service::getClientInstance();
    if (!client || !shooter::ownsClient(&*client)) return false;
    auto player = client->getLocalPlayer();
    if (!player || player->isSilent()) return false;
    auto data = load(soundId);
    auto engine = client->getSoundEngine();
    if (!data) {
        if (soundId.ns == "minecraft" && !soundId.path.empty()) {
            uint64_t const uh = engine->playUI(soundId.path, volume, pitch);
            return isValidSoundHandle(uh);
        }
        if (temporaryBase) { std::lock_guard lock(mutex); playback.forgetTemporary(); }
        return false;
    }
    std::lock_guard lock(mutex);
    ensureScope(*engine, world, *player);
    auto name = "tacz_2d/" + soundId.ns + "/" + soundId.path;
    auto handle = playback.play(trackedOwner->runtimeId, soundId, liveLimit(category), temporaryBase,
        [&](auto h) { return engine->isPlayingSound(h); }, [&](auto h) { engine->stop(h); }, [&](size_t slot) {
            return playMemory2D(*engine, Core::Path(name + "#" + std::to_string(slot)), *data, volume, pitch);
        });
    return isValidSoundHandle(handle);
}

void configureVoiceChannelLocked(Tracked3DVoice& v, FmodVec const& pos) {
    if (!v.channel) return;
    v.lastPos = pos;
}

void bindUnboundVoiceLocked(SoundEngine& engine, Tracked3DVoice& v) {
    if (!ensureFmodApiLocked()) return;
    SoundSystemBase* baseSys    = engine.mSoundSystem.get().get().get();
    auto*            fmodSys    = static_cast<SoundSystemFMOD*>(baseSys);
    void*            fmodSystem = fmodSys ? static_cast<void*>(fmodSys->mSystem) : nullptr;
    if (!fmodSystem) return;
    void* master = nullptr;
    if (fmodApi.getMasterChannelGroup(fmodSystem, &master) != 0 || !master) return;

    std::unordered_set<void*> boundChannels;
    for (auto const& existing : tracked3DVoices) {
        if (existing.channel) boundChannels.insert(existing.channel);
    }
    std::vector<void*> all3DChannels;
    collectPlaying3DChannelsLocked(master, 0, all3DChannels);
    for (void* ch : all3DChannels) {
        if (boundChannels.contains(ch)) continue;
        FmodVec chPos{};
        FmodVec chVel{};
        float   chMin = 0.0f;
        float   chMax = 0.0f;
        if (fmodApi.channelGet3DAttributes(ch, &chPos, &chVel) != 0) continue;
        if (fmodApi.channelGetMinMax(ch, &chMin, &chMax) != 0) continue;
        if (std::abs(chPos.x - v.initialPos.x) <= 0.02f
            && std::abs(chPos.y - v.initialPos.y) <= 0.02f
            && std::abs(chPos.z - v.initialPos.z) <= 0.02f
            && std::abs(chMin - v.minD) <= 0.02f
            && std::abs(chMax - v.maxD) <= 0.02f) {
            void* snd = nullptr;
            if (fmodApi.channelGetCurrentSound(ch, &snd) == 0 && snd) {
                v.channel = ch;
                v.sound   = snd;
                configureVoiceChannelLocked(v, chPos);
                break;
            }
        }
    }
}

bool playAt(uint64_t ownerRuntimeId, pack::ResourceId const& soundId, glm::vec3 pos, float volume, float pitch, float maxDistance, Category category, bool temporaryBase) {
    (void)maxDistance;
    auto world = shooter::worldToken();
    if (!world || !ownerRuntimeId) return false;
    auto client = ll::service::getClientInstance();
    if (!client || !shooter::ownsClient(&*client)) return false;
    auto player = client->getLocalPlayer();
    if (!player) return false;
    auto data = load(soundId);
    if (!data) {
        if (temporaryBase) { std::lock_guard lock(mutex); playback.forgetTemporary(); }
        return false;
    }
    auto engine = client->getSoundEngine();
    std::lock_guard lock(mutex);
    ensureScope(*engine, world, *player);
    auto name = "tacz_3d/" + soundId.ns + "/" + soundId.path + "#" + std::to_string(ownerRuntimeId);
    auto handle = playback.play(ownerRuntimeId, soundId, liveLimit(category), temporaryBase,
        [&](auto h) { return engine->isPlayingSound(h); }, [&](auto h) { engine->stop(h); }, [&](size_t slot) {
            return playMemory3D(*engine, Core::Path(name + "#" + std::to_string(slot)), *data, pos, volume, pitch);
        });
    if (isValidSoundHandle(handle)) {
        Tracked3DVoice voice{
            handle,
            ownerRuntimeId,
            pos,
            FmodVec{pos.x, pos.y, pos.z},
            PureDirectionalMinD,
            PureDirectionalMaxD,
            steadyNowMs(),
            nullptr,
            nullptr,
            0,
        };
        bindUnboundVoiceLocked(*engine, voice);
        if (tracked3DVoices.size() >= MaxTracked3DVoices) tracked3DVoices.pop_front();
        tracked3DVoices.push_back(voice);
    }
    return isValidSoundHandle(handle);
}

bool playGunSound(
    pack::ResourceId const&                gunId,
    std::optional<pack::ResourceId> const& gunDisplayId,
    std::string const&                     key,
    float                                  volume,
    float                                  pitch,
    bool                                   temporaryBase,
    bool                                   squareVolume
) {
    auto missing = [&] {
        if (temporaryBase) { std::lock_guard lock(mutex); playback.forgetTemporary(); }
        return false;
    };
    auto const& packs = TaczMod::getInstance().gunPacks();
    auto const* display = resolveGunDisplay(packs, gunId, gunDisplayId);
    if (!display) return missing();
    auto it = display->sounds.find(key);
    if (it == display->sounds.end()) return missing();
    resolveDisplaySoundParams(*display, key, volume, pitch);
    if (squareVolume) {
        volume = tacz::sound::squareVolume(volume);
    }
    return play(it->second, volume, pitch, tacz::sound::gunSoundCategory(key), temporaryBase);
}

bool playGunSound(pack::ResourceId const& gunId, std::string const& key, float volume, float pitch, bool temporaryBase) {
    return playGunSound(gunId, std::nullopt, key, volume, pitch, temporaryBase, false);
}

bool playGunSoundAt(
    uint64_t                                ownerRuntimeId,
    pack::ResourceId const&                 gunId,
    std::optional<pack::ResourceId> const&  gunDisplayId,
    std::string const&                      key,
    glm::vec3                               pos,
    float                                   volume,
    float                                   pitch,
    float                                   maxDistance,
    bool                                    temporaryBase
) {
    auto missing = [&] {
        if (temporaryBase) { std::lock_guard lock(mutex); playback.forgetTemporary(); }
        return false;
    };
    auto const& packs = TaczMod::getInstance().gunPacks();
    auto const* display = resolveGunDisplay(packs, gunId, gunDisplayId);
    if (!display) return missing();
    auto it = display->sounds.find(key);
    if (it == display->sounds.end()) return missing();
    resolveDisplaySoundParams(*display, key, volume, pitch);
    if (maxDistance > 0.0f) {
        if (auto client = ll::service::getClientInstance()) {
            if (auto* lp = client->getLocalPlayer()) {
                auto const hp = lp->getHeadPos();
                float const dx = pos.x - hp.x;
                float const dy = pos.y - hp.y;
                float const dz = pos.z - hp.z;
                float const dist = std::sqrt(dx * dx + dy * dy + dz * dz);
                if (dist >= maxDistance) return missing();
                volume = tacz::sound::javaQuadraticAttenuation(volume, dist, maxDistance);
            }
        }
    }
    if (volume <= 1.0e-4f) return missing();
    return playAt(ownerRuntimeId, it->second, pos, volume, pitch, PureDirectionalMaxD, tacz::sound::gunSoundCategory(key), temporaryBase);
}

void drainRemoteInbox() {
    std::deque<RemoteSoundItem> items;
    {
        std::lock_guard lock(remoteInboxMutex);
        if (remoteInbox.empty()) return;
        items.swap(remoteInbox);
    }
    auto world = shooter::worldToken();
    if (!world) return;
    auto client = ll::service::getClientInstance();
    if (!client || !shooter::ownsClient(&*client)) return;
    auto* localPlayer = client->getLocalPlayer();
    auto* level = client->getLevel();
    if (!localPlayer || !level) return;
    uint64_t const localId = localPlayer->getRuntimeID().rawID;
    for (auto const& item : items) {
        if (item.world != world) continue;
        auto const& pkt = item.packet;
        if (!pkt.entityRuntimeId || pkt.entityRuntimeId == localId || pkt.distance <= 0) continue;
        auto gunId = pack::ResourceId::parse(pkt.gunId);
        if (!gunId) continue;
        auto displayId = pack::ResourceId::parse(pkt.gunDisplayId);
        glm::vec3 pos{pkt.x, pkt.y, pkt.z};
        if (auto* entity = level->getRuntimeEntity(ActorRuntimeID{pkt.entityRuntimeId}, false)) {
            if (!entity->isAlive() || entity->isDead() || entity->isSilent()) continue;
            auto const hp = entity->getHeadPos();
            pos = {hp.x, hp.y, hp.z};
        }
        playGunSoundAt(
            pkt.entityRuntimeId,
            *gunId,
            displayId,
            pkt.soundName,
            pos,
            pkt.volume,
            pkt.pitch,
            static_cast<float>(pkt.distance),
            false
        );
    }
}

void updateTrackedPositions() {
    auto world = shooter::worldToken();
    if (!world) return;
    auto client = ll::service::getClientInstance();
    if (!client || !shooter::ownsClient(&*client)) return;
    auto* localPlayer = client->getLocalPlayer();
    auto* level       = client->getLevel();
    auto  engine      = client->getSoundEngine();
    if (!localPlayer || !level) return;

    std::lock_guard lock(mutex);
    if (trackedWorld != world || trackedEngine.get() != &*engine || tracked3DVoices.empty()) return;
    if (!ensureFmodApiLocked()) return;

    SoundSystemBase* baseSys    = engine->mSoundSystem.get().get().get();
    auto*            fmodSys    = static_cast<SoundSystemFMOD*>(baseSys);
    void*            fmodSystem = fmodSys ? static_cast<void*>(fmodSys->mSystem) : nullptr;
    if (!fmodSystem) return;

    bool needsScan = false;
    for (auto const& v : tracked3DVoices) {
        if (!v.channel && v.bindAttempts < 2) {
            needsScan = true;
            break;
        }
    }

    std::vector<void*> all3DChannels;
    std::unordered_set<void*> boundChannels;
    if (needsScan) {
        void* master = nullptr;
        if (fmodApi.getMasterChannelGroup(fmodSystem, &master) == 0 && master) {
            collectPlaying3DChannelsLocked(master, 0, all3DChannels);
            for (auto const& v : tracked3DVoices) {
                if (v.channel) boundChannels.insert(v.channel);
            }
        }
    }

    int64_t const  nowMs     = steadyNowMs();
    FmodVec const  zeroVel{0.0f, 0.0f, 0.0f};

    for (auto it = tracked3DVoices.begin(); it != tracked3DVoices.end();) {
        auto& v = *it;
        if (!engine->isPlayingSound(v.handle)) {
            it = tracked3DVoices.erase(it);
            continue;
        }
        auto* entity = level->getRuntimeEntity(ActorRuntimeID{v.ownerRuntimeId}, false);
        if (!entity || !entity->isAlive() || entity->isDead() || entity->isSilent()) {
            engine->stop(v.handle);
            it = tracked3DVoices.erase(it);
            continue;
        }
        if (!v.channel) {
            if (nowMs - v.createdAtMs > 1500 || v.bindAttempts >= 2) {
                it = tracked3DVoices.erase(it);
                continue;
            }
            ++v.bindAttempts;
            for (void* ch : all3DChannels) {
                if (boundChannels.contains(ch)) continue;
                FmodVec chPos{};
                FmodVec chVel{};
                float   chMin = 0.0f;
                float   chMax = 0.0f;
                if (fmodApi.channelGet3DAttributes(ch, &chPos, &chVel) != 0) continue;
                if (fmodApi.channelGetMinMax(ch, &chMin, &chMax) != 0) continue;
                if (std::abs(chPos.x - v.initialPos.x) <= 0.02f
                    && std::abs(chPos.y - v.initialPos.y) <= 0.02f
                    && std::abs(chPos.z - v.initialPos.z) <= 0.02f
                    && std::abs(chMin - v.minD) <= 0.02f
                    && std::abs(chMax - v.maxD) <= 0.02f) {
                    void* snd = nullptr;
                    if (fmodApi.channelGetCurrentSound(ch, &snd) == 0 && snd) {
                        v.channel = ch;
                        v.sound   = snd;
                        v.lastPos = chPos;
                        boundChannels.insert(ch);
                        configureVoiceChannelLocked(v, chPos);
                        break;
                    }
                }
            }
        }
        if (!v.channel) {
            ++it;
            continue;
        }
        int   playing  = 0;
        void* curSound = nullptr;
        if (fmodApi.channelIsPlaying(v.channel, &playing) != 0 || !playing
            || fmodApi.channelGetCurrentSound(v.channel, &curSound) != 0 || curSound != v.sound) {
            it = tracked3DVoices.erase(it);
            continue;
        }

        Vec3 const    hp = entity->getHeadPos();
        FmodVec const targetPos{hp.x, hp.y, hp.z};
        float const   dx = targetPos.x - v.lastPos.x;
        float const   dy = targetPos.y - v.lastPos.y;
        float const   dz = targetPos.z - v.lastPos.z;
        if (dx * dx + dy * dy + dz * dz >= 1e-4f) {
            fmodApi.channelSet3DAttributes(v.channel, &targetPos, &zeroVel);
            v.lastPos = targetPos;
        }
        ++it;
    }
}

void stopTemporary() {
    std::lock_guard lock(mutex);
    if (trackedWorld && trackedWorld == shooter::worldToken()) if (auto engine = trackedEngine.get()) {
        playback.stopTemporary([&](auto h) { engine->stop(h); });
    }
}
void stopTemporary(pack::ResourceId const& expectedSound) {
    std::lock_guard lock(mutex);
    if (trackedWorld && trackedWorld == shooter::worldToken()) if (auto engine = trackedEngine.get()) {
        playback.stopTemporary([&](auto h) { engine->stop(h); }, expectedSound);
    }
}
void stopAllTracked() {
    {
        std::lock_guard lock(remoteInboxMutex);
        remoteInbox.clear();
    }
    std::lock_guard lock(mutex);
    stopAllLocked();
}

void clear() {
    {
        std::lock_guard lock(remoteInboxMutex);
        remoteInbox.clear();
    }
    std::lock_guard lock(mutex);
    stopAllLocked();
    retireCacheLocked();
    cachePackGeneration = 0;
}

void enable() {
    hooked = SoundCleanupTickHook::hook() == 0;
    if (!hooked) logger().warn("Cannot hook client END tick; periodic sound cleanup unavailable");
}
bool endTickAvailable() { return hooked; }
void disable() {
    if (hooked) SoundCleanupTickHook::unhook();
    hooked = false;
    stopAllTracked();
}

} // namespace tacz::client::sound
