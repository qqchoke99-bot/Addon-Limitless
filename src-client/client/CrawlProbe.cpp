#include "client/CrawlProbe.h"
#include "client/CrawlIntent.h"
#include "client/CrawlTrial.h"
#include "debug/CrawlProbeRead.h"
#include "client/gameplay/ClientShooter.h"
#include "mod/TaczMod.h"
#include "ll/api/service/TargetedBedrock.h"
#include "mc/client/game/ClientInstance.h"
#include "mc/client/player/LocalPlayer.h"
#include "mc/world/level/Level.h"
#include "mc/entity/components/MoveInputComponent.h"
#include "mc/entity/components/RawMoveInputComponent.h"
#include <mutex>
#include <array>
#include <set>
#include <cstring>

namespace tacz::client::crawlprobe {
namespace {
namespace d=debug::crawlprobe;
std::mutex mutex;
d::Budget budget;
d::Window window;
// Tick-owned state crosses to frames as values only. Component/actor addresses
// are equality tokens; input callbacks never dereference these tokens.
struct Snapshot {
    d::Scope scope;
    uint64_t revision=0,completed=0,inputAddress=0;
    d::StateRead state;
    std::optional<uint64_t> inputTick;
};
std::optional<Snapshot> completed;
std::optional<uint64_t> lastInputTick;
std::string signature,availability="unavailable";
uint64_t frames=0;
std::thread::id tickThread;
std::array<d::SampleGate,5> inputSamples;
std::set<uint64_t> admitted;
bool inputInstalled=false,rawInstalled=false,sendInstalled=false;
auto& logger() { return TaczMod::getInstance().getSelf().getLogger(); }
void summary(char const* reason) {
    if (!window.active) return;
    auto const& c=window.counts;
    if (budget.rate.take(d::now(),true)) logger().info("[crawl-probe-summary] {} reason={} attempted={} emitted={} suppressed={} dropped={} {} inputInstalled={} rawInstalled={} sendInstalled={} windowAge={} summaryDropped={}",
        d::common("client","summary",window,budget,{},completed?std::optional<uint64_t>(completed->completed):std::nullopt,{},{},{},true,inputInstalled&&rawInstalled&&sendInstalled),reason,c.attempted,c.emitted,c.suppressed,c.dropped,availability,inputInstalled,rawInstalled,sendInstalled,budget.age,budget.summaryDropped);
    else ++budget.summaryDropped;
    window.active=false;
}
void clearValues() { completed.reset(); lastInputTick.reset(); signature.clear(); availability="unavailable"; tickThread={}; inputSamples={}; }
void set(bool value) {
    enabled.store(false);
    std::lock_guard lock(mutex); summary("toggle"); clearValues(); window={}; admitted.clear(); frames=0; budget.reset(value); enabled.store(value);
}
}
void installed(bool a,bool b,bool c) { std::lock_guard lock(mutex); inputInstalled=a; rawInstalled=b; sendInstalled=c; }
void tick(Level& level,uint64_t count) {
    if (!enabled.load(std::memory_order_relaxed)) return;
    // The event supplies the client level execution domain. Resolve its exact
    // local player on this thread, never from a cached Actor* published by frame.
    auto world=shooter::worldToken(); if (!world) { clear(); return; }
    auto client=ll::service::getClientInstance();
    if (!client || !shooter::ownsClient(&*client)) { clear(); return; }
    auto p=client->getLocalPlayer(); if (!p || &p->getLevel()!=&level) { clear(); return; }
    std::lock_guard lock(mutex); if (!enabled || budget.expired || world!=shooter::worldToken()) return;
    tickThread=std::this_thread::get_id();
    d::Scope scope{world,reinterpret_cast<uintptr_t>(p),reinterpret_cast<uintptr_t>(&*client),reinterpret_cast<uintptr_t>(&client->getPacketSender()),p->getRuntimeID().rawID,int(p->getDimensionId()),int(client->getClientSubId()),p->isAlive()&&!p->isDead()};
    if (!admitted.contains(scope.runtime) && admitted.size()>=d::Players) { ++budget.totals.dropped; return; }
    admitted.insert(scope.runtime);
    if (scope!=window.scope) {
        summary("scope"); clearValues(); window.bind(scope,++budget.life); tickThread=std::this_thread::get_id();
    }
    if (!scope.alive) { completed.reset(); return; }
    if (!budget.advanceTime(d::now())) { summary("expired"); clearValues(); return; }
    auto input=p->getEntityContext().tryGetComponent<MoveInputComponent>();
    auto state=d::read(*p); availability=state.availability;
    completed=Snapshot{scope,budget.revision,count,input?reinterpret_cast<uintptr_t>(&*input):0,std::move(state),lastInputTick};
}
void frame(IClientInstance& client,LocalPlayer& p,uint64_t world,uint64_t count,int dim,bool alive) {
    if (!enabled.load(std::memory_order_relaxed)) return;
    std::lock_guard lock(mutex); if (!enabled || budget.expired) return;
    ++frames;
    if (budget.clock.origin && !budget.advanceTime(d::now())) { summary("expired"); clearValues(); return; }
    // Identity/life scalars already read by the existing frame callback. This
    // invalidates tick values immediately when frame observes death/transfer.
    if (completed && (completed->scope.dim!=dim || completed->scope.alive!=alive || completed->scope.world!=world
        || completed->scope.client!=reinterpret_cast<uintptr_t>(&client) || completed->scope.actor!=reinterpret_cast<uintptr_t>(&p))) {
        summary("frame-scope-invalidated"); clearValues(); window.scope={}; return;
    }
    if (!completed || completed->revision!=budget.revision || completed->scope.world!=world
        || completed->scope.client!=reinterpret_cast<uintptr_t>(&client) || completed->scope.actor!=reinterpret_cast<uintptr_t>(&p)
        || completed->completed>count) return;
    // No ECS access on the render thread. Tick snapshots carry all geometry,
    // actions and flags; explicit source tick prevents pretending frame freshness.
    auto const& state=completed->state;
    bool changed=state.signature!=signature; signature=state.signature;
    if (!changed && frames%4) return;
    if (window.lastState==completed->completed) return; // same completed sample, not lost evidence
    if (!window.take(false,changed,completed->completed,d::now(),budget.rate)) return;
    logger().info("[crawl-probe-state] {} {} snapshotCompletedTick={} snapshotThreadRole=client-level-tick ecsRead=false actionPhase=client-level-tick frame={} lastSentTick={} packetTickSource=lastSentAtSnapshot-not-simulation-ack",
        d::common("client","frame-tick-snapshot",window,budget,{},completed->completed,completed->inputTick,{},state.replay),state.data,completed->completed,frames,d::value(lastInputTick));
}
void input(char const* phase,MoveInputComponent const& move,ActorDataFlagComponent const& flags,RawMoveInputComponent const* raw) {
    if (!enabled.load(std::memory_order_relaxed)) return;
    std::lock_guard lock(mutex); if (!enabled || budget.expired || !completed) return;
    if (completed->revision!=budget.revision || completed->scope.world!=shooter::worldToken()
        || completed->inputAddress!=reinterpret_cast<uintptr_t>(&move) || !window.active) { ++window.counts.dropped; return; }
    // These are legal callback arguments, not an ECS lookup through cached Actor*.
    auto f=d::rawFlags(flags);
    auto rawMove=d::bitString<27>(*move.mRawInputState->mFlagValues),currentMove=d::bitString<27>(*move.mInputState->mFlagValues),moveFlags=d::bitString<11>(*move.mFlagValues);
    auto extracted=raw?d::bitString<27>(*raw->mRawInput->mFlagValues):"unavailable";
    auto index=raw ? 2u : std::strcmp(phase,"inputHandler-pre")==0 ? 0u : 1u;
    auto& sample=inputSamples[index];
    if (!sample.sample(f+rawMove+currentMove+moveFlags+extracted,completed->completed,20)) return;
    bool priority=sample.changed;
    if (!window.take(true,priority,completed->completed,d::now(),budget.rate)) return;
    logger().info("[crawl-probe-input] {} rawMove={} currentMove={} moveFlags={} extractedRaw={} flagsRaw={} start=unavailable stop=unavailable actionsRaw=unavailable requestComponent=unavailable ecsRead=false fieldReason=callback-has-no-auth-or-ecs actionPhase={} threadMatchesTick={} rawSneakDown={} rawSprintDown={} rawJumpDown={} moveSneaking={} moveSprinting={} moveJumping={} rawSwim=unavailable",
        d::common("client",phase,window,budget,{},completed->completed,{},{},{}),rawMove,currentMove,moveFlags,extracted,f,phase,tickThread==std::this_thread::get_id(),
        move.mRawInputState->mFlagValues->test(0),move.mRawInputState->mFlagValues->test(8),move.mRawInputState->mFlagValues->test(7),move.mFlagValues->test(0),move.mFlagValues->test(1),move.mFlagValues->test(4));
}
void packet(char const* phase,PacketSender const& sender,Packet const& packet) {
    if (!enabled.load(std::memory_order_relaxed)) return;
    std::lock_guard lock(mutex); if (!enabled || budget.expired || !completed) return;
    if (packet.getId()!=MinecraftPacketIds::PlayerAuthInputPacket) return;
    if (completed->revision!=budget.revision || completed->scope.world!=shooter::worldToken()
        || completed->scope.sender!=reinterpret_cast<uintptr_t>(&sender) || completed->scope.subId!=int(packet.mSenderSubId) || !window.active) { ++window.counts.dropped; return; }
    auto const& auth=static_cast<PlayerAuthInputPacket const&>(packet);
    lastInputTick=auth.mClientTick->mValue;
    auto& sample=inputSamples[std::strcmp(phase,"send-pre")==0 ? 3:4];
    if (!sample.sample(d::bitString<66>(auth.mInputData->mContainer),completed->completed,20) && !d::transition(auth)) return;
    if (!window.take(true,d::transition(auth),completed->completed,d::now(),budget.rate)) return;
    logger().info("[crawl-probe-input] {} {} ecsRead=false threadMatchesTick={} {}",
        d::common("client",phase,window,budget,{},completed->completed,auth.mClientTick->mValue,{},{}),d::packetData(auth),tickThread==std::this_thread::get_id(),crawltrial::fields(sender,packet));
}
void clear() {
    if (!enabled.load(std::memory_order_relaxed)) return;
    std::lock_guard lock(mutex); summary("world-exit"); clearValues(); window.scope={};
}
std::string windowStatus() {
    std::lock_guard lock(mutex);
    auto remaining=enabled.load() ? budget.clock.remaining(d::now()) : 0;
    return fmt::format("diag={} diagRemainingMs={} diagExpired={} diagWaitingForPlayer={} diagInputLinesRemaining={} diagStateLinesRemaining={} diagFramesRemaining=unavailable(time-window)",
        enabled.load(),remaining,budget.expired||(enabled.load()&&!remaining),!budget.clock.origin,
        d::InputLines-window.inputs,d::StateLines-window.states);
}
void enable() {}
void disable() {
    crawltrial::clear();
    set(false);
}
}
