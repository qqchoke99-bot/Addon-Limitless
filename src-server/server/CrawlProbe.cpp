#include "server/CrawlProbe.h"
#include "debug/CrawlProbeRead.h"
#include "mod/TaczMod.h"
#include "mc/world/level/Level.h"
#include "mc/world/level/Tick.h"
#include "mc/entity/components/ServerPlayerCurrentMovementComponent.h"
#include "mc/entity/components/UserEntityIdentifierComponent.h"
#include <map>
#include <mutex>

namespace tacz::server::crawlprobe {
namespace {
namespace d=debug::crawlprobe;
std::mutex mutex;
d::Budget budget;
struct Entry {
    d::Window window;
    std::string signature,availability="unavailable";
    std::optional<uint64_t> received;
    std::string input;
    d::SampleGate sample;
    std::optional<NetworkIdentifier> network;
};
std::map<uintptr_t,Entry> players;
std::thread::id tickThread;
uintptr_t levelIdentity=0;
uint64_t generation=0,serverTick=0;
bool hookInstalled=false;
auto& logger() { return TaczMod::getInstance().getSelf().getLogger(); }
void summary(Entry& e,char const* reason) {
    if (!e.window.active) return;
    auto const& c=e.window.counts;
    if (budget.rate.take(d::now(),true)) logger().info("[crawl-probe-summary] {} reason={} attempted={} emitted={} suppressed={} dropped={} globalDropped={} {} windowAge={} summaryDropped={} actorDataObservation=unavailable",
        d::common("server","summary",e.window,budget,serverTick,{},{},{},{},true,hookInstalled),reason,c.attempted,c.emitted,c.suppressed,c.dropped,budget.totals.dropped,e.availability,budget.age,budget.summaryDropped);
    else ++budget.summaryDropped;
    e.window.active=false; e.received.reset(); e.input.clear(); e.signature.clear(); e.sample={}; e.availability="unavailable"; e.network.reset();
}
void retireAll(char const* reason) { for (auto& [key,e]:players) summary(e,reason); }
}
void installed(bool value) { std::lock_guard lock(mutex); hookInstalled=value; }
void setEnabled(bool value) {
    enabled.store(false);
    std::lock_guard lock(mutex);
    retireAll("toggle"); players.clear(); budget.reset(value); tickThread={};
    enabled.store(value);
    d::Window control;
    if (budget.rate.take(d::now(),true)) logger().info("[crawl-probe-summary] {} reason=control enabled={} attempted=0 emitted=0 suppressed=0 dropped=0 maxPlayers=64 windowMs=90000 waitingForPlayer=true inputLines=1024 stateLines=4000 linesPerSecond=128 summaryDropped={} actorDataObservation=unavailable",
        d::common("server","control",control,budget,{},{},{},{},{},false,hookInstalled),value,budget.summaryDropped);
}
std::string status() {
    std::lock_guard lock(mutex);
    return fmt::format("crawlprobe={} revision={} world={} players={} ageMs={}/90000 remainingMs={} waitingForPlayer={} expired={} installed={} dropped={} summaryDropped={} (client: /taczcrawl diag 1)",enabled.load(),budget.revision,generation,players.size(),budget.age,budget.clock.remaining(d::now()),!budget.clock.origin,budget.expired||!budget.clock.remaining(d::now()),hookInstalled,budget.totals.dropped,budget.summaryDropped);
}
void beginTick(Level& level) {
    if (!enabled.load(std::memory_order_relaxed)) return;
    std::lock_guard lock(mutex); if (!enabled) return;
    auto identity=reinterpret_cast<uintptr_t>(&level);
    if (identity!=levelIdentity) { retireAll("world-change"); levelIdentity=identity; ++generation; }
    // ServerLevelTickEvent is the existing pre-native-subTick execution domain.
    // Record it before *any* crawl ECS reads, including receive observations.
    tickThread=std::this_thread::get_id(); serverTick=level.getCurrentTick().tickID;
    if (budget.clock.origin && !budget.advanceTime(d::now())) retireAll("expired");
}
void tick(Player const& p) {
    if (!enabled.load(std::memory_order_relaxed)) return;
    std::lock_guard lock(mutex);
    if (!enabled || budget.expired || tickThread!=std::this_thread::get_id()) return;
    if (!budget.advanceTime(d::now())) { retireAll("expired"); return; }
    auto actor=reinterpret_cast<uintptr_t>(&p);
    if (!players.contains(actor) && players.size()>=d::Players) { ++budget.totals.dropped; return; }
    auto& e=players[actor]; auto& w=e.window;
    auto id=p.getEntityContext().tryGetComponent<UserEntityIdentifierComponent>();
    auto networkHash=id ? id->mNetworkId->getHash() : 0;
    d::Scope scope{generation,actor,0,networkHash,p.getRuntimeID().rawID,int(p.getDimensionId()),id?int(id->mClientSubId):-1,p.isAlive()&&!p.isDead()};
    if (w.scope!=scope) { summary(e,"scope"); w.bind(scope,++budget.life); e.received.reset(); e.input.clear(); e.signature.clear(); }
    e.network=id ? std::optional<NetworkIdentifier>(*id->mNetworkId) : std::nullopt;
    if (!scope.alive) return;
    auto state=d::read(p); e.availability=state.availability;
    auto current=p.getEntityContext().tryGetComponent<ServerPlayerCurrentMovementComponent>();
    std::optional<uint64_t> update=current ? std::optional<uint64_t>(current->mCurrentUpdate->mClientTick->mValue) : std::nullopt;
    bool changed=state.signature!=e.signature; e.signature=state.signature;
    if (!w.take(false,changed,serverTick,d::now(),budget.rate)) return;
    logger().info("[crawl-probe-state] {} {} actionPhase=pre-native-subTick currentUpdateSource=component-not-proof-of-consumption currentStart={} currentStop={} lastReceivedTick={} receivedBits={} {}",
        d::common("server","pre-native-subTick",w,budget,serverTick,{},update,update,state.replay,true,hookInstalled),state.data,
        current ? fmt::format("{}",current->mCurrentUpdate->mInputData->mContainer.test(40)) : "unavailable",
        current ? fmt::format("{}",current->mCurrentUpdate->mInputData->mContainer.test(41)) : "unavailable",d::value(e.received),e.input.empty()?"unavailable":e.input,
        current ? "currentUpdateComponent=present":"currentUpdateComponent=absent");
}
void received(Player const& p,NetworkIdentifier const& source,PlayerAuthInputPacket const& packet,uint64_t receiptTick) {
    if (!enabled.load(std::memory_order_relaxed)) return;
    std::lock_guard lock(mutex);
    if (!enabled || budget.expired) return;
    // Never dereference p/ECS on an unverified packet-dispatch thread. Compare
    // the address and subclient against the last tick's owned scalar identity.
    auto it=players.find(reinterpret_cast<uintptr_t>(&p));
    if (it==players.end()) { ++budget.totals.dropped; return; }
    auto& e=it->second; auto& w=e.window;
    if (!w.active || int(packet.mSenderSubId)!=w.scope.subId || !e.network || !source.equalsTypeData(*e.network)) { ++w.counts.dropped; return; }
    e.received=packet.mClientTick->mValue; e.input=d::bitString<66>(packet.mInputData->mContainer);
    if (!e.sample.sample(e.input,serverTick,20) && !d::transition(packet)) return;
    if (!w.take(true,d::transition(packet),serverTick,d::now(),budget.rate)) return;
    logger().info("[crawl-probe-input] {} {} receiptTick={} ecsRead=false threadMatchesTick={} identitySource=native-network-dispatch+exact-network-copy senderSource=networkHash",
        d::common("server","received-pre-native",w,budget,receiptTick,{},packet.mClientTick->mValue,{},{},true,hookInstalled),d::packetData(packet),receiptTick,tickThread==std::this_thread::get_id());
}
void erase(Player const& p) {
    if (!enabled.load(std::memory_order_relaxed)) return;
    std::lock_guard lock(mutex);
    if (auto it=players.find(reinterpret_cast<uintptr_t>(&p));it!=players.end()) { summary(it->second,"lifecycle"); it->second.window.scope={}; it->second.network.reset(); }
}
void clear() {
    if (!enabled.load(std::memory_order_relaxed)) return;
    std::lock_guard lock(mutex); retireAll("world-stop"); levelIdentity=0; ++generation;
}
}
