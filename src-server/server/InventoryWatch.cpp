#include "server/InventoryWatch.h"
#include "debug/InventoryWatch.h"
#include "mod/TaczMod.h"
#include "nbt/GunItem.h"
#include "ll/api/event/EventBus.h"
#include "ll/api/event/ListenerBase.h"
#include "ll/api/event/player/PlayerJoinEvent.h"
#include "ll/api/event/player/PlayerDisconnectEvent.h"
#include "ll/api/event/player/PlayerDieEvent.h"
#include "ll/api/event/player/PlayerRespawnEvent.h"
#include "ll/api/event/server/ServerStoppingEvent.h"
#include "ll/api/event/world/ServerLevelTickEvent.h"
#include "ll/api/service/Bedrock.h"
#include "mc/world/Container.h"
#include "mc/world/ContainerContentChangeListener.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/actor/player/Inventory.h"
#include "mc/world/item/ItemStack.h"
#include "mc/world/level/Level.h"
#include "mc/deps/nbt/CompoundTag.h"
#include <atomic>
#include <chrono>
#include <deque>
#include <mutex>
#include <thread>
#include <Windows.h>

namespace tacz::server::invwatch {
namespace {
namespace pure=debug::invwatch;
using Clock=std::chrono::steady_clock;
std::atomic<bool> enabled=false;
std::atomic<bool> running=false;
std::atomic<uint64_t> ticks=0;
std::atomic<DWORD> serverThread=0;
DWORD threadId() noexcept { return GetCurrentThreadId(); }
uint64_t nextBinding=0;
uint64_t bindingGeneration() noexcept { return nextBinding==UINT64_MAX ? 0 : ++nextBinding; }
std::vector<ll::event::ListenerPtr> listeners;
std::mutex recordsMutex;
std::deque<std::string> records;
uint64_t queueDropped=0;
uint64_t sequence=0;
pure::RateLimit rate;
auto& logger() { return TaczMod::getInstance().getSelf().getLogger(); }
uint64_t second() { return std::chrono::duration_cast<std::chrono::seconds>(Clock::now().time_since_epoch()).count(); }
void record(std::string line) {
    if (!enabled) return;
    std::lock_guard lock(recordsMutex);
    if (records.size()<256) records.push_back(std::move(line)+" seq="+std::to_string(++sequence));
    else ++queueDropped;
}
void flush() {
    std::deque<std::string> pending;
    uint64_t dropped;
    { std::lock_guard lock(recordsMutex); pending.swap(records); dropped=queueDropped; queueDropped=0; }
    auto now=second();
    // Exactly one summary per second, in the reserved 64th line.
    static uint64_t summarySecond=0;
    rate.suppressed+=dropped;
    if (summarySecond!=now) {
        summarySecond=now;
        if (auto count=rate.takeSuppressed()) logger().info("[invwatch] event=suppressed count={} evidenceIncomplete=1",count);
    }
    for (auto const& line:pending) if (rate.allow(now)) logger().info("{}",line);
}
std::string itemFields(ItemStack const& item) {
    auto gun=nbt::readGun(item);
    auto hash=item.mUserData ? pure::stableHash(item.mUserData->toSnbt(SnbtFormat::Minimize)) : 0;
    return " itemId="+(item.isNull() ? std::string("air") : item.getTypeName())
        +" gunId="+(gun ? gun->gunId.toString() : "-")+" count="+std::to_string(int(item.mCount))
        +" hasUserData="+std::to_string(bool(item.mUserData))+" userDataHash="+std::to_string(hash);
}
struct RemovedContext final : Bedrock::PubSub::SubscriptionContext {
    std::shared_ptr<pure::Lifetime> lifetime;
    explicit RemovedContext(std::shared_ptr<pure::Lifetime> lifetime):lifetime(std::move(lifetime)) {}
    ~RemovedContext() override { lifetime->live=false; }
    void to_string(std::string& text) override { text="tacz-invwatch"; }
};
struct Binding final : ContainerContentChangeListener {
    Player* player;
    Inventory* inventory;
    int64_t playerKey;
    uint64_t id=bindingGeneration();
    int dimension;
    int slotCount;
    std::string name;
    std::shared_ptr<pure::Lifetime> lifetime=std::make_shared<pure::Lifetime>();
    std::unique_ptr<Bedrock::PubSub::Subscription> removed;
    pure::Revisions revisions;
    gun::unload::SlotIdentity identity{id};
    std::mutex revisionMutex;
    std::atomic<uint64_t> holdGeneration=0;
    explicit Binding(Player& owner):player(&owner),inventory(&owner.getInventory()),
        playerKey(owner.getOrCreateUniqueID().rawID),dimension(static_cast<int>(owner.getDimensionId())),
        slotCount(inventory->getContainerSize()),name(owner.getRealName()) {
        if (!id) { inventory=nullptr; lifetime->live=false; return; }
        // Direct initialization deliberately avoids Subscription's MCNAPI move assignment.
        auto* connector=inventory->getContainerRemovedConnector();
        if (!connector) {
            inventory=nullptr; lifetime->live=false;
            record(prefix()+" event=register-refused reason=no-removed-connector");
            return;
        }
        removed.reset(new Bedrock::PubSub::Subscription(connector->connect([this] {
            inventory=nullptr;
            lifetime->retire();
            try { record(prefix()+" event=removed"); } catch (...) {}
        },Bedrock::PubSub::ConnectPosition::AtFront,std::make_unique<RemovedContext>(lifetime))));
        inventory->addContentChangeListener(this);
        try { record(prefix()+" event=register container=inventory"); } catch (...) {}
    }
    std::string prefix() const { return "[invwatch] player="+std::to_string(playerKey)+" binding="+std::to_string(id); }
    void detach(char const* reason) noexcept {
        auto* old=inventory;
        inventory=nullptr;
        // Context teardown observes publisher destruction even if containerRemoved
        // was not dispatched. Never dereference an expired container on a later tick.
        if (old && lifetime->retire()) old->removeContentChangeListener(this);
        try { if (old) record(prefix()+" event=detach reason="+reason); } catch (...) {}
    }
    ~Binding() override { detach("binding-destroy"); removed.reset(); }
    void containerContentChanged(int slot) noexcept override {
        try {
            uint64_t revision;
            bool main=threadId()==serverThread.load();
            auto mark=pure::writeMark;
            unsigned unknown=0;
            { std::lock_guard lock(revisionMutex);
              identity.notify(slot,main,mark.container==inventory,mark.slot,mark.depth,mark.reason,
                  mark.notifications ? *mark.notifications : unknown);
              if (slot<0 || slot>=slotCount) identity.revoked=true;
              if (!enabled) return;
              revision=revisions.next(slot); }
            std::string line=prefix()+" event=callback slot="+std::to_string(slot)
                +" selected="+std::to_string(main && lifetime->live && inventory && player ? player->getSelectedItemSlot() : -1)
                +" thread="+(main ? "server" : "other")
                +" threadId="+std::to_string(threadId())
                +" tick="+std::to_string(ticks.load())+" holdGeneration="+std::to_string(holdGeneration.load())
                +" slotRevision="+std::to_string(revision)+" modWrite="+mark.reason
                +" writeSlot="+std::to_string(mark.slot)+" writeDepth="+std::to_string(mark.depth)
                +" writeContainerMatch="+std::to_string(mark.container==inventory)
                +" phase=callback-current";
            if (main && inventory && lifetime->live && slot>=0 && slot<inventory->getContainerSize())
                line+=itemFields(inventory->getItem(slot));
            else line+=" itemId=? gunId=? count=? hasUserData=? userDataHash=? unsafeReadSkipped=1";
            record(std::move(line));
        } catch (...) { std::lock_guard lock(recordsMutex); ++queueDropped; }
    }
};
pure::Registry<int64_t,Binding> bindings;
void writeObservation(pure::WriteMark const& mark,bool enter) noexcept {
    if (!enabled) return;
    if (threadId()!=serverThread.load()) return;
    try {
        bindings.each([&](int64_t,Binding& binding) {
            if (!binding.inventory || !binding.lifetime->live || mark.container!=binding.inventory) return;
            auto line=binding.prefix()+" event="+(enter ? "write-enter" : "write-exit")
                +" slot="+std::to_string(mark.slot)+" modWrite="+mark.reason
                +" writeDepth="+std::to_string(mark.depth)+" tick="+std::to_string(ticks.load());
            if (mark.slot>=0 && mark.slot<binding.inventory->getContainerSize())
                line+=itemFields(binding.inventory->getItem(mark.slot));
            record(std::move(line));
        });
    } catch (...) { std::lock_guard lock(recordsMutex); ++queueDropped; }
}
void attach(Player& player) {
    if (!running || !player.isAlive() || player.isDead()) return;
    auto key=player.getOrCreateUniqueID().rawID;
    auto* old=bindings.find(key);
    bool revoked=false;
    if (old) { std::lock_guard lock(old->revisionMutex); revoked=old->identity.revoked; }
    if (old && (old->player!=&player || old->inventory!=&player.getInventory() || !old->lifetime->live
        || old->dimension!=static_cast<int>(player.getDimensionId()) || revoked)) {
        // An expired publisher has already disabled dereferencing of its container.
        bindings.detach(key); old=nullptr;
    }
    if (!old) bindings.attach(key,[&] { return std::make_unique<Binding>(player); });
}
void detach(Player& player,char const* reason) {
    auto key=player.getOrCreateUniqueID().rawID;
    if (auto* binding=bindings.find(key)) binding->detach(reason);
    bindings.detach(key);
}
}
void observeHold(Player& player,uint64_t generation) {
    if (!running) return;
    if (auto* binding=bindings.find(player.getOrCreateUniqueID().rawID)) binding->holdGeneration=generation;
}
void setEnabled(bool value) {
    if (value==enabled) return;
    if (!running) enable();
    enabled=value;
    pure::writeObserver=value ? writeObservation : nullptr;
    if (value) { record("[invwatch] event=enabled sharedProductionBinding=1 linesPerSecond=64"); flush(); }
}
gun::unload::SlotStamp stamp(Player& player) {
    if (!running || threadId()!=serverThread.load() || !player.isAlive() || player.isDead()) return {};
    auto* binding=bindings.find(player.getOrCreateUniqueID().rawID);
    int slot=player.getSelectedItemSlot();
    if (!binding || !binding->lifetime->live || slot<0 || slot>8 || binding->player!=&player
        || binding->inventory!=&player.getInventory() || binding->dimension!=static_cast<int>(player.getDimensionId())) return {};
    std::lock_guard lock(binding->revisionMutex);
    if (binding->identity.revoked) return {};
    return {binding->id,binding->identity.replacement[slot],slot};
}
bool matches(Player& player,gun::unload::SlotStamp const& value) {
    return value && stamp(player)==value;
}
void enable() {
    if (running.exchange(true)) return;
    serverThread=threadId();
    auto& bus=ll::event::EventBus::getInstance();
    listeners.push_back(bus.emplaceListener<ll::event::PlayerJoinEvent>([](auto& event) { attach(event.self()); }));
    listeners.push_back(bus.emplaceListener<ll::event::PlayerDisconnectEvent>([](auto& event) { detach(event.self(),"disconnect"); }));
    listeners.push_back(bus.emplaceListener<ll::event::PlayerDieEvent>([](auto& event) { detach(event.self(),"die"); }));
    listeners.push_back(bus.emplaceListener<ll::event::PlayerRespawnEvent>([](auto& event) { detach(event.self(),"respawn-before"); }));
    listeners.push_back(bus.emplaceListener<ll::event::ServerStoppingEvent>([](auto&) {
        bindings.clear(); // keep lifecycle listeners for the next integrated world
        enabled=false; pure::writeObserver=nullptr;
    }));
    listeners.push_back(bus.emplaceListener<ll::event::ServerLevelTickEvent>([](auto& event) {
        serverThread=threadId(); ++ticks;
        event.level().forEachPlayer([](Player& player) { attach(player); return true; });
        if (enabled) flush();
    }));
    if (auto level=ll::service::getLevel()) level->forEachPlayer([](Player& player) { attach(player); return true; });
}
void dump() {
    if (!enabled) return;
    if (auto level=ll::service::getLevel()) level->forEachPlayer([](Player& player) {
        auto& inventory=player.getInventory();
        for (int slot=0;slot<inventory.getContainerSize();++slot)
            record("[invwatch] event=dump player="+std::to_string(player.getOrCreateUniqueID().rawID)
                +" slot="+std::to_string(slot)+itemFields(inventory.getItem(slot)));
        return true;
    });
    flush();
}
void disable() {
    running=false;
    enabled=false;
    pure::writeObserver=nullptr;
    bindings.clear();
    auto& bus=ll::event::EventBus::getInstance();
    for (auto& listener:listeners) bus.removeListener(listener);
    listeners.clear();
    flush();
    // Summary is retained across toggles if the current second's cap is exhausted.
}
}
