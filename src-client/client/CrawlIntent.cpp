#include "client/CrawlIntent.h"
#include "client/CrawlTrial.h"
#include "client/gameplay/ClientShooter.h"
#include "server/CrawlIntent.h"
#include "gun/CrawlIntent.h"
#include "debug/CrawlProbe.h"
#include "net/CrawlConfigPacket.h"
#include "net/CrawlIntentPacket.h"
#include "nbt/GunItem.h"
#include "mod/TaczMod.h"
#include "config/RuntimeConfig.h"
#include "ll/api/service/TargetedBedrock.h"
#include "mc/client/game/ClientInstance.h"
#include "mc/client/player/LocalPlayer.h"
#include "mc/world/level/Level.h"
#include "mc/deps/ecs/gamerefs_entity/EntityContext.h"
#include "mc/deps/ecs/gamerefs_entity/EntityRegistry.h"
#include "mc/deps/vanilla_components/AABBShapeComponent.h"
#include "mc/entity/components/MoveInputComponent.h"
#include "mc/input/MoveInputState.h"
#include "mc/legacy/ActorRuntimeID.h"
#include <Windows.h>
#include <atomic>
#include <chrono>
#include <deque>
#include <mutex>

namespace tacz::client::crawlintent {
namespace {
namespace c=gun::crawlintent;
using Scope=gun::crawltrial::Scope;
std::atomic<bool> enabled{true};
std::atomic<bool> overrideActive{false};
std::mutex mutex;
c::Input input;
Scope bound;
c::Config localConfig{};
struct ServerConfigOverride {
    bool enableCrawl = true;
    bool enableCrawlWithoutGun = false;
};
std::optional<ServerConfigOverride> serverConfig;
bool sent=false,withoutGun=false,wasActive=false;
unsigned requiredModifiers=0;
struct Key { bool down,eligible; };
std::deque<Key> keys;
gun::crawltrial::diagnostics::IntentLogBudget budget;
debug::crawlprobe::ProcessRate processRate;
uint64_t sequence=0,completedTick=0,lastState=0;
size_t configListenerId=0;
uint64_t now() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
auto& logger() { return TaczMod::getInstance().getSelf().getLogger(); }
unsigned liveModifiers() noexcept {
    auto held=[](int code) { return (GetKeyState(code)&0x8000)!=0; };
    return (held(VK_LMENU)||held(VK_RMENU) ? gun::unload::Alt : 0u)
        | (held(VK_LCONTROL)||held(VK_RCONTROL) ? gun::unload::Ctrl : 0u)
        | (held(VK_LSHIFT)||held(VK_RSHIFT) ? gun::unload::Shift : 0u);
}
Scope current() {
    auto world=shooter::worldToken(); if (!world) return {};
    auto client=ll::service::getClientInstance(); if (!client || !shooter::ownsClient(&*client)) return {};
    auto p=client->getLocalPlayer(); if (!p) return {};
    DWORD process=0; auto foreground=GetForegroundWindow(); if (foreground) GetWindowThreadProcessId(foreground,&process);
    return {world,reinterpret_cast<uintptr_t>(p),reinterpret_cast<uintptr_t>(&*client),reinterpret_cast<uintptr_t>(&client->getPacketSender()),p->getRuntimeID().rawID,
        int(p->getDimensionId()),int(client->getClientSubId()),foreground && process==GetCurrentProcessId() && client->getScreenName().starts_with("hud_screen"),p->isAlive()&&!p->isDead(),p->isSpectator()};
}
void log(char const* event,std::string const& fields,bool final=false) {
    if (!(final ? budget.finish() : budget.take(now()))) return;
    if (!processRate.take(now(),final)) { ++budget.suppressed; return; }
    logger().info("[crawl-intent] side=client event={} sequence={} world={} runtime={} dim={} subId={} clientTick={} localMonotonicMs={} desired={} hold={} suppressed={} {}",
        event,sequence,bound.world,bound.runtime,bound.dim,bound.subId,completedTick,now(),input.desired,input.hold,budget.suppressed,fields);
}
bool send(bool desired,char const* reason) {
    net::CrawlIntentPacket packet{desired,static_cast<int64_t>(++sequence)};
    if (bound.subId<0) { log("send-skip","reason=no-bound-client"); return false; }
    packet.mSenderSubId=static_cast<SubClientId>(bound.subId);
    if (!packet.canSendToServer()) { log("send-skip","reason=unsupported-or-disconnected"); return false; }
    packet.sendToServer(); sent=desired;
    log("send",fmt::format("packetDesired={} reason={}",desired,reason)); return true;
}
void release(char const* reason) {
    overrideActive.store(false,std::memory_order_release);
    server::crawlintent::setClientCrawlOverride(0,0,false);
    if (sent || input.desired) send(false,reason);
    sent=false; input.clear(); keys.clear();
}
void applyEffectiveConfigLocked() {
    bool const effEnable=serverConfig ? serverConfig->enableCrawl : localConfig.enableCrawl;
    bool const effWithoutGun=serverConfig ? serverConfig->enableCrawlWithoutGun : localConfig.enableCrawlWithoutGun;
    withoutGun=effWithoutGun;
    bool const effActive=effEnable && localConfig.keyEnabled;
    enabled.store(effActive,std::memory_order_relaxed);
    if (!effActive) {
        overrideActive.store(false,std::memory_order_release);
        server::crawlintent::setClientCrawlOverride(0,0,false);
        if (sent || input.desired) send(false,"server-config-disable");
        sent=false; input.clear(); keys.clear();
        wasActive=false;
    }
}
class CrawlConfigHandler final : public ll::network::PacketHandlerBase<CrawlConfigHandler,net::CrawlConfigPacket> {
public:
    void handlePacket(NetworkIdentifier const&,NetEventCallback&,ll::network::PacketSide side,net::CrawlConfigPacket const& packet) const {
        if (side!=ll::network::PacketSide::Client) return;
        bool localHold=false;
        std::string localKey;
        {
            std::lock_guard lock(mutex);
            serverConfig=ServerConfigOverride{packet.enableCrawl,packet.enableCrawlWithoutGun};
            applyEffectiveConfigLocked();
            localHold=localConfig.holdToCrawl;
            localKey=localConfig.keyText();
        }
        logger().info("[crawl-intent] synced server crawl config enableCrawl={} enableCrawlWithoutGun={} localHoldToCrawl={} localKey={}",
            packet.enableCrawl,packet.enableCrawlWithoutGun,localHold,localKey);
    }
};
} // namespace

void applyLiveClientConfig(model::config::ClientConfig const& cfg) {
    bool const hold = cfg.holdToCrawl;
    std::string keyText = cfg.crawlKey.empty() ? std::string{"C"} : cfg.crawlKey;
    auto parsed = gun::unload::parseKey(keyText);
    bool const keyEnabled = parsed.has_value();
    gun::unload::KeyBinding keyBind = parsed.value_or(gun::unload::KeyBinding{'C', 0});
    shooter::configureCrawlKey(keyEnabled ? keyBind.text() : std::string{"Disabled"});
    std::lock_guard lock(mutex);
    localConfig.holdToCrawl = hold;
    localConfig.keyEnabled = keyEnabled;
    localConfig.crawlKey = keyBind;
    input.hold = hold;
    requiredModifiers = keyBind.modifiers;
    applyEffectiveConfigLocked();
}

void enable() {
    auto cfg=server::crawlintent::config();
    auto const clientCfg = config::clientConfig();
    auto const activeSrv = config::activeServerConfig();
    cfg.holdToCrawl = clientCfg.holdToCrawl;
    if (auto parsed = gun::unload::parseKey(clientCfg.crawlKey)) {
        cfg.keyEnabled = true;
        cfg.crawlKey = *parsed;
    } else if (clientCfg.crawlKey == "Disabled") {
        cfg.keyEnabled = false;
    }
    cfg.enableCrawl = activeSrv.enableCrawl;
    cfg.enableCrawlWithoutGun = activeSrv.enableCrawlWithoutGun;
    shooter::configureCrawlKey(cfg.keyText());
    overrideActive.store(false,std::memory_order_release);
    {
        std::lock_guard lock(mutex);
        localConfig=cfg;
        serverConfig.reset();
        input={};
        input.hold=cfg.holdToCrawl;
        requiredModifiers=cfg.crawlKey.modifiers;
        withoutGun=cfg.enableCrawlWithoutGun;
        keys.clear();
        bound={};
        sent=false;
        wasActive=false;
        budget={};
        lastState=0;
    }
    if (!configListenerId) configListenerId = config::addClientListener(applyLiveClientConfig);
    server::crawlintent::setClientCrawlOverride(0,0,false);
    enabled.store(cfg.enableCrawl && cfg.keyEnabled,std::memory_order_relaxed);
    logger().info("[crawl-intent] client enabled={} withoutGun={} holdToCrawl={} key={}",
        enabled.load(std::memory_order_relaxed),cfg.enableCrawlWithoutGun,cfg.holdToCrawl,cfg.keyText());
}

void disable() {
    if (configListenerId) {
        config::removeClientListener(configListenerId);
        configListenerId = 0;
    }
    enabled.store(false,std::memory_order_relaxed);
    overrideActive.store(false,std::memory_order_release);
    std::lock_guard lock(mutex);
    release("disable");
    input.resetSession();
    completedTick=0;
    serverConfig.reset();
    withoutGun=localConfig.enableCrawlWithoutGun;
    bound={};
    wasActive=false;
    budget={};
    server::crawlintent::setClientCrawlOverride(0,0,false);
}

bool active() { return enabled.load(std::memory_order_relaxed); }

bool isOverrideActive() { return overrideActive.load(std::memory_order_acquire); }

void clear() {
    overrideActive.store(false,std::memory_order_release);
    server::crawlintent::setClientCrawlOverride(0,0,false);
    std::lock_guard lock(mutex);
    bool const wasEnabled=active();
    serverConfig.reset();
    applyEffectiveConfigLocked();
    if (!wasEnabled && !sent && !input.desired) {
        input.resetSession();
        completedTick=0;
        keys.clear();
        bound={};
        wasActive=false;
        budget={};
        return;
    }
    release("lifecycle");
    input.resetSession();
    completedTick=0;
    bound={};
    wasActive=false;
    budget={};
}

void onFocusLost() {
    overrideActive.store(false,std::memory_order_release);
    server::crawlintent::setClientCrawlOverride(0,0,false);
    if (!active()) return;
    std::lock_guard lock(mutex);
    release("focus-lost");
    bound={};
    wasActive=false;
    budget={};
}

void refresh() {
    if (!active()) return;
    auto scope=current();
    std::lock_guard lock(mutex);
    if (!scope.valid() || scope!=bound) {
        if (bound.world!=scope.world) input.resetCooldown();
        release("scope-ui-focus-life");
        wasActive=false;
    }
    bound=scope;
}

void key(bool down,bool eligible,gun::crawltrial::diagnostics::Gates gates) {
    if (!active()) return;
    std::lock_guard lock(mutex);
    bool const shouldLog=eligible || input.desired || sent;
    // Resolve a fast release on the next tick too; never let a second edge erase it.
    if (!eligible || (!down && input.hold)) release("key-release-or-gate");
    if (eligible) {
        if (!keys.empty() && keys.back().down==down && keys.back().eligible==eligible) {
            // Coalesce OS key-repeat so holding the crawl key never hits the 16-entry queue limit.
        } else if (keys.size()<16) {
            keys.push_back({down,eligible});
        } else {
            release("key-queue-limit");
        }
    }
    if (shouldLog) log("key-event",fmt::format("down={} eligible={} gateReason={}",down,eligible,gates.reason()));
}

void tick(Level& level,uint64_t completed) {
    if (!active()) return;
    auto client=ll::service::getClientInstance();
    auto p=client && shooter::ownsClient(&*client) ? client->getLocalPlayer() : nullptr;
    std::lock_guard lock(mutex);
    if (completed<completedTick) input.resetCooldown();
    completedTick=completed;
    if (!p || &p->getLevel()!=&level || !bound.valid()) {
        release("tick-scope");
        wasActive=false;
        return;
    }
    c::Checks rules;
    rules.enabled=active();
    rules.alive=p->isAlive()&&!p->isDead();
    rules.spectator=p->isSpectator();
    rules.riding=p->getVehicle()!=nullptr;
    rules.swimming=p->isSwimming();
    rules.inWater=p->isInWater();
    rules.flying=p->isFlying();
    rules.grounded=p->isOnGround();
    rules.sleeping=p->isSleeping();
    rules.gliding=p->isGliding();
    auto const& ec=p->getEntityContext();
    if (auto move=ec.tryGetComponent<MoveInputComponent>()) {
        rules.jumping=c::hasClientJumpInput(
            move->mFlagValues->test(static_cast<std::size_t>(MoveInputComponent::Flag::Jumping)),
            move->mRawInputState->mFlagValues->test(static_cast<std::size_t>(MoveInputState::Flag::JumpDown)),
            move->mInputState->mFlagValues->test(static_cast<std::size_t>(MoveInputState::Flag::JumpDown))
        );
    }
    auto item=nbt::readGun(p->getSelectedItem());
    auto gun=item ? TaczMod::getInstance().gunPacks().gun(item->gunId) : nullptr;
    rules.gunAllowed=item ? (gun && gun->data.canCrawl) : withoutGun;
    bool const hadKeys=!keys.empty();
    for (auto const& key:keys) {
        if (input.key(key.down,key.eligible&&rules.allowed(),completed)) {
            if (!send(input.desired,"key")) input.clear();
        }
    }
    keys.clear();
    if (input.hold && input.down && requiredModifiers!=0
        && (liveModifiers() & requiredModifiers)!=requiredModifiers) {
        release("modifier-release");
    }
    if (input.hold && input.down && input.key(true,rules.allowed(),completed)) {
        if (!send(input.desired,"hold-tick")) input.clear();
    }
    if (input.desired && !rules.allowed()) release(rules.reason());
    bool const activeOverride=input.desired && rules.allowed();
    overrideActive.store(activeOverride,std::memory_order_release);
    server::crawlintent::setClientCrawlOverride(
        static_cast<uint32_t>(ec.mRegistry.mId),
        static_cast<uint32_t>(ec.mEntity.mRawId),
        activeOverride
    );
    if (hadKeys || activeOverride || wasActive) {
        auto shape=ec.tryGetComponent<AABBShapeComponent>();
        log("execute",fmt::format("canCrawl={} reason={} alive={} spectator={} riding={} swimming={} inWater={} flying={} grounded={} sleeping={} gliding={} jumping={} gunAllowed={} override={} nativeCrawl={} aabbHeight={} eyeHeight={}",
            rules.allowed(),rules.reason(),rules.alive,rules.spectator,rules.riding,rules.swimming,rules.inWater,rules.flying,rules.grounded,rules.sleeping,rules.gliding,rules.jumping,rules.gunAllowed,activeOverride,p->isCrawling(),
            shape?fmt::format("{}",p->getAABB().max.y-p->getAABB().min.y):"unavailable",shape?fmt::format("{}",p->getEyePos().y-p->getAABB().min.y):"unavailable"));
        if (activeOverride && now()-lastState>=2000 && budget.take(now(),true) && processRate.take(now(),true)) {
            lastState=now();
            logger().info("[crawl-intent] side=client event=state sequence={} world={} runtime={} dim={} clientTick={} desired={} nativeCrawl={} suppressed={}",
                sequence,bound.world,bound.runtime,bound.dim,completed,input.desired,p->isCrawling(),budget.suppressed);
        }
    }
    wasActive=activeOverride;
}
} // namespace tacz::client::crawlintent
