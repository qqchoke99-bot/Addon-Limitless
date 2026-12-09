#include "client/render/CampfireTrail.h"
#include "client/render/TrailBreadcrumb.h"
#include "model/TrailParticle.h"

#include <atomic>
#include <chrono>
#include <mutex>
#include <stdexcept>
#include <type_traits>
#include "mc/client/game/IClientInstance.h"
#include "mc/client/player/LocalPlayer.h"
#include "mc/client/particlesystem/particle/ParticleEmitterActual.h"
#include "mc/deps/core/file/PathView.h"
#include "mc/deps/core/resource/ResourceLocation.h"
#include "mc/deps/json/Value.h"
#include "mc/resources/ResourcePackManager.h"
#include "mc/util/MolangScriptArg.h"
#include "mc/util/MolangSerializer.h"
#include "mc/util/MolangVariableMap.h"
#include "mc/world/ParticleSystemInterface.h"
#include "mod/TaczMod.h"
#include "client/gameplay/ClientShooter.h"

namespace tacz::client::campfiretrail {
namespace {
namespace c=model::campfiretrail;
namespace d=trailbreadcrumb;
using Clock=std::chrono::steady_clock;
using Named=void(ParticleSystemInterface::*)(HashedString const&,Vec3 const&,MolangVariableMap const&);
static_assert(std::is_same_v<decltype(&ParticleSystemInterface::addParticleEffect),Named>);
static_assert(std::is_copy_constructible_v<MolangVariableMap>);
static_assert(std::is_same_v<decltype(&MolangVariableMap::clear),MolangVariableMap&(MolangVariableMap::*)()>);
using Load=bool(ResourcePackManager::*)(ResourceLocation const&,std::string&) const;
static_assert(std::is_same_v<decltype(static_cast<Load>(&ResourcePackManager::load)),Load>);
static_assert(int(ResourceFileSystem::UserPackage)==0);
static_assert(std::is_constructible_v<ResourceLocation,Core::PathView,ResourceFileSystem>);
struct Stats {
    uint64_t requests=0,dropped=0,invalid=0,appends=0,nativeAppends=0,apiNs=0,apiMaxNs=0,peakPerTick=0,thisTick=0;
    c::SubmitCosts submit;
};
struct State {
    c::Budget budget;
    Stats stats;
    uint64_t tick=0,lastLogTick=0;
    c::Preparation preparation;
    int64_t lastLogMs=0;
    bool failed=false,reported=false,checked=false;
    std::string reason;
};
State state;
std::atomic<bool> observing=false;
bool diagnosticsReady=false;
// The existing initializer hook only uses this lock, never the ammo lock. No
// observer lock is held over native API dispatch or resource loading.
std::mutex mutex;
auto& log() { return TaczMod::getInstance().getSelf().getLogger(); }
int64_t nowMs() { return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count(); }
void fail(char const* reason) { if (!state.failed) { state.failed=true; state.reason=reason; } }
void report() {
    if (!state.failed || state.reported) return;
    state.reported=true;
    d::failure(state.preparation.epoch(),state.reason);
    log().warn("[campfire-trail] named disabled for this scope: {}; future candidates use native enum; no replay of dispatched requests",state.reason);
}
float get(MolangVariableMap const& map,char const* name) {
    HashedString key(name); auto const& value=map.getMolangVariable(key.getHash(),key.c_str());
    return value.mType==MolangScriptArgType::Float ? value.mPOD.mFloat : std::numeric_limits<float>::quiet_NaN();
}
void set(MolangVariableMap& map,char const* name,float value,unsigned sample=0) {
    TACZ_TRAIL_WRITE(sample,"map.set.before",0,name);
    HashedString key(name); map.setMolangVariable(key.getHash(),key.c_str(),MolangScriptArg(value),false);
    if (get(map,name)!=value) throw std::runtime_error("trail Molang roundtrip failed");
    TACZ_TRAIL_WRITE(sample,"map.set.after",0,name);
}
void checkResources(IClientInstance& client,unsigned sample) {
    TACZ_TRAIL_WRITE(sample,"resource.manager.before");
    auto& packs=client.getResourcePackManager();
    TACZ_TRAIL_WRITE(sample,"resource.manager.after");
    std::string bytes; bool loaded=false;
    {
        TACZ_TRAIL_WRITE(sample,"resource.json.location.before");
        ResourceLocation location(Core::PathView(c::Resource),ResourceFileSystem::UserPackage);
        TACZ_TRAIL_WRITE(sample,"resource.json.location.after",0,"fileSystem=UserPackage(0)");
        loaded=c::readResource(bytes,[&](std::string& output) {
            TACZ_TRAIL_WRITE(sample,"resource.load.before",0,"outputBytes="+std::to_string(output.size()));
            return packs.load(location,output);
        });
        TACZ_TRAIL_WRITE(sample,"resource.load.after",0,"loaded="+std::to_string(loaded)+" outputBytes="+std::to_string(bytes.size()));
        TACZ_TRAIL_WRITE(sample,"resource.json.location.destroy.before");
    }
    TACZ_TRAIL_WRITE(sample,"resource.json.location.destroy.after");
    if (!loaded)
        throw std::runtime_error("trail particle resource missing from active RP stack");
    TACZ_TRAIL_WRITE(sample,"resource.json.parse.before");
    auto j=nlohmann::json::parse(bytes);
    auto error=model::trailparticle::validate(j,c::Effect);
    if (!error.empty()) throw std::runtime_error(error);
    TACZ_TRAIL_WRITE(sample,"resource.schema.after",0,"structural=true nativeRegistry=unverified MolangCompile=unverified");
    TACZ_TRAIL_WRITE(sample,"resource.json.parse.after");
    {
        TACZ_TRAIL_WRITE(sample,"resource.texture.location.before");
        ResourceLocation location(Core::PathView("textures/particle/campfire_smoke.png"),ResourceFileSystem::UserPackage);
        TACZ_TRAIL_WRITE(sample,"resource.texture.location.after",0,"fileSystem=UserPackage(0)");
        loaded=c::readResource(bytes,[&](std::string& output) {
            TACZ_TRAIL_WRITE(sample,"resource.load.before",0,"outputBytes="+std::to_string(output.size()));
            return packs.load(location,output);
        });
        TACZ_TRAIL_WRITE(sample,"resource.load.after",0,"loaded="+std::to_string(loaded)+" outputBytes="+std::to_string(bytes.size()));
        TACZ_TRAIL_WRITE(sample,"resource.texture.location.destroy.before");
    }
    TACZ_TRAIL_WRITE(sample,"resource.texture.location.destroy.after");
    if (!loaded || bytes.empty())
        throw std::runtime_error("trail smoke texture missing from active RP stack");
    // Source presence is not proof that the engine parsed/appended it. The
    // bounded initializer acknowledgment below also catches silent no-appends.
}
// The source remains alive until the caller sets the final request token, just
// as in the validated submission path. Warmup uses this exact construction too;
// no retained/shared map, dummy emitter, particle request or budget reservation.
std::unique_ptr<MolangVariableMap> prepareMap(std::optional<MolangVariableMap>& vars,
    c::Parameters const& params,int ageOffsetTicks,unsigned sample) {
    auto source=[&] {
        TACZ_TRAIL_WRITE(sample,"map.jsonArray.before");
        Json::Value array(Json::ValueType::ArrayValue);
        TACZ_TRAIL_WRITE(sample,"map.jsonArray.after");
        TACZ_TRAIL_WRITE(sample,"map.deserialize.before");
        auto result=MolangSerializer::deserializeVariableMap(array);
        TACZ_TRAIL_WRITE(sample,"map.deserialize.after");
        TACZ_TRAIL_WRITE(sample,"map.jsonArray.destroy.before");
        return result;
    }();
    TACZ_TRAIL_WRITE(sample,"map.jsonArray.destroy.after");
    if (!source || !source->mVariables->empty()) throw std::runtime_error("native empty Molang map creation failed");
    set(*source,c::Token,-123.f,sample);
    TACZ_TRAIL_WRITE(sample,"map.copy.before"); vars.emplace(*source); TACZ_TRAIL_WRITE(sample,"map.copy.after");
    TACZ_TRAIL_WRITE(sample,"map.clear.before"); vars->clear(); TACZ_TRAIL_WRITE(sample,"map.clear.after");
    if (!vars->mVariables->empty() || get(*source,c::Token)!=-123.f) throw std::runtime_error("Molang copy/clear invariant failed");
    set(*vars,"variable.tacz_trail_vx",float(params.velocity.x),sample);
    set(*vars,"variable.tacz_trail_vy",float(params.velocity.y),sample);
    set(*vars,"variable.tacz_trail_vz",float(params.velocity.z),sample);
    set(*vars,"variable.tacz_trail_life",float(params.life),sample);
    set(*vars,"variable.tacz_trail_age_offset",float(ageOffsetTicks*.05),sample);
    return source;
}
c::PreparationScope preparationScope(IClientInstance& client) {
    auto* player=client.getLocalPlayer(); auto* level=client.getLevel();
    if (!shooter::ownsClient(&client) || !player || !level) return {};
    return {shooter::worldToken(),TaczMod::getInstance().gunPacks().generation(),
        reinterpret_cast<uintptr_t>(&client),reinterpret_cast<uintptr_t>(level),int(player->getDimensionId())};
}
void prepare(IClientInstance& client) {
    auto scope=preparationScope(client);
    std::optional<uint64_t> ticket;
    {
        std::lock_guard lock(mutex);
        ticket=state.preparation.begin(scope,c::Enabled && !state.failed && diagnosticsReady);
        if (!ticket) return;
        state.checked=false;
    }
    auto start=nowMs(); int64_t resourcesMs=0,mapMs=0;
    std::string error;
    try {
        checkResources(client,0);
        resourcesMs=nowMs()-start;
        auto mapStart=nowMs();
        {
            std::optional<MolangVariableMap> vars;
            {
                auto source=prepareMap(vars,c::Parameters{{0,0,0},4.95},1,0);
                set(*vars,c::Token,1.f); // local map only: no issued token/lease
            }
            vars.reset();
            HashedString effect(c::Effect); // prepare the name, never call particle API
        }
        mapMs=nowMs()-mapStart;
    } catch (std::exception const& e) { error=e.what(); }
    catch (...) { error="native preflight exception"; }
    auto current=preparationScope(client);
    std::lock_guard lock(mutex);
    if (!state.preparation.finish(*ticket,current,error.empty())) return;
    state.checked=error.empty();
    if (!error.empty()) { fail(error.c_str()); report(); return; }
    d::prepared(*ticket,resourcesMs,mapMs,nowMs()-start);
}
void clearLocked() {
    state.preparation.clear(); state.budget.settlePending();
    observing.store(false,std::memory_order_release);
    state.failed=false; state.reported=false; state.checked=false; state.reason.clear();
    // Retain leases across scope/reload/stop. No assumption of native cleanup.
}
} // namespace
c::Route route(model::ammo::ParticleConfig const& config) {
    std::lock_guard lock(mutex);
    auto result=c::route(config.name,config.lifetime,c::Enabled,state.failed||!state.checked||state.preparation.reloading()||!diagnosticsReady);
    if (result==c::Route::Skip) ++state.stats.invalid;
    report(); return result;
}
bool dropRemainingIfFull(unsigned remaining) {
    std::lock_guard lock(mutex);
    if (state.budget.available()) return false;
    state.stats.dropped+=remaining; return true;
}
void rememberNativeAppend(int life) {
    std::lock_guard lock(mutex);
    // The owning ammo tick already passed the same shared capacity gate. Native
    // enum calls are accounted only on their existing synchronous append result.
    state.budget.reserveNative(state.tick,nowMs(),life);
    ++state.stats.nativeAppends;
}
void initializeDiagnostics() {
    auto ready=d::initialize(TaczMod::getInstance().getSelf().getDataDir());
    std::lock_guard lock(mutex); diagnosticsReady=ready;
    if (!ready) { fail("synchronous breadcrumb file unavailable; named route stays disabled"); report(); }
    else log().info("[campfire-trail] diagnostic build=0.4.23 collision=off firstSegment=next-tick detailedBreadcrumbs={} lifecycleAndFirstFailureOnly=true",model::trailbreadcrumb::Detailed);
}
uint32_t reserveReplay(int life) {
    std::lock_guard lock(mutex);
    if (state.failed || !state.checked || state.preparation.reloading() || !diagnosticsReady) return 0;
    return state.budget.reserve(state.tick,nowMs(),life);
}
void cancelReserved(uint32_t token) {
    std::lock_guard lock(mutex); state.budget.cancelBeforeDispatch(token);
}
Result submit(IClientInstance& client,ParticleSystemInterface* system,model::ammo::Candidate const& candidate,int life,unsigned routeSample) {
    return submit(client,system,candidate,life,routeSample,0,0);
}
Result submit(IClientInstance& client,ParticleSystemInterface* system,model::ammo::Candidate const& candidate,int life,unsigned routeSample,uint32_t reservedToken,int ageOffsetTicks,int64_t deadlineMs) {
    // First local, last destroyed: includes map/native preparation, API and map
    // destruction on every return/exception; excludes only its own aggregation.
    c::SubmitTimer timing([] { return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count()); },
        [](uint64_t ns) { std::lock_guard lock(mutex); state.stats.submit.add(ns); });
    auto sample=d::submit();
    TACZ_TRAIL_WRITE(sample,"submit.enter",0,"routeSample="+std::to_string(routeSample)+" lifeTicks="+std::to_string(life));
    auto params=c::parameters(candidate.velocity,life,ageOffsetTicks);
    if (!params || !c::validPosition(candidate.position)) {
        std::lock_guard lock(mutex); ++state.stats.invalid;
        if (reservedToken) state.budget.cancelBeforeDispatch(reservedToken);
        return Result::Dropped;
    }
    uint64_t epoch;
    {
        std::lock_guard lock(mutex);
        if (!reservedToken && !state.budget.tokensAvailable()) fail("exact Molang request token space exhausted; restart client to reenable named");
        if (!c::Enabled || state.failed || !state.checked || state.preparation.reloading() || !diagnosticsReady || !shooter::ownsClient(&client)) {
            if (reservedToken) state.budget.cancelBeforeDispatch(reservedToken);
            report(); return Result::Native;
        }
        epoch=state.preparation.epoch();
        if (reservedToken ? !state.budget.pendingToken(reservedToken) : !state.budget.available()) { ++state.stats.dropped; return Result::Dropped; }
    }
    // No dispatch yet: these failures can safely fall back for this candidate.
    std::optional<MolangVariableMap> vars;
    uint32_t token=reservedToken;
    try {
        if (!system) throw std::runtime_error("particle provider unavailable");
        TACZ_TRAIL_WRITE(sample,"checkResources.cached");
        // Same native-owned deserialize/copy/clear route validated by ParticleProbe.
        // Keep the temporary JSON value's original lifetime (destroy before map setup).
        auto source=prepareMap(vars,*params,ageOffsetTicks,sample);
        {
            std::lock_guard lock(mutex);
            if (epoch!=state.preparation.epoch() || state.preparation.reloading() || !state.checked || state.failed) {
                if (reservedToken) state.budget.cancelBeforeDispatch(reservedToken);
                return Result::Native;
            }
            if (!token) token=state.budget.reserve(state.tick,nowMs(),life);
            if (!token) { ++state.stats.dropped; return Result::Dropped; }
            observing.store(true,std::memory_order_release);
        }
        d::bind(sample,token);
        set(*vars,c::Token,float(token),sample);
        TACZ_TRAIL_WRITE(sample,"map.source.destroy.before",token);
    } catch (std::exception const& e) {
        TACZ_TRAIL_WRITE(sample,"prepare.exception",token,e.what());
        std::lock_guard lock(mutex); if (token) state.budget.cancelBeforeDispatch(token);
        observing.store(state.budget.pending(),std::memory_order_release);
        if (epoch==state.preparation.epoch()) { fail(e.what()); report(); } return Result::Native;
    } catch (...) {
        TACZ_TRAIL_WRITE(sample,"prepare.native-exception",token);
        std::lock_guard lock(mutex); if (token) state.budget.cancelBeforeDispatch(token);
        observing.store(state.budget.pending(),std::memory_order_release);
        if (epoch==state.preparation.epoch()) { fail("native preparation exception"); report(); } return Result::Native;
    }
    TACZ_TRAIL_WRITE(sample,"map.source.destroy.after",token);
    bool error=false;
    uint64_t ns=0;
    {
        TACZ_TRAIL_WRITE(sample,"effectName.before",token);
        HashedString effect(c::Effect);
        TACZ_TRAIL_WRITE(sample,"effectName.after",token);
        Vec3 position{float(candidate.position.x),float(candidate.position.y),float(candidate.position.z)};
        TACZ_TRAIL_WRITE(sample,"addParticleEffect.before",token);
        {
            std::lock_guard lock(mutex);
            if (epoch!=state.preparation.epoch() || state.preparation.reloading() || !state.checked || state.failed) {
                state.budget.cancelBeforeDispatch(token);
                observing.store(state.budget.pending(),std::memory_order_release);
                return Result::Native;
            }
            // Even warm submissions can stall (including diagnostic disk I/O).
            // Never rebase or extend a captured replay's deadline.
            if (deadlineMs && nowMs()>deadlineMs) {
                state.budget.cancelBeforeDispatch(token);
                observing.store(state.budget.pending(),std::memory_order_release);
                d::failure(epoch,"submit-rejected-deadline");
                ++state.stats.dropped; return Result::Deadline;
            }
        }
        auto start=Clock::now();
        try { system->addParticleEffect(effect,position,*vars); }
        catch (...) { error=true; }
        ns=uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now()-start).count());
        TACZ_TRAIL_WRITE(sample,error ? "addParticleEffect.exception" : "addParticleEffect.after",token);
        TACZ_TRAIL_WRITE(sample,"effectName.destroy.before",token);
    }
    TACZ_TRAIL_WRITE(sample,"effectName.destroy.after",token);
    {
        std::lock_guard lock(mutex);
        ++state.stats.requests; ++state.stats.thisTick; state.stats.apiNs+=ns; state.stats.apiMaxNs=std::max(state.stats.apiMaxNs,ns);
        if (error && epoch==state.preparation.epoch()) { fail("named API exception (possibly dispatched)"); report(); }
    }
    // void return/exception cannot prove no queued emitter. Never replay this
    // token via enum; latch switches following candidates to native instead.
    TACZ_TRAIL_WRITE(sample,"map.vars.destroy.before",token); vars.reset(); TACZ_TRAIL_WRITE(sample,"map.vars.destroy.after",token);
    TACZ_TRAIL_WRITE(sample,"submit.return",token);
    return Result::Submitted;
}
void tick(IClientInstance& client,uint64_t tick) {
    prepare(client); // owning client tick only, before metadata/first-segment capture
    std::lock_guard lock(mutex); auto ms=nowMs(); state.tick=tick;
    if (state.budget.advance(tick,ms)) fail("no initializer acknowledgment within 20 ticks AND 1 second");
    observing.store(state.budget.pending(),std::memory_order_release);
    report();
    state.stats.peakPerTick=std::max(state.stats.peakPerTick,state.stats.thisTick); state.stats.thisTick=0;
    state.stats.submit.finishTick();
    if (tick-state.lastLogTick<20 || ms-state.lastLogMs<1000) return;
    state.lastLogTick=tick; state.lastLogMs=ms;
    auto const& s=state.stats;
    if (s.requests || s.dropped || s.invalid || s.appends || s.nativeAppends || s.submit.calls)
        log().info("[campfire-trail] tick={} namedRequests={} peakNamedRequestsPerTick={} capDropped={} invalidLifeOrVector={} observedNamedAppends={} nativeFallbackAppends={} localEstimatedLiveRequests={} softCap={} peakLive={} apiTotalUs={} apiMaxUs={} submitCalls={} submitTotalUs={} submitMaxUs={} peakTickSubmitUs={} fallback={} nativeCounts=unread visibility=unobserved",
            tick,s.requests,s.peakPerTick,s.dropped,s.invalid,s.appends,s.nativeAppends,state.budget.size(),c::Maximum,state.budget.peakLive(),double(s.apiNs)/1000.,double(s.apiMaxNs)/1000.,
            s.submit.calls,double(s.submit.totalNs)/1000.,double(s.submit.maxNs)/1000.,double(s.submit.peakTickNs)/1000.,state.failed);
    state.stats={}; state.budget.resetPeak();
}
void clear() {
    std::lock_guard lock(mutex); clearLocked();
}
void resourceReload(bool inProgress) {
    std::lock_guard lock(mutex); clearLocked(); state.preparation.reload(inProgress);
}
Capture capture(ParticleSystem::ParticleEmitterActual& emitter) noexcept {
    try {
        if (!c::Enabled || !observing.load(std::memory_order_acquire)) return {};
        auto attempt=d::captureAttempt();
        TACZ_TRAIL_WRITE(attempt,"capture.name.before");
        auto const& name=emitter.getEffectName().getString();
        d::effectName(name);
        bool match=name==c::Effect;
        TACZ_TRAIL_WRITE(attempt,"capture.name.after",0,match ? "match=true" : "match=false");
        if (!match) return {};
        TACZ_TRAIL_WRITE(attempt,"capture.map.before");
        auto value=get(emitter.mMolangVariableMap.get(),c::Token);
        TACZ_TRAIL_WRITE(attempt,"capture.map.after");
        if (!std::isfinite(value) || value<1 || value>c::LastToken || std::floor(value)!=value) return {};
        auto token=uint32_t(value);
        auto sample=d::claim(token,model::trailbreadcrumb::Phase::Capture);
        TACZ_TRAIL_WRITE(sample,"capture.hit",token);
        return {token,sample};
    } catch (...) { return {}; }
}
void observed(uint32_t token,bool appended) noexcept {
    try {
        if (!token) return;
        auto sample=d::claim(token,model::trailbreadcrumb::Phase::Observed);
        TACZ_TRAIL_WRITE(sample,"observed.enter",token,appended ? "appended=true" : "appended=false");
        {
            std::lock_guard lock(mutex);
            if (!state.budget.acknowledge(token)) return;
            observing.store(state.budget.pending(),std::memory_order_release);
            if (appended) ++state.stats.appends;
            else fail("initializer appended no particle");
        }
        TACZ_TRAIL_WRITE(sample,"observed.after",token);
    } catch (...) {}
}
} // namespace tacz::client::campfiretrail
