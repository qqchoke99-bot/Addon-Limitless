#include "nbt/StackLimitProbe.h"
#include <atomic>
#include <array>
#include <chrono>
#include <mutex>
#include <type_traits>
#include <vector>
#include <Windows.h>
#include "ll/api/memory/Hook.h"
#include "ll/api/event/EventBus.h"
#include "ll/api/event/world/ServerLevelTickEvent.h"
#include "ll/api/event/server/ServerStoppingEvent.h"
#include "mc/world/item/Item.h"
#include "mc/world/item/ItemStackBase.h"
#include "mc/world/item/ItemStack.h"
#include "mc/world/item/ItemDescriptor.h"
#include "mc/world/item/InternalItemDescriptor.h"
#include "mc/world/item/components/ComponentItem.h"
#include "mc/deps/core/string/HashedString.h"
#include "nbt/AmmoItem.h"
#include "mod/TaczMod.h"
#include "pack/DescriptorProbe.h"
#include "pack/PackItems.h"
#ifdef TACZ_CLIENT
#include "client/gameplay/ClientShooter.h"
#include "ll/api/event/world/ClientLevelTickEvent.h"
#endif

namespace tacz::nbt {
namespace {
namespace probe=pack::probe;
// 0.3.28 measured every tacz:ammo inner max-stack read resolved (0 unresolved),
// so the bridge now reports the AmmoId limit; unresolved reads stay native.
constexpr bool EnforceLimit=true;
std::mutex mutex;
probe::DescriptorBridge bridge;
std::atomic<uint64_t> active=0,errors=0;
// Integrated server and client registries may have different Item allocations.
std::array<std::atomic<uintptr_t>,8> ammoItems{};
bool knownItem(uintptr_t item) {
    for (auto const& slot:ammoItems) if (item && slot.load(std::memory_order_relaxed)==item) return true;
    return false;
}
bool rememberItem(uintptr_t item) { // mutex held, only after live full-stack validation
    if (!item || knownItem(item)) return false;
    for (auto& slot:ammoItems) if (!slot.load()) { slot=item; return true; }
    return false; // bounded; extra registries fail closed, never inspect strangers
}
uint64_t generation=0;
[[maybe_unused]] uint64_t serverSerial=0;
uint64_t lastRegistration=0;
thread_local bool inspecting=false;
struct Inspect { bool previous=inspecting; Inspect(){inspecting=true;} ~Inspect(){inspecting=previous;} };
std::vector<ll::event::ListenerPtr> listeners;
bool getHook=false,itemHook=false,componentHook=false,ctorHook=false,nameCtorHook=false,cloneHook=false,assignHook=false;
uint64_t nowMs() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
uint64_t session() {
    auto token=active.load(std::memory_order_relaxed);
#ifdef TACZ_CLIENT
    if (token!=client::shooter::worldToken()) return 0;
#endif
    return token;
}
auto& logger() { return TaczMod::getInstance().getSelf().getLogger(); }
void close() {
    active=0;
    uint64_t token=0,err=0;
    {
        std::lock_guard lock(mutex);
        if (!generation) return;
        token=generation;
        err=errors.exchange(0);
        generation=0; for (auto& item:ammoItems) item=0; lastRegistration=0;
        bridge.clear();
    }
    logger().info("[stack-probe] world-exit world={} errors={} enforce={} stats=off",token,err,EnforceLimit);
}
void registerAmmoItem(uint64_t token);
void heartbeat() {
#ifdef TACZ_CLIENT
    uint64_t token=client::shooter::worldToken();
    if (!token) return; // explicit endWorld closes the matching session, not a possibly stale tick
#else
    uint64_t token=active.load();
    if (!token) token=++serverSerial;
#endif
    if (active.load() && active.load()!=token) return;
    if (active.load()==token && ammoItems[0].load()) return;
    auto now=nowMs();
    bool registerItem=false;
    {
        std::lock_guard lock(mutex);
#ifdef TACZ_CLIENT
        if (token!=client::shooter::worldToken()) return;
#endif
        if (generation && generation!=token) return;
        if (!generation) { generation=token; active=token; }
        if (!ammoItems[0].load() && (!lastRegistration || now-lastRegistration>=1000)) { lastRegistration=now; registerItem=true; }
    }
    if (registerItem) registerAmmoItem(token);
}
bool ourAmmo(Item const& item) { return item.mFullName->getString()=="tacz:ammo"; }
void registerAmmoItem(uint64_t token) {
    // MCFOLD can share the tiny getter with unrelated classes. Resolve our Item
    // through a real temporary stack before inspecting any descriptor argument
    // in that global hook. Never insert, drop or spawn this temporary stack.
    Inspect guard;
    ItemStack stack; stack.reinit("tacz:ammo",1,0);
    if (stack.isNull()) return;
    auto descriptor=stack.getDescriptor();
    auto item=descriptor.getItem();
    if (!item || !ourAmmo(*item)) return;
    {
        std::lock_guard lock(mutex);
        if (token!=generation || token!=session()) return;
        rememberItem(reinterpret_cast<uintptr_t>(item));
    }
}
void publish(ItemStackBase const& stack,ItemDescriptor const& descriptor,uint64_t token) {
    Inspect guard;
    auto impl=reinterpret_cast<uintptr_t>(descriptor.mImpl.get());
    std::optional<probe::DescriptorRecord> record;
    uintptr_t actual=0;
    if (stack.getTypeName()=="tacz:ammo") {
        auto item=descriptor.getItem();
        if (item && ourAmmo(*item)) {
            actual=reinterpret_cast<uintptr_t>(item);
            if (auto id=readAmmoId(stack)) if (auto ammo=TaczMod::getInstance().gunPacks().ammo(*id))
                record=probe::DescriptorRecord{actual,descriptor.getAuxValue(),pack::ammoStackLimit(ammo->index.stackSize),id->toString(),nowMs(),false};
        }
    }
    {
        std::lock_guard lock(mutex);
        if (token!=generation || token!=session()) return;
        rememberItem(actual);
        bridge.erase(GetCurrentThreadId(),impl);
        if (record) bridge.put(GetCurrentThreadId(),impl,std::move(*record));
    }
}
probe::Lookup lookup(uintptr_t impl,uintptr_t item,int aux,uint64_t token) {
    std::lock_guard lock(mutex);
    if (!token || token!=generation || token!=session()) return {};
    return bridge.lookup(GetCurrentThreadId(),impl,item,aux,nowMs());
}
void invalidate(ItemDescriptor const& descriptor,uint64_t token) {
    std::lock_guard lock(mutex);
    if (!token || token!=generation || token!=session()) return;
    bridge.erase(GetCurrentThreadId(),reinterpret_cast<uintptr_t>(descriptor.mImpl.get()));
}
void transfer(uintptr_t impl,probe::Lookup hit,uint64_t token) {
    std::lock_guard lock(mutex);
    if (!token || token!=generation || token!=session()) return;
    bridge.erase(GetCurrentThreadId(),impl);
    if (hit.record) { hit.record->copied=true; bridge.put(GetCurrentThreadId(),impl,std::move(*hit.record)); }
}
// Returns the AmmoId stack limit to report instead of the descriptor-only native
// value, or 0 to keep native. Only a validated bridge candidate (same Item, aux,
// thread, within the lifetime window) is enforced; anything else stays native.
int limitForDescriptor(Item const& item,ItemDescriptor const& descriptor,uint64_t token) {
    // Do not inspect Item fields or descriptor references of other/folded callers.
    if (!knownItem(reinterpret_cast<uintptr_t>(&item))) return 0;
    Inspect guard;
    auto actual=descriptor.getItem();
    if (actual!=&item) return 0;
    auto impl=reinterpret_cast<uintptr_t>(descriptor.mImpl.get());
    int aux=descriptor.getAuxValue();
    std::lock_guard lock(mutex);
    if (token!=generation || token!=session()) return 0;
    auto hit=bridge.lookup(GetCurrentThreadId(),impl,reinterpret_cast<uintptr_t>(actual),aux,nowMs());
    return EnforceLimit ? probe::descriptorLimit(hit,0) : 0;
}
static_assert(sizeof(ItemDescriptor)==16 && sizeof(InternalItemDescriptor)==24);
static_assert(std::is_same_v<decltype(&ItemStackBase::getDescriptor),ItemDescriptor (ItemStackBase::*)() const>);
LL_TYPE_INSTANCE_HOOK(ProbeDescriptor,ll::memory::HookPriority::Normal,ItemStackBase,&ItemStackBase::getDescriptor,ItemDescriptor) {
    auto token=session();
    auto descriptor=origin();
    if (token && token==session() && !inspecting) try { publish(*this,descriptor,token); } catch (...) { ++errors; }
    return descriptor;
}
using Max=uchar (Item::*)(ItemDescriptor const&) const;
using ComponentMax=uchar (ComponentItem::*)(ItemDescriptor const&) const;
static_assert(std::is_same_v<decltype(&Item::$getMaxStackSize),Max>);
static_assert(std::is_same_v<decltype(&ComponentItem::$getMaxStackSize),ComponentMax>);
LL_TYPE_INSTANCE_HOOK(ProbeItemLimit,ll::memory::HookPriority::Normal,Item,&Item::$getMaxStackSize,uchar,ItemDescriptor const& descriptor) {
    auto token=session();
    auto native=origin(descriptor);
    int limit=0;
    if (token && token==session() && !inspecting) try { limit=limitForDescriptor(*this,descriptor,token); } catch (...) { ++errors; }
    return limit>0 ? static_cast<uchar>(limit) : native;
}
LL_TYPE_INSTANCE_HOOK(ProbeComponentLimit,ll::memory::HookPriority::Normal,ComponentItem,&ComponentItem::$getMaxStackSize,uchar,ItemDescriptor const& descriptor) {
    auto token=session();
    auto native=origin(descriptor);
    int limit=0;
    if (token && token==session() && !inspecting) try { limit=limitForDescriptor(*this,descriptor,token); } catch (...) { ++errors; }
    return limit>0 ? static_cast<uchar>(limit) : native;
}
using ItemCtor=void* (ItemDescriptor::*)(Item const&,int);
using NameCtor=void* (ItemDescriptor::*)(std::string_view,int);
auto const itemCtor=static_cast<ItemCtor>(&ItemDescriptor::$ctor);
auto const nameCtor=static_cast<NameCtor>(&ItemDescriptor::$ctor);
static_assert(std::is_same_v<decltype(itemCtor),ItemCtor const> && std::is_same_v<decltype(nameCtor),NameCtor const>);
LL_TYPE_INSTANCE_HOOK(ProbeItemDescriptorCtor,ll::memory::HookPriority::Normal,ItemDescriptor,itemCtor,void*,Item const& item,int aux) {
    auto token=session(); auto result=origin(item,aux);
    if (token && !inspecting) try { invalidate(*this,token); } catch (...) { ++errors; }
    return result;
}
LL_TYPE_INSTANCE_HOOK(ProbeNameDescriptorCtor,ll::memory::HookPriority::Normal,ItemDescriptor,nameCtor,void*,std::string_view name,int aux) {
    auto token=session(); auto result=origin(name,aux);
    if (token && !inspecting) try { invalidate(*this,token); } catch (...) { ++errors; }
    return result;
}
using Clone=std::unique_ptr<ItemDescriptor::BaseDescriptor> (InternalItemDescriptor::*)() const;
static_assert(std::is_same_v<decltype(&InternalItemDescriptor::$clone),Clone>);
LL_TYPE_INSTANCE_HOOK(ProbeInternalClone,ll::memory::HookPriority::Normal,InternalItemDescriptor,&InternalItemDescriptor::$clone,std::unique_ptr<ItemDescriptor::BaseDescriptor>) {
    auto token=session(); probe::Lookup hit;
    if (token && !inspecting) try { hit=lookup(reinterpret_cast<uintptr_t>(static_cast<ItemDescriptor::BaseDescriptor const*>(this)),reinterpret_cast<uintptr_t>(mItemEntry->mItem),mItemEntry->mAuxValue,token); } catch (...) { ++errors; }
    auto result=origin();
    if (token && !inspecting) try { transfer(reinterpret_cast<uintptr_t>(result.get()),std::move(hit),token); } catch (...) { ++errors; }
    return result;
}
using Assign=ItemDescriptor& (ItemDescriptor::*)(ItemDescriptor const&);
auto const assign=static_cast<Assign>(&ItemDescriptor::operator=);
static_assert(std::is_same_v<decltype(assign),Assign const>);
LL_TYPE_INSTANCE_HOOK(ProbeDescriptorAssign,ll::memory::HookPriority::Normal,ItemDescriptor,assign,ItemDescriptor&,ItemDescriptor const& rhs) {
    auto token=session(); probe::Lookup hit;
    if (token && !inspecting) try { hit=lookup(reinterpret_cast<uintptr_t>(rhs.mImpl.get()),reinterpret_cast<uintptr_t>(rhs.getItem()),rhs.getAuxValue(),token); } catch (...) { ++errors; }
    auto& result=origin(rhs);
    if (token && !inspecting) try { transfer(reinterpret_cast<uintptr_t>(mImpl.get()),std::move(hit),token); } catch (...) { ++errors; }
    return result;
}
}
void releaseStackLimitProbe() { try { close(); } catch (...) { active=0; ++errors; } }
void clearStackLimitBridge() {
    std::lock_guard lock(mutex);
    bridge.clear();
}
void enableStackLimitProbe() {
    getHook=ProbeDescriptor::hook()==0; itemHook=ProbeItemLimit::hook()==0;
    auto itemAddress=ll::memory::resolveIdentifier(&Item::$getMaxStackSize);
    auto componentAddress=ll::memory::resolveIdentifier(&ComponentItem::$getMaxStackSize);
    bool folded=itemAddress==componentAddress;
    if (!folded) componentHook=ProbeComponentLimit::hook()==0;
    ctorHook=ProbeItemDescriptorCtor::hook()==0; nameCtorHook=ProbeNameDescriptorCtor::hook()==0;
    cloneHook=ProbeInternalClone::hook()==0; assignHook=ProbeDescriptorAssign::hook()==0;
    logger().info("[stack-probe] install getDescriptor={} Item={} ComponentItem={} folded={} itemCtor={} nameCtor={} clone={} assignment={} mode={} candidateOnly=true ttlMs=250 capacity=4096 stats=off",getHook,itemHook,componentHook,folded,ctorHook,nameCtorHook,cloneHook,assignHook,EnforceLimit ? "enforce" : "observe");
    auto& bus=ll::event::EventBus::getInstance();
    listeners.push_back(bus.emplaceListener<ll::event::ServerLevelTickEvent>([](auto&){try { heartbeat(); } catch (...) { ++errors; }}));
#ifdef TACZ_CLIENT
    listeners.push_back(bus.emplaceListener<ll::event::ClientLevelTickEvent>([](auto&){try { heartbeat(); } catch (...) { ++errors; }}));
#else
    listeners.push_back(bus.emplaceListener<ll::event::ServerStoppingEvent>([](auto&){releaseStackLimitProbe();}));
#endif
}
void disableStackLimitProbe() {
    releaseStackLimitProbe();
    auto& bus=ll::event::EventBus::getInstance();
    for (auto& listener:listeners) bus.removeListener(listener);
    listeners.clear();
    if (getHook) ProbeDescriptor::unhook(); if (itemHook) ProbeItemLimit::unhook();
    if (componentHook) ProbeComponentLimit::unhook(); if (ctorHook) ProbeItemDescriptorCtor::unhook();
    if (nameCtorHook) ProbeNameDescriptorCtor::unhook(); if (cloneHook) ProbeInternalClone::unhook();
    if (assignHook) ProbeDescriptorAssign::unhook();
    getHook=itemHook=componentHook=ctorHook=nameCtorHook=cloneHook=assignHook=false;
}
}
