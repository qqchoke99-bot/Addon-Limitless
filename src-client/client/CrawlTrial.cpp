#include "client/CrawlTrial.h"
#include "client/CrawlProbe.h"
#include "client/CrawlIntent.h"
#include "mod/TaczMod.h"
#include "client/gameplay/ClientShooter.h"
#include "gun/CrawlTrial.h"
#include "ll/api/service/TargetedBedrock.h"
#include "mc/client/game/ClientInstance.h"
#include "mc/client/player/LocalPlayer.h"
#include "mc/legacy/ActorRuntimeID.h"
#include "mc/network/packet/PlayerAuthInputPacket.h"
#include "mc/world/level/Level.h"
#include <chrono>
#include <Windows.h>
#include <atomic>
#include <mutex>

namespace tacz::client::crawltrial {
namespace {
namespace t=gun::crawltrial;
namespace d=t::diagnostics;
std::atomic<bool> enabled{false};
std::mutex mutex;
t::Trial trial;
struct Injection { uint64_t tick=0,revision=0,sender=0; int subId=-1; t::Request request=t::Request::None; };
Injection last;
struct Observations {
    d::LogBudget budget;
    uint64_t injected=0,skipped=0,lastState=0;
    std::optional<uint64_t> keyMs,tick,lastInjectTick;
    std::array<uint64_t,static_cast<unsigned>(d::Skip::Count)> reasons{};
    bool active=false;
} observations;
uint64_t now() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
std::string value(std::optional<uint64_t> n) { return n ? std::to_string(*n) : "unavailable"; }
auto& logger() { return TaczMod::getInstance().getSelf().getLogger(); }
void log(char const* event,std::string const& fields,t::Scope const& scope,bool final=false) {
    auto ms=now();
    if (!(final ? observations.budget.finish() : observations.budget.take(ms))) return;
    logger().info("[crawl-trial] event={} revision={} trySequence={} clientTick={} world={} runtime={} dim={} subId={} localMonotonicMs={} {}",
        event,trial.revision,trial.requestSequence,value(observations.tick),scope.world,scope.runtime,scope.dim,scope.subId,ms,fields);
}
void summary(char const* reason) {
    if (!observations.active) return;
    auto const& r=observations.reasons;
    log("summary",fmt::format("reason={} enabled={} hold={} injected={} skipped={} suppressed={} scope-invalid={} scope-mismatch={} sender-mismatch={} subId-mismatch={} nativeStop-deferred={} non-auth-input={} no-pending={}",
        reason,trial.enabled,trial.hold,observations.injected,observations.skipped,observations.budget.suppressed,r[0],r[1],r[2],r[3],r[4],r[5],r[6]),trial.scope,true);
    observations.active=false;
}
void skip(d::Skip reason,t::Scope const& scope,std::string const& detail) {
    ++observations.skipped; ++observations.reasons[static_cast<unsigned>(reason)];
    log("skip",fmt::format("reason={} {}",d::text(reason),detail),scope);
}
t::Scope current(std::string* failure=nullptr) {
    auto world=shooter::worldToken();
    if (!world) { if (failure) *failure="world"; return {}; }
    auto client=ll::service::getClientInstance();
    if (!client || !shooter::ownsClient(&*client)) { if (failure) *failure="client"; return {}; }
    auto player=client->getLocalPlayer();
    if (!player) { if (failure) *failure="actor"; return {}; }
    DWORD process=0;
    auto foreground=GetForegroundWindow();
    if (foreground) GetWindowThreadProcessId(foreground,&process);
    return {world,reinterpret_cast<uintptr_t>(player),reinterpret_cast<uintptr_t>(&*client),
        reinterpret_cast<uintptr_t>(&client->getPacketSender()),player->getRuntimeID().rawID,
        int(player->getDimensionId()),int(client->getClientSubId()),
        foreground && process==GetCurrentProcessId() && client->getScreenName().starts_with("hud_screen"),
        player->isAlive()&&!player->isDead(),player->isSpectator()};
}
}
void disableForIntent() {
    enabled.store(false);
    std::lock_guard lock(mutex);
    summary("intent-on"); trial.set(false); last={};
}
void clear() {
    if (!enabled.load(std::memory_order_relaxed)) return;
    std::lock_guard lock(mutex);
    if (trial.pending!=t::Request::None || (trial.hold && trial.desired))
        skip(d::Skip::ScopeInvalid,trial.scope,"scopeInvalid=lifecycle-clear pending="+std::string(t::text(trial.pending)));
    trial.clear(); last={};
}
void refresh() {
    if (!enabled.load(std::memory_order_relaxed)) return;
    auto scope=current();
    std::lock_guard lock(mutex);
    if ((trial.pending!=t::Request::None || (trial.hold && trial.desired)) && (!scope.valid() || trial.scope!=scope))
        skip(scope.valid()?d::Skip::ScopeMismatch:d::Skip::ScopeInvalid,scope,"scopeInvalid="+d::invalid(scope));
    if (trial.scope!=scope || !scope.valid()) last={};
    trial.observe(scope);
}
void key(bool down,bool eligible,d::Gates gates) {
    if (!enabled.load(std::memory_order_relaxed)) return;
    std::string failure;
    auto scope=current(&failure);
    std::lock_guard lock(mutex); trial.observe(scope);
    bool edge=down && !trial.keyDown;
    trial.key(down,eligible);
    observations.keyMs=now();
    log("key-event",fmt::format("down={} edge={} eligible={} conflict={} modifiers={} textboxFocused={} inGameplay={} enabled={} gateReason={} desired={} pending={} scope.valid={} scopeInvalid={}",
        down,edge,eligible,gates.conflict,gates.modifiers,gates.textboxFocused,gates.inGameplay,trial.enabled,gates.reason(),trial.desired,t::text(trial.pending),trial.scope.valid(),failure.empty()?d::invalid(scope):failure),scope);
}
void tick(Level& level,uint64_t completed) {
    if (!enabled.load(std::memory_order_relaxed)) return;
    // Existing level-tick callback only; never read ECS/native pose on the frame or input thread.
    auto client=ll::service::getClientInstance();
    auto p=client && shooter::ownsClient(&*client) ? client->getLocalPlayer() : nullptr;
    bool valid=p && &p->getLevel()==&level;
    std::lock_guard lock(mutex);
    observations.tick=completed;
    auto ms=now();
    if (!trial.enabled || ms-observations.lastState<2000) return;
    observations.lastState=ms;
    log("trial-state",fmt::format("enabled={} hold={} desired={} pending={} scope.valid={} scopeInvalid={} lastInjectTick={} injected={} skipped={} nativeCrawl={}",
        trial.enabled,trial.hold,trial.desired,t::text(trial.pending),trial.scope.valid(),d::invalid(trial.scope),value(observations.lastInjectTick),observations.injected,observations.skipped,
        valid ? fmt::format("{}",p->isCrawling()) : "unavailable"),trial.scope);
}
void inject(PacketSender const& sender,Packet& packet) {
    if (!enabled.load(std::memory_order_relaxed)) return;
    if (packet.getId()!=MinecraftPacketIds::PlayerAuthInputPacket) {
        std::lock_guard lock(mutex);
        if (trial.enabled && (trial.pending!=t::Request::None || (trial.hold && trial.desired)))
            skip(d::Skip::NonAuth,trial.scope,fmt::format("sender={} subId={} pending={}",reinterpret_cast<uintptr_t>(&sender),int(packet.mSenderSubId),t::text(trial.pending)));
        return;
    }
    auto scope=current();
    std::lock_guard lock(mutex);
    if (!enabled.load(std::memory_order_relaxed)) return;
    auto& auth=static_cast<PlayerAuthInputPacket&>(packet);
    auto before=trial;
    bool start=auth.mInputData->mContainer.test(40),stop=auth.mInputData->mContainer.test(41);
    auto request=trial.inject(scope,reinterpret_cast<uintptr_t>(&sender),int(packet.mSenderSubId),auth.mInputData->mContainer.test(41));
    t::apply(auth.mInputData->mContainer,request);
    last={auth.mClientTick->mValue,trial.revision,reinterpret_cast<uintptr_t>(&sender),int(packet.mSenderSubId),request};
    observations.tick=auth.mClientTick->mValue;
    if (request!=t::Request::None) {
        ++observations.injected; observations.lastInjectTick=auth.mClientTick->mValue;
        log("inject",fmt::format("packetInputTick={} sender={} subId={} request={} original40={} original41={} nativeStop={}",
            auth.mClientTick->mValue,reinterpret_cast<uintptr_t>(&sender),int(packet.mSenderSubId),t::text(request),start,stop,stop),scope);
    } else if (before.pending!=t::Request::None || (before.hold && before.desired)) {
        skip(d::explain(before,scope,reinterpret_cast<uintptr_t>(&sender),int(packet.mSenderSubId),stop),scope,
            fmt::format("packetInputTick={} sender={} subId={} pending={} scopeInvalid={} nativeStop={}",auth.mClientTick->mValue,reinterpret_cast<uintptr_t>(&sender),int(packet.mSenderSubId),t::text(before.pending),d::invalid(scope),stop));
    }
}
std::string fields(PacketSender const& sender,Packet const& packet) {
    if (!enabled.load(std::memory_order_relaxed)) return "tryRequest=none tryInjected=false tryRevision=0 tryHold=false";
    std::lock_guard lock(mutex);
    auto const& auth=static_cast<PlayerAuthInputPacket const&>(packet);
    auto request=last.revision==trial.revision && last.tick==auth.mClientTick->mValue
        && last.sender==reinterpret_cast<uintptr_t>(&sender) && last.subId==int(packet.mSenderSubId) ? last.request : t::Request::None;
    return fmt::format("tryRequest={} tryInjected={} tryRevision={} tryHold={} trySequence={}",t::text(request),request!=t::Request::None,trial.revision,trial.hold,trial.requestSequence);
}
}
