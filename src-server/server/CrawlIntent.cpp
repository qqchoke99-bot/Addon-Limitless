#include "server/CrawlIntent.h"
#include "config/RuntimeConfig.h"
#include "gun/CrawlIntent.h"
#include "gun/CrawlObservability.h"
#include "debug/CrawlProbe.h"
#include "net/CrawlConfigPacket.h"
#include "net/CrawlIntentPacket.h"
#include "nbt/GunItem.h"
#include "mod/TaczMod.h"
#include "ll/api/event/EventBus.h"
#include "ll/api/event/ListenerBase.h"
#include "ll/api/event/player/PlayerJoinEvent.h"
#include "ll/api/memory/Hook.h"
#include "ll/api/service/Bedrock.h"
#include "mc/network/ServerNetworkHandler.h"
#include "mc/network/packet/PlayerAuthInputPacketPayload.h"
#include "mc/server/ServerPlayer.h"
#include "mc/world/level/Level.h"
#include "mc/world/level/Tick.h"
#include "mc/deps/ecs/gamerefs_entity/EntityContext.h"
#include "mc/deps/ecs/gamerefs_entity/EntityRegistry.h"
#include "mc/deps/ecs/strict/StrictEntityContext.h"
#include "mc/deps/vanilla_components/AABBShapeComponent.h"
#include "mc/entity/components/MoveInputComponent.h"
#include "mc/entity/components/PlayerInputRequestComponent.h"
#include "mc/entity/components/ServerPlayerCurrentMovementComponent.h"
#include "mc/entity/components/UserEntityIdentifierComponent.h"
#include "mc/entity/systems/PlayerBoundingBoxStateUpdateSystem.h"
#include "mc/input/MoveInputState.h"
#include "mc/legacy/ActorRuntimeID.h"
#include <atomic>
#include <chrono>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>

namespace tacz::server::crawlintent {
namespace {
namespace c=gun::crawlintent;

#ifdef TACZ_CLIENT
constexpr bool kAllowClientOverride = true;
#else
constexpr bool kAllowClientOverride = false;
#endif

struct Scope {
    uintptr_t world=0,actor=0;
    uint64_t runtime=0,generation=0;
    int dim=0,subId=-1;
    bool operator==(Scope const&) const=default;
};
struct Entry {
    c::State state;
    Scope scope;
    std::optional<NetworkIdentifier> network;
    gun::crawltrial::diagnostics::IntentLogBudget budget;
    uint64_t writtenTick=UINT64_MAX,heldTicks=0,lastState=0;
    bool hasEntityKey=false,authJump=false;
    uint64_t entityKey=0;
};
struct Pending { NetworkIdentifier network; Scope scope; bool desired; int64_t sequence; };

// Lock order: mutex -> overrideMutex (never reversed). Hook only acquires overrideMutex
// on the slow path (when at least one override is active) and never logs while holding it.
std::mutex mutex;
std::unordered_map<int64_t,Entry> entries;
std::deque<Pending> pending;
debug::crawlprobe::ProcessRate processRate;
gun::crawltrial::diagnostics::IntentLogBudget rejectedBudget;
uint64_t generation=0;
uintptr_t activeLevel=0;
uint64_t lastLevelTick=0;
c::Config crawlConfig;
bool bboxHooked=false;
ll::event::ListenerPtr joinListener;

std::mutex overrideMutex;
c::OverrideRegistry overrides;
std::atomic<bool> anyOverrideActive{false};
std::atomic<uint64_t> hookCalls{0};
std::atomic<bool> firstHitLogged{false};
std::atomic<bool> rewindLogged{false};

uint64_t now() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
auto& logger() { return TaczMod::getInstance().getSelf().getLogger(); }

uint64_t playerEntityKey(Player const& p) {
    auto const& ec = p.getEntityContext();
    return c::entityKey(static_cast<uint32_t>(ec.mRegistry.mId), static_cast<uint32_t>(ec.mEntity.mRawId));
}

void setServerRegistry(uint32_t registryId) {
    std::lock_guard lock(overrideMutex);
    overrides.setServerRegistry(registryId);
}

void setServerOverride(uint64_t key, bool active) {
    std::lock_guard lock(overrideMutex);
    overrides.setServerOverride(key, active);
    anyOverrideActive.store(overrides.anyActive(), std::memory_order_release);
}

void clearServerOverrides() {
    std::lock_guard lock(overrideMutex);
    overrides.clearServer();
    anyOverrideActive.store(overrides.anyActive(), std::memory_order_release);
}

void clearAllOverrides() {
    std::lock_guard lock(overrideMutex);
    overrides.clearAll();
    anyOverrideActive.store(false, std::memory_order_release);
}

using BBoxStateUpdateSignature = void (*)(
    ::StrictEntityContext const&,
    ::AABBShapeComponent const&,
    ::PlayerInputRequestComponent&,
    float,
    ::GetCollisionShapeViews const&,
    ::IConstBlockSource const&
);
static_assert(std::is_same_v<
    decltype(&PlayerBoundingBoxStateUpdateSystem::tickPlayerBoundingBoxStateUpdateSystem),
    BBoxStateUpdateSignature
>);

LL_STATIC_HOOK(
    CrawlBBoxStateHook,
    ll::memory::HookPriority::Normal,
    &PlayerBoundingBoxStateUpdateSystem::tickPlayerBoundingBoxStateUpdateSystem,
    void,
    ::StrictEntityContext const&    context,
    ::AABBShapeComponent const&     aabb,
    ::PlayerInputRequestComponent&  request,
    float                           sneakHeight,
    ::GetCollisionShapeViews const& collisionViews,
    ::IConstBlockSource const&      region
) {
    origin(context, aabb, request, sneakHeight, collisionViews, region);
    try {
        hookCalls.fetch_add(1, std::memory_order_relaxed);
        uint32_t const regId = static_cast<uint32_t>(context.mRegistryId);
        uint32_t const entId = static_cast<uint32_t>(context.mEntity->mRawId);
        if (!firstHitLogged.exchange(true, std::memory_order_relaxed)) {
            logger().info(
                "[crawl-bbox] first hit registry={} entity={} stand={} sneak={} crawl={}",
                regId,
                entId,
                bool(request.mUnblockedToStand),
                bool(request.mUnblockedToSneak),
                bool(request.mUnblockedToCrawl)
            );
        }
        if (!anyOverrideActive.load(std::memory_order_acquire)) return;
        c::OverrideMatchResult match;
        {
            std::lock_guard lock(overrideMutex);
            match = overrides.match(regId, entId, kAllowClientOverride);
        }
        if (!match.matched()) return;
        c::tightenBoundingBoxRequest(request.mUnblockedToStand, request.mUnblockedToSneak);
        if (match.kind == c::OverrideMatch::ClientRewind && !rewindLogged.exchange(true, std::memory_order_relaxed)) {
            logger().info(
                "[crawl-bbox] rewind-entity registry={} entity={} clientReg={} serverReg={}",
                regId,
                entId,
                match.clientRegistryId,
                match.hasServerRegistry ? std::to_string(match.serverRegistryId) : std::string("none")
            );
        }
    } catch (...) {
        // Safe fallback: native origin(...) already ran unconditionally.
    }
}

void log(Entry& e,char const* event,uint64_t tick,std::string const& fields,bool final=false) {
    if (!(final ? e.budget.finish() : e.budget.take(now()))) return;
    if (!processRate.take(now(),final)) { ++e.budget.suppressed; return; }
    logger().info("[crawl-intent] side=server event={} sequence={} world={} runtime={} dim={} subId={} serverTick={} localMonotonicMs={} desired={} ownedIntent={} heldTicks={} suppressed={} {}",
        event,e.state.sequence,e.scope.world,e.scope.runtime,e.scope.dim,e.scope.subId,tick,now(),e.state.desired,e.state.ownedIntent,e.heldTicks,e.budget.suppressed,fields);
}

c::Checks checks(Player& p, bool authJump) {
    c::Checks result;
    result.enabled=crawlConfig.enableCrawl && bboxHooked;
    result.alive=p.isAlive()&&!p.isDead();
    result.spectator=p.isSpectator();
    result.riding=p.getVehicle()!=nullptr;
    result.swimming=p.isSwimming();
    result.inWater=p.isInWater();
    result.flying=p.isFlying();
    result.grounded=p.isOnGround();
    result.sleeping=p.isSleeping();
    result.gliding=p.isGliding();
    bool jump = authJump;
    if (auto movement=p.getEntityContext().tryGetComponent<ServerPlayerCurrentMovementComponent>()) {
        auto const& input = *movement->mCurrentUpdate->mInputData;
        jump = jump || c::hasServerJumpInput(
            input.contains(PlayerAuthInputPacketPayload::InputData::Jumping),
            input.contains(PlayerAuthInputPacketPayload::InputData::StartJumping),
            input.contains(PlayerAuthInputPacketPayload::InputData::JumpDown)
        );
    }
    if (auto move=p.getEntityContext().tryGetComponent<MoveInputComponent>()) {
        jump = jump || c::hasClientJumpInput(
            move->mFlagValues->test(static_cast<std::size_t>(MoveInputComponent::Flag::Jumping)),
            move->mRawInputState->mFlagValues->test(static_cast<std::size_t>(MoveInputState::Flag::JumpDown)),
            move->mInputState->mFlagValues->test(static_cast<std::size_t>(MoveInputState::Flag::JumpDown))
        );
    }
    result.jumping=jump;
    auto item=nbt::readGun(p.getSelectedItem());
    auto gun=item ? TaczMod::getInstance().gunPacks().gun(item->gunId) : nullptr;
    result.gunAllowed=item ? gun && gun->data.canCrawl : crawlConfig.enableCrawlWithoutGun;
    return result;
}

void execute(Player& p,Entry& e,uint64_t tick,c::Checks rules) {
    bool before=p.isCrawling();
    if (e.writtenTick!=UINT64_MAX && tick==e.writtenTick+1) {
        e.heldTicks=before ? e.heldTicks+1 : 0;
        log(e,"readback",tick,fmt::format("previousWriteTick={} nextTickCrawl={} result={}",e.writtenTick,before,before?"held":"cleared-by-engine"));
    }
    bool wasActive=e.state.ownedIntent;
    bool active=e.state.step(rules);
    if (e.hasEntityKey) setServerOverride(e.entityKey, active);
    e.writtenTick=active ? tick : UINT64_MAX;
    if (!active) e.heldTicks=0;
    auto const& box=p.getAABB();
    auto shape=p.getEntityContext().tryGetComponent<AABBShapeComponent>();
    char const* writeState = active ? "true" : wasActive ? "false" : "none";
    log(e,"execute",tick,fmt::format("canCrawl={} reason={} enabled={} alive={} spectator={} riding={} swimming={} inWater={} flying={} grounded={} sleeping={} gliding={} jumping={} gunAllowed={} override={} write={} before={} aabbHeight={} eyeHeight={}",
        rules.allowed(),rules.reason(),rules.enabled,rules.alive,rules.spectator,rules.riding,rules.swimming,rules.inWater,rules.flying,rules.grounded,rules.sleeping,rules.gliding,rules.jumping,rules.gunAllowed,active,
        writeState,before,shape?fmt::format("{}",box.max.y-box.min.y):"unavailable",shape?fmt::format("{}",p.getEyePos().y-box.min.y):"unavailable"));
    if (now()-e.lastState>=2000 && e.budget.take(now(),true) && processRate.take(now(),true)) {
        e.lastState=now();
        // Heartbeats have their own rolling budget so a long trial remains observable.
        logger().info("[crawl-intent] side=server event=state sequence={} world={} runtime={} dim={} subId={} serverTick={} desired={} ownedIntent={} nativeCrawl={} heldTicks={} suppressed={}",
            e.state.sequence,e.scope.world,e.scope.runtime,e.scope.dim,e.scope.subId,tick,e.state.desired,e.state.ownedIntent,p.isCrawling(),e.heldTicks,e.budget.suppressed);
    }
}

class CrawlIntentHandler final : public ll::network::PacketHandlerBase<CrawlIntentHandler,net::CrawlIntentPacket> {
public:
    void handlePacket(NetworkIdentifier const& id,NetEventCallback&,ll::network::PacketSide side,net::CrawlIntentPacket const& packet) const {
        if (side!=ll::network::PacketSide::Server) return;
        // No game/ECS access on dispatch. The existing server tick resolves and
        // authenticates the copied sender again before processing this bounded queue.
        std::lock_guard lock(mutex);
        for (auto& [key,e]:entries) if (e.network && e.scope.subId==int(packet.mSenderSubId) && id.equalsTypeData(*e.network)) {
            auto count=std::count_if(pending.begin(),pending.end(),[&](auto const& value) { return value.scope==e.scope; });
            if (pending.size()>=128 || count>=16) { log(e,"reject",0,"reason=queue-limit"); return; }
            pending.push_back({id,e.scope,packet.desired,packet.sequence}); return;
        }
        if (rejectedBudget.take(now()) && processRate.take(now(),true)) logger().info("[crawl-intent] side=server event=reject reason=unbound-sender packetSequence={} subId={} ecsRead=false",packet.sequence,int(packet.mSenderSubId));
    }
};
} // namespace

void enable() {
    bool migratedV1Defaults = false;
    {
        std::lock_guard lock(mutex);
        crawlConfig = {};
        try {
            auto path=TaczMod::getInstance().getSelf().getModDir()/"config"/"crawl.json";
            nlohmann::json json=nlohmann::json::object();
            if (std::ifstream input{path};input) {
                json=nlohmann::json::parse(input);
                int const rawVer = (json.is_object() && json.contains("configVersion") && json["configVersion"].is_number_integer())
                    ? json["configVersion"].get<int>() : 0;
                bool const hadV1Bools = json.is_object()
                    && json.contains("enableCrawl") && json["enableCrawl"].is_boolean() && json["enableCrawl"].get<bool>()
                    && json.contains("enableCrawlWithoutGun") && json["enableCrawlWithoutGun"].is_boolean() && json["enableCrawlWithoutGun"].get<bool>()
                    && json.contains("holdToCrawl") && json["holdToCrawl"].is_boolean() && !json["holdToCrawl"].get<bool>();
                migratedV1Defaults = rawVer < 2 && hadV1Bools;
            }
            crawlConfig = c::parseConfig(json);
            auto const rt = config::serverConfig();
            crawlConfig.enableCrawl           = rt.enableCrawl;
            crawlConfig.enableCrawlWithoutGun = rt.enableCrawlWithoutGun;
            c::applyConfigToJson(json, crawlConfig);
            std::filesystem::create_directories(path.parent_path());
            std::ofstream output{path};
            output<<json.dump(2)<<'\n';
        } catch (std::exception const& error) {
            logger().warn("[crawl-intent] config unavailable: {}",error.what());
        }
    }
    if (migratedV1Defaults) {
        logger().info("[crawl-intent] migrated 0.4.155 default config -> configVersion=2 holdToCrawl=true enableCrawlWithoutGun=false");
    }
    clearAllOverrides();
    hookCalls.store(0, std::memory_order_relaxed);
    firstHitLogged.store(false, std::memory_order_relaxed);
    rewindLogged.store(false, std::memory_order_relaxed);
    if (!bboxHooked) {
        bboxHooked = CrawlBBoxStateHook::hook() == 0;
    }
    if (!joinListener) {
        joinListener = ll::event::EventBus::getInstance().emplaceListener<ll::event::PlayerJoinEvent>(
            [](ll::event::PlayerJoinEvent& event) {
                auto& player = event.self();
                if (player.isClientSide()) return;
                auto const cfg = config();
                net::CrawlConfigPacket{cfg.enableCrawl, cfg.enableCrawlWithoutGun}.sendTo(player);
            }
        );
    }
    logger().info("[crawl-bbox] PlayerBoundingBoxStateUpdateSystem::tickPlayerBoundingBoxStateUpdateSystem hook={}", bboxHooked);
    auto cfg = config();
    logger().info("[crawl-intent] config version={} enableCrawl={} enableCrawlWithoutGun={} holdToCrawl={} crawlKey={}",
        cfg.configVersion, cfg.enableCrawl, cfg.enableCrawlWithoutGun, cfg.holdToCrawl, cfg.keyText());
}

void disable() {
    if (joinListener) {
        ll::event::EventBus::getInstance().removeListener(joinListener);
        joinListener = nullptr;
    }
    clear();
    clearAllOverrides();
    if (bboxHooked) {
        CrawlBBoxStateHook::unhook();
        bboxHooked = false;
    }
    firstHitLogged.store(false, std::memory_order_relaxed);
    rewindLogged.store(false, std::memory_order_relaxed);
}

c::Config config() {
    std::lock_guard lock(mutex);
    return crawlConfig;
}

void setCrawlPolicy(bool enableCrawl, bool enableCrawlWithoutGun) {
    {
        std::lock_guard lock(mutex);
        crawlConfig.enableCrawl           = enableCrawl;
        crawlConfig.enableCrawlWithoutGun = enableCrawlWithoutGun;
    }
    if (auto level = ll::service::getLevel()) {
        net::CrawlConfigPacket pkt{enableCrawl, enableCrawlWithoutGun};
        level->forEachPlayer([&](Player& player) {
            pkt.sendTo(player);
            return true;
        });
    }
}

void observeJump(int64_t uniqueId, bool jump) {
    if (!jump) return;
    std::lock_guard lock(mutex);
    if (auto found = entries.find(uniqueId); found != entries.end()) {
        found->second.authJump = true;
    }
}

#ifdef TACZ_CLIENT
void setClientCrawlOverride(uint32_t registryId, uint32_t entityId, bool active) {
    std::lock_guard lock(overrideMutex);
    overrides.setClientOverride(registryId, entityId, active);
    anyOverrideActive.store(overrides.anyActive(), std::memory_order_release);
}
#endif

void tick(Level& level) {
    std::lock_guard lock(mutex);
    uint64_t tick=level.getCurrentTick().tickID;
    auto const levelPtr=reinterpret_cast<uintptr_t>(&level);
    if (activeLevel!=levelPtr || tick<lastLevelTick) {
        entries.clear();
        pending.clear();
        rejectedBudget={};
        ++generation;
        clearServerOverrides();
        activeLevel=levelPtr;
    }
    lastLevelTick=tick;
    std::unordered_set<int64_t> online;
    bool recordedServerReg=false;
    level.forEachPlayer([&](Player& p) {
        auto id=p.getEntityContext().tryGetComponent<UserEntityIdentifierComponent>();
        if (!id || p.isClientSide()) return true;
        auto const& ec = p.getEntityContext();
        uint32_t const regId = static_cast<uint32_t>(ec.mRegistry.mId);
        uint64_t const eKey = c::entityKey(regId, static_cast<uint32_t>(ec.mEntity.mRawId));
        if (!recordedServerReg) {
            setServerRegistry(regId);
            recordedServerReg = true;
        }
        auto key=p.getOrCreateUniqueID().rawID; online.insert(key);
        auto& e=entries[key];
        Scope scope{reinterpret_cast<uintptr_t>(&level),reinterpret_cast<uintptr_t>(&p),p.getRuntimeID().rawID,e.scope.generation,int(p.getDimensionId()),int(id->mClientSubId)};
        if (!e.scope.world) scope.generation=++generation;
        if (e.scope.world && (e.scope!=scope || !e.network || !id->mNetworkId->equalsTypeData(*e.network))) {
            auto rules=checks(p, e.authJump); rules.sameScope=false; e.state.desired=false;
            if (e.state.ownedIntent) execute(p,e,tick,rules);
            else if (e.hasEntityKey) setServerOverride(e.entityKey, false);
            bool const sameWorldAndConn = e.scope.world==scope.world && e.network && id->mNetworkId->equalsTypeData(*e.network);
            auto replay=e.state.sequence; e={};
            if (sameWorldAndConn) e.state.sequence=replay;
            scope.generation=++generation;
        }
        if (e.hasEntityKey && e.entityKey!=eKey) {
            setServerOverride(e.entityKey, false);
        }
        e.hasEntityKey=true; e.entityKey=eKey;
        e.scope=scope; e.network=*id->mNetworkId;
        return true;
    });
    for (auto const& request:pending) {
        auto handler=ll::service::getServerNetworkHandler();
        auto p=handler ? handler->_getServerPlayer(request.network,static_cast<SubClientId>(request.scope.subId)) : nullptr;
        if (!p) continue;
        auto found=entries.find(p->getOrCreateUniqueID().rawID);
        if (found==entries.end()) continue;
        auto& e=found->second;
        log(e,"receive",tick,fmt::format("packetSequence={} packetDesired={}",request.sequence,request.desired));
        if (request.scope!=e.scope || &p->getLevel()!=&level || int(p->getDimensionId())!=request.scope.dim || reinterpret_cast<uintptr_t>(p)!=request.scope.actor) {
            log(e,"reject",tick,"reason=scope-mismatch"); continue;
        }
        char const* reason=request.sequence<=0 ? "sequence" : e.state.accept(request.desired,uint64_t(request.sequence),tick);
        if (std::string_view(reason)!="none") log(e,"reject",tick,fmt::format("reason={} packetSequence={}",reason,request.sequence));
        else if (request.desired) {
            auto rules = checks(*p, e.authJump);
            if (!rules.allowed()) {
                e.state.desired=false;
                log(e,"reject",tick,fmt::format("reason={}",rules.reason()));
            }
        }
    }
    pending.clear();
    level.forEachPlayer([&](Player& p) {
        auto found=entries.find(p.getOrCreateUniqueID().rawID);
        if (found!=entries.end()) {
            auto& e=found->second;
            if (e.state.desired || e.state.ownedIntent || e.writtenTick!=UINT64_MAX) execute(p,e,tick,checks(p, e.authJump));
            e.authJump = false;
        }
        return true;
    });
    std::erase_if(entries,[&](auto const& pair) {
        if (online.contains(pair.first)) return false;
        if (pair.second.hasEntityKey) setServerOverride(pair.second.entityKey, false);
        return true;
    });
}

void erase(Player& p,bool disconnect) {
    uint64_t const currentKey = playerEntityKey(p);
    std::lock_guard lock(mutex);
    auto found=entries.find(p.getOrCreateUniqueID().rawID);
    if (found==entries.end()) {
        setServerOverride(currentKey, false);
        return;
    }
    auto& e=found->second;
    e.state.desired=false;
    auto rules=checks(p, e.authJump); rules.sameScope=false;
    if (e.state.ownedIntent) execute(p,e,p.getLevel().getCurrentTick().tickID,rules);
    if (e.hasEntityKey) setServerOverride(e.entityKey, false);
    setServerOverride(currentKey, false);
    log(e,"summary",p.getLevel().getCurrentTick().tickID,"reason=lifecycle",true);
    auto replay=e.state.sequence; e={}; e.state.sequence=replay; e.scope.generation=++generation;
    if (disconnect) entries.erase(found);
}

void clear() {
    std::lock_guard lock(mutex);
    entries.clear();
    pending.clear();
    rejectedBudget={};
    activeLevel=0;
    lastLevelTick=0;
    ++generation;
    clearServerOverrides();
}
} // namespace tacz::server::crawlintent
