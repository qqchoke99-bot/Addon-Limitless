#include "client/render/AmmoEffects.h"
#include "client/render/CampfireTrail.h"
#include "client/render/TrailBreadcrumb.h"
#include "client/render/GunRenderer.h"
#include "config/RuntimeConfig.h"

#include <array>
#include <chrono>
#include <climits>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <set>
#include <type_traits>
#include <unordered_map>
#include <variant>
#include <stb_image.h>
#include "ll/api/memory/Hook.h"
#include "ll/api/service/TargetedBedrock.h"
#include "mc/client/game/ClientInstance.h"
#include "mc/client/gui/GuiData.h"
#include "mc/client/multiplayer/ClientLevel.h"
#include "mc/client/particle/Particle.h"
#include "mc/client/player/LocalPlayer.h"
#include "mc/client/gui/screens/ScreenContext.h"
#include "mc/client/particlesystem/particle/CommonParticle.h"
#include "mc/client/particlesystem/particle/ParticleEmitterActual.h"
#include "mc/world/ParticleProvider.h"
#include "mc/world/ParticleSystemInterface.h"
#include "mc/client/renderer/ActorShaderManager.h"
#include "mc/client/renderer/BaseActorRenderContext.h"
#include "mc/client/renderer/RenderMaterialGroup.h"
#include "mc/client/renderer/game/ItemInHandRenderer.h"
#include "mc/client/renderer/SupplementaryFieldAutoGenerationMode.h"
#include "mc/client/renderer/Tessellator.h"
#include "mc/client/renderer/TextureGroup.h"
#include "mc/client/renderer/blockactor/BlockActorRenderDispatcher.h"
#include "mc/client/renderer/blockactor/MovingBlockActorRenderer.h"
#include "mc/client/renderer/game/LevelRendererPlayer.h"
#include "mc/common/Globals.h"
#include "mc/deps/ecs/gamerefs_entity/EntityContext.h"
#include "mc/entity/components/ActorRotationComponent.h"
#include "mc/legacy/ActorRuntimeID.h"
#include "mc/deps/core/container/Blob.h"
#include "mc/deps/core/file/PathView.h"
#include "mc/deps/core/image/Image.h"
#include "mc/deps/core/image/ImageFormat.h"
#include "mc/deps/core/image/ImageUsage.h"
#include "mc/deps/core/math/Matrix.h"
#include "mc/deps/core/math/Vec2.h"
#include "mc/deps/core/math/Vec4.h"
#include "mc/deps/core/resource/ResourceFileSystem.h"
#include "mc/deps/core/resource/ResourceLocation.h"
#include "mc/deps/core/renderer/RenderMaterialInfo.h"
#include "mc/deps/core/string/HashedString.h"
#include "mc/deps/core_graphics/ImageBuffer.h"
#include "mc/deps/core_graphics/enums/PrimitiveMode.h"
#include "mc/deps/minecraft_renderer/framebuilder/FrameBuilder.h"
#include "mc/deps/minecraft_renderer/renderer/Mesh.h"
#include "mc/deps/minecraft_renderer/renderer/MeshData.h"
#include "mc/deps/minecraft_renderer/renderer/BedrockTexture.h"
#include "mc/deps/minecraft_renderer/renderer/BedrockTextureData.h"
#include "mc/deps/minecraft_renderer/renderer/MaterialPtr.h"
#include "mc/deps/minecraft_renderer/renderer/TexturePtr.h"
#include "mc/deps/minecraft_renderer/resources/ClientTexture.h"
#include "mc/deps/minecraft_renderer/resources/ServerTexture.h"
#include "mc/deps/renderer/Camera.h"
#include "mc/deps/renderer/MatrixStack.h"
#include "mc/world/level/BlockSource.h"
#include "mc/world/level/block/Block.h"
#include "mc/world/level/block/BlockRenderLayer.h"
#include "mc/world/level/block/BrightnessPair.h"
#include "mc/world/level/block/actor/BlockActorRendererId.h"
#include "client/gameplay/ClientShooter.h"
#include "model/AmmoVisual.h"
#include "gun/TracerCounter.h"
#include "model/AmmoDiagnostic.h"
#include "model/TracerDiagnostic.h"
#include "model/FirstSegment.h"
#include "model/BulletHole.h"
#include "model/PackedUV.h"
#include "model/RenderResourceKey.h"
#include "net/AmmoVisualPacket.h"
#include "pack/AmmoVisualAssets.h"
#include "mod/TaczMod.h"

namespace tacz::client::ammo {
namespace {
namespace a=model::ammo;
namespace f=model::firstsegment;
int64_t firstNowMs() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
using E=ParticleSystem::ParticleEmitterActual;
using Access=ParticleSystem::ComponentAccessParticleEmitter;
using Emit=void(E::*)(ParticleSystem::ParticleEffect const&,Vec3 const&,Vec3 const&,float,float);
static_assert(std::is_same_v<decltype(&E::_emitNewParticle),Emit>);
using Texture=std::variant<std::monostate,mce::TexturePtr,mce::ClientTexture,mce::ServerTexture>;
auto& log() { return TaczMod::getInstance().getSelf().getLogger(); }
Vec3 native(glm::dvec3 v) { return {float(v.x),float(v.y),float(v.z)}; }
glm::dvec3 vector(Vec3 const& v) { return {v.x,v.y,v.z}; }
glm::vec2 interpolatedRotation(LocalPlayer const& player, float alpha) {
    if (auto rot=std::as_const(player.getEntityContext()).tryGetComponent<ActorRotationComponent>()) {
        return a::interpolateActorRotation({rot->mRotPrev->x,rot->mRotPrev->y},{rot->mRot->x,rot->mRot->y},alpha);
    }
    auto const& rot=player.getRotation();
    return {rot.x,rot.z};
}
struct Emission {
    std::string_view effect;
    glm::dvec3 velocity;
    int lifetime;
    bool appended=false,busy=false;
    bool diagnostic=false,entered=false;
    size_t liveBefore=0,liveAfter=0,maximum=0;
    int64_t lifetimeNs=0;
    double positionError=0;
    glm::dvec3 position{};
};
thread_local Emission* request=nullptr;
struct RequestScope {
    Emission* previous;
    explicit RequestScope(Emission& r):previous(request) { request=&r; }
    ~RequestScope() { request=previous; }
};
struct HitEmission {
    std::span<HitParticleSpec const> specs;
    size_t consumed=0;
    bool busy=false;
};
thread_local HitEmission* hitRequest=nullptr;
struct HitRequestScope {
    HitEmission* previous;
    explicit HitRequestScope(HitEmission& r):previous(hitRequest) { hitRequest=&r; }
    ~HitRequestScope() { hitRequest=previous; }
};
bool matches(Access& emitter) {
    return request && !request->busy && shooter::worldToken()
        && emitter.getEffectName().getString()==request->effect;
}
LL_TYPE_INSTANCE_HOOK(AmmoInitialize,ll::memory::HookPriority::Normal,E,
    &E::_emitNewParticle,void,ParticleSystem::ParticleEffect const& effect,
    Vec3 const& offset,Vec3 const& velocity,float scale,float alpha) {
    auto* active=matches(*this) ? request : nullptr;
    auto* hitActive=(!active && hitRequest && !hitRequest->busy && shooter::worldToken()) ? hitRequest : nullptr;
    auto trail=campfiretrail::capture(*this);
    auto trailToken=trail.token;
    TACZ_TRAIL_WRITE(trail.sample,"initializer.sizeBefore.before",trailToken);
    size_t trailBefore=trailToken ? mParticles->size() : 0;
    TACZ_TRAIL_WRITE(trail.sample,"initializer.sizeBefore.after",trailToken);
    size_t before=active ? mParticles->size() : 0;
    size_t hitBefore=hitActive ? mParticles->size() : 0;
    struct Restore {
        Emission* active;
        HitEmission* hitActive;
        ~Restore() {
            if (active) active->busy=false;
            if (hitActive) hitActive->busy=false;
        }
    } restore{active,hitActive};
    if (active) active->busy=true; // nested native effect emissions are not ours
    if (hitActive) hitActive->busy=true;
    TACZ_TRAIL_WRITE(trail.sample,"initializer.origin.before",trailToken);
    origin(effect,offset,velocity,scale,alpha); // always unchanged and first
    TACZ_TRAIL_WRITE(trail.sample,"initializer.origin.after",trailToken);
    if (trailToken) {
        TACZ_TRAIL_WRITE(trail.sample,"initializer.sizeAfter.before",trailToken);
        bool appended=mParticles->size()>trailBefore;
        TACZ_TRAIL_WRITE(trail.sample,"initializer.sizeAfter.after",trailToken);
        campfiretrail::observed(trailToken,appended);
    }
    if (hitActive) {
        auto& particles=mParticles.get();
        if (particles.size()>hitBefore) {
            size_t const appended=particles.size()-hitBefore;
            size_t const remaining=hitActive->consumed<hitActive->specs.size() ? (hitActive->specs.size()-hitActive->consumed) : 0;
            size_t const keep=std::min(appended,remaining);
            for (size_t i=0;i<keep;++i) {
                auto const& spec=hitActive->specs[hitActive->consumed++];
                auto& particle=particles[hitBefore+i];
                particle.mPosition=native(spec.position);
                particle.mPositionPrev=particle.mPosition.get();
                particle.mVelocity=native(spec.velocity*20.);
                particle.mVelocityPrev=particle.mVelocity.get();
                if (spec.lifetimeTicks && *spec.lifetimeTicks>0) {
                    particle.mParticleLifetime=std::chrono::nanoseconds{int64_t(*spec.lifetimeTicks)*50000000LL};
                }
                if (spec.color) {
                    particle.mColor=mce::Color{spec.color->r,spec.color->g,spec.color->b,particle.mColor->a};
                    particle.mColorPrev=particle.mColor.get();
                }
                if (spec.scale && *spec.scale>0.f) {
                    auto const cur=particle.mRenderSize.get();
                    if (cur.x>0.f && cur.y>0.f) {
                        particle.mRenderSize=Vec2{cur.x**spec.scale,cur.y**spec.scale};
                    } else {
                        particle.mRenderSize=Vec2{0.1f**spec.scale,0.1f**spec.scale};
                    }
                    particle.mRenderSizePrev=particle.mRenderSize.get();
                }
            }
            if (appended>keep) {
                particles.resize(hitBefore+keep);
            }
        }
        return;
    }
    if (!active) return;
    auto& particles=mParticles.get();
    active->entered=true;
    if (active->diagnostic) {
        active->liveBefore=before; active->liveAfter=particles.size();
        active->maximum=mMaxNumParticles;
    }
    // Native origin appends its one particle before running component/event
    // callbacks. Recursive emissions can append after it, so adjust only this
    // invocation's first append; the nested hook is intentionally suppressed.
    if (particles.size()>before) {
        auto& particle=particles[before];
        particle.mVelocity=native(active->velocity*20.); // Java blocks/tick -> Bedrock blocks/sec
        particle.mVelocityPrev=particle.mVelocity.get();
        particle.mParticleLifetime=std::chrono::nanoseconds{int64_t(active->lifetime)*50000000LL};
        active->appended=true;
        if (active->diagnostic) {
            active->lifetimeNs=particle.mParticleLifetime->count();
            active->positionError=glm::length(vector(particle.mPosition.get())-active->position);
        }
    }
}
struct Visual {
    a::Message message;
    a::Rotation rotation;
    pack::AmmoVisualAssets assets;
    glm::vec3 tracerColour{1};
    glm::dvec3 velocity{};
    glm::dvec3 simPrevPos{},simPos{};
    glm::dvec3 terminalFrom{},terminalTo{};
    int rotationAge=-1,particleAge=-1,simAge=-1;
    uint64_t seen=0;
    bool driven=false,diagnostic=false,drawLogged=false;
    bool actorRemoved=false;
    f::CaptureGate firstGate;
    gun::tracer::FirstPersonLock firstTracer;
    model::tracerdiag::Shot tracerDiagnostic;
    bool velocityFallback=true;

    void markRemoved() {
        actorRemoved=true;
    }
};
struct Asset {
    bool failed=false;
    glm::vec3 colour{1};
    pack::LoadedAmmoModel cpu;
    std::optional<mce::TexturePtr> texture;
    std::unique_ptr<ResourceLocation> location;
    std::unique_ptr<ResourceLocation> mersLocation;
    std::weak_ptr<mce::TextureGroup> owner;
    std::map<int,std::unique_ptr<mce::Mesh>> meshes; // sampled sky0..15
    std::unordered_map<uint16_t,std::unique_ptr<mce::Mesh>> tracerMeshes;
};
struct State {
    std::map<uint64_t,Visual> visuals;
    std::vector<std::pair<uint64_t,a::Message>> inbox;
    std::map<std::pair<pack::ResourceId,pack::ResourceId>,std::unique_ptr<Asset>> assets;
    std::set<std::string> diagnostics;
    a::Reservations reservations;
    f::Machine firstSegments;
    uint64_t firstCaptured=0,firstReplayed=0,firstCandidates=0,firstLastLogTick=0;
    std::map<std::string,uint64_t> firstDropped;
    int64_t firstLastLogMs=0;
    std::optional<model::RenderResourceKey> resources;
    std::optional<mce::MaterialPtr> tracerEnergyMaterial;
    std::array<std::vector<std::unique_ptr<mce::Mesh>>, 3> deferredTracerMeshes;
    uint64_t drawFrame=0;
    uint64_t world=0,tick=0,pack=0,textureSerial=0;
    int dimension=0;
    a::DiagnosticShots diagnostic;
    model::tracerdiag::Budget tracerDiagnostic;
    std::chrono::steady_clock::time_point tracerDeadline{};
    std::chrono::steady_clock::time_point deadline{},rearm{};
    bool enabled=false,failed=false;
    bool tracerForce=false,tracerFailed=false,tracerFirstPerson=true;
};
auto& state=*new State;
std::recursive_mutex mutex;
bool initializedHook=false;
std::mt19937_64 random{std::random_device{}()};
void firstDrop(char const* reason) { ++state.firstDropped[reason]; }
void cancelFirstLocked(uint64_t serial,f::DropReason reason) {
    if (state.firstSegments.cancel(serial,reason)) firstDrop(f::reasonName(reason));
}
void firstSummary() {
    auto now=firstNowMs();
    if (state.tick-state.firstLastLogTick<20 || now-state.firstLastLogMs<1000) return;
    state.firstLastLogTick=state.tick; state.firstLastLogMs=now;
    if (state.firstCaptured || state.firstReplayed || !state.firstDropped.empty()) {
        std::string reasons;
        for (auto const& [reason,count]:state.firstDropped) reasons+=reason+":"+std::to_string(count)+",";
        log().info("[ammo-first-segment] captured={} replayed={} namedRequests={} pending={} dropped={} historicalPosition=true lifeDebitTicks=1",
            state.firstCaptured,state.firstReplayed,state.firstCandidates,state.firstSegments.pendingCount(),reasons);
    }
    state.firstCaptured=state.firstReplayed=state.firstCandidates=0; state.firstDropped.clear();
}
f::Identity firstIdentity(Visual const& v) {
    return {state.world,state.pack,v.message.serial,v.message.runtime,state.dimension,v.message.unique};
}
void release() {
    state.tracerEnergyMaterial.reset();
    for (auto& frameMeshes : state.deferredTracerMeshes) frameMeshes.clear();
    for (auto& [key,asset]:state.assets) {
        asset->meshes.clear(); asset->tracerMeshes.clear(); asset->texture.reset();
        if (auto owner=asset->owner.lock();owner) {
            if (asset->location) owner->unloadTexture(*asset->location,false);
            if (asset->mersLocation) owner->unloadTexture(*asset->mersLocation,false);
        }
    }
    state.assets.clear(); state.resources.reset(); state.tracerFailed=false;
    for (auto& [serial,v]:state.visuals) v.firstTracer={};
}
void diagnosticSummary(uint64_t serial,a::DiagnosticShot const& d,char const* reason) {
    log().info("[ammo-client-summary] serial={} runtime={} unique={} driverAge={} driverTick={} metadataAge={} metadataTick={} metadataApplied={} actorAge={} actorTick={} eligibleAge={} eligibleTick={} callbacks={} missingMetadata={} missingActor={} duplicateAge={} lines={} reason={}",
        serial,d.runtime,d.unique,d.driverAge,d.driverTick,d.metadataAge,d.metadataTick,d.metadataApplied,
        d.actorAge,d.actorTick,d.eligibleAge,d.eligibleTick,d.callbacks,d.missingMetadata,d.missingActor,d.duplicateAge,d.lines,reason);
}
void finishDiagnostics(char const* reason) {
    for (auto const& [serial,d]:state.diagnostic.shots) if (!d.finished) diagnosticSummary(serial,d,reason);
    state.diagnostic.clear();
    for (auto& [serial,v]:state.visuals) v.diagnostic=false;
}
void finishDiagnostic(uint64_t serial,char const* reason) {
    auto it=state.diagnostic.shots.find(serial); if (it==state.diagnostic.shots.end()) return;
    if (it->second.finished) return;
    diagnosticSummary(serial,it->second,reason);
    it->second.finished=true;
    // Retain bounded identity until rearm/expiry; late metadata cannot consume another slot.
}
bool diagnosticWindow() { return std::chrono::steady_clock::now()<state.deadline; }
void metadataArrived(a::Message const& m) {
    if (m.removed || !diagnosticWindow()) return;
    if (state.visuals.contains(m.serial) && !state.diagnostic.find(m.serial,m.runtime,m.unique)) return;
    auto* d=state.diagnostic.observe(m.serial,m.runtime,m.unique,state.tick); if (!d || d->metadataAge>=0) return;
    d->metadataAge=m.age; d->metadataTick=state.tick;
    log().info("[ammo-client-arrival] serial={} runtime={} unique={} phase=metadata-inbox tick={} age={} owner={} dimension={} speedPerTick={}",
        m.serial,m.runtime,m.unique,state.tick,m.age,m.owner,m.dimension,glm::length(m.velocity));
}
void clearLocked() {
    for (auto const& [serial,v]:state.visuals) cancelFirstLocked(serial,f::DropReason::Scope);
    state.firstSegments.clear();
    campfiretrail::clear();
    finishDiagnostics("scope-clear");
    release(); state.visuals.clear(); state.inbox.clear(); state.reservations.clear();
    state.diagnostics.clear(); state.world=0; state.failed=false; state.tracerForce=false; state.tracerFirstPerson=true;
    state.tracerDiagnostic.arm(0); state.tracerDeadline={};
}
void sync(int dimension) {
    auto world=shooter::worldToken(); auto generation=TaczMod::getInstance().gunPacks().generation();
    if (state.world && (state.world!=world || state.dimension!=dimension || state.pack!=generation)) clearLocked();
    state.world=world; state.dimension=dimension; state.pack=generation;
}
class Handler final:public ll::network::PacketHandlerBase<Handler,net::AmmoVisualPacket> {
public:
    void handlePacket(NetworkIdentifier const&,NetEventCallback&,ll::network::PacketSide,net::AmmoVisualPacket const& p) const {
        auto world=shooter::worldToken(); if (!world || !p.message) return;
        std::lock_guard lock(mutex);
        if (state.enabled && world==shooter::worldToken()) {
            if (p.message->removed) {
                if (auto it=state.visuals.find(p.message->serial);it!=state.visuals.end() &&
                    it->second.message.runtime==p.message->runtime && it->second.message.unique==p.message->unique) {
                    it->second.markRemoved();
                    it->second.firstGate.cancel();
                    cancelFirstLocked(p.message->serial,f::DropReason::Removed);
                }
            }
            metadataArrived(*p.message);
            state.inbox.emplace_back(world,*p.message);
        }
    }
};
void diagnosticOnce(std::string const& key,std::string const& message) {
    if (state.diagnostics.insert(key).second) log().info("[ammo-client] {}",message);
}
Actor* resolve(ClientLevel& level,Visual const& v) {
    auto* actor=level.getRuntimeEntity(ActorRuntimeID{v.message.runtime},false);
    return actor && actor->getOrCreateUniqueID().rawID==v.message.unique ? actor : nullptr;
}
bool firstActorValid(Visual const& v,Actor* actor,IClientInstance& client) {
    if (!actor || actor->mRemoved || v.message.removed || state.world!=shooter::worldToken() ||
        state.pack!=TaczMod::getInstance().gunPacks().generation() || state.dimension!=v.message.dimension ||
        !shooter::ownsClient(&client) || client.getLevel()!=&actor->getLevel()) return false;
    return actor->getOrCreateUniqueID().rawID==v.message.unique && int(actor->getDimensionId())==state.dimension &&
        actor->getLevel().getRuntimeEntity(ActorRuntimeID{v.message.runtime},false)==actor;
}
void captureFirst(Visual& v,glm::dvec3 position,glm::dvec3 velocity,int age,bool allowed) {
    bool named=v.assets.particle && campfiretrail::route(*v.assets.particle)==model::campfiretrail::Route::Named;
    if (!v.firstGate.beforeDrive(age,v.message.age,true,true,named,allowed) || v.particleAge>=0) return;
    auto const& config=*v.assets.particle;
    if (campfiretrail::route(config)!=model::campfiretrail::Route::Named) return;
    if (config.count<0 || config.count>int(f::MaximumCandidates)) { firstDrop("count-limit"); return; }
    if (!state.firstSegments.available()) { firstDrop("pending-limit"); return; }
    auto client=ll::service::getClientInstance();
    if (!client || !shooter::ownsClient(&*client) || !client->getLevel()) return;
    std::optional<glm::dvec3> owner;
    if (auto* found=client->getLevel()->fetchEntity(ActorUniqueID{v.message.owner},false)) owner=vector(found->getPosition());
    std::uniform_real_distribution<double> uniform(0,1); std::normal_distribution<double> normal(0,1);
    auto gauss=[&] { return glm::dvec3(normal(random),normal(random),normal(random)); };
    f::Entry entry;
    entry.identity=firstIdentity(v); entry.captureTick=state.tick; entry.captureMs=firstNowMs();
    entry.captureAge=age; entry.life=config.lifetime; entry.position=position; entry.velocity=velocity;
    entry.ownerId=v.message.owner; entry.owner=owner;
    entry.candidates=f::freeze(config,position,velocity,owner,[&] { return uniform(random); },gauss);
    if (entry.candidates.empty()) { firstDrop("owner-excluded"); return; }
    if (state.firstSegments.capture(std::move(entry),true,true,true,false)) ++state.firstCaptured;
    else firstDrop("pending-limit");
}
void replayFirst(Visual& v,Actor* actor,int age,bool allowed) {
    auto* entry=state.firstSegments.find(v.message.serial);
    if (!entry || entry->state!=f::State::Pending || state.tick==entry->captureTick) return;
    if (v.particleAge>=0) { cancelFirstLocked(v.message.serial,f::DropReason::Duplicate); return; }
    auto client=ll::service::getClientInstance();
    bool valid=client && firstActorValid(v,actor,*client);
    auto decision=state.firstSegments.replay(v.message.serial,firstIdentity(v),state.tick,firstNowMs(),age,valid,
        !allowed || v.firstGate.isCancelled());
    if (!decision.replay) { firstDrop(f::reasonName(decision.reason)); return; }
    if (!v.assets.particle || campfiretrail::route(*v.assets.particle)!=model::campfiretrail::Route::Named) {
        firstDrop("route-changed"); return;
    }
    // Mark consumed before any native dispatch, and freeze local data across callbacks.
    auto candidates=entry->candidates; auto life=entry->life; auto capturedAt=entry->captureMs;
    v.particleAge=std::max(v.particleAge,0);
    ++state.firstReplayed;
    auto* system=actor->getLevel().mParticleProvider.get()->mParticleSystemInterface.get();
    state.firstCandidates+=f::dispatch(candidates,[&]() -> uint32_t {
        if (firstNowMs()-capturedAt>f::MaximumDelayMs) { firstDrop("late"); return 0; }
        if (!firstActorValid(v,actor,*client) || v.firstGate.isCancelled()) { firstDrop("residency"); return 0; }
        auto token=campfiretrail::reserveReplay(life-1);
        if (!token) firstDrop("particle-capacity");
        return token;
    },[&](a::Candidate const& candidate,uint32_t token) {
        auto result=campfiretrail::submit(*client,system,candidate,life,0,token,decision.replayTicks,capturedAt+f::MaximumDelayMs);
        if (result==campfiretrail::Result::Submitted) return true;
        campfiretrail::cancelReserved(token);
        firstDrop(result==campfiretrail::Result::Deadline ? "submit-rejected-deadline" : "submit-rejected-other"); return false;
    });
}
ParticleType bedrockParticleType(std::string_view name) {
    name = a::normalizeJavaParticleName(name);
    if (name == "smoke" || name == "large_smoke") return ParticleType::Smoke;
    if (name == "mycelium") return ParticleType::MyceliumDust;
    if (name == "campfire_cosy_smoke") return ParticleType::CampfireSmoke;
    if (name == "end_rod") return ParticleType::EndRod;
    if (name == "crit") return ParticleType::Crit;
    if (name == "flame") return ParticleType::Flame;
    if (name == "lava") return ParticleType::Lava;
    if (name == "cloud" || name == "poof") return ParticleType::Explode;
    if (name == "portal") return ParticleType::Portal;
    if (name == "dragon_breath") return ParticleType::DragonBreath;
    return ParticleType::CampfireSmokeTall;
}
void particles(Visual& v,Actor* actor,glm::dvec3 position,glm::dvec3 velocity,int age) {
    if (v.particleAge>=age) return;
    if (!v.assets.particle) {
        if (age==0) cancelFirstLocked(v.message.serial,f::DropReason::Duplicate);
        v.particleAge=age;
        return;
    }
    auto const& p=*v.assets.particle; auto name=a::bedrockParticle(p.name);
    if (name.empty()) {
        if (age==0) cancelFirstLocked(v.message.serial,f::DropReason::Duplicate);
        v.particleAge=age;
        diagnosticOnce("particle:"+p.name,"unknown Java particle "+p.name+"; no particle");
        return;
    }
    auto route=campfiretrail::route(p);
    if (route==model::campfiretrail::Route::Skip) {
        if (age==0) cancelFirstLocked(v.message.serial,f::DropReason::Duplicate);
        v.particleAge=age;
        return;
    }
    bool named=route==model::campfiretrail::Route::Named;
    bool campfire=model::campfiretrail::matches(p.name);
    // Campfire trails already use captureFirst/replayFirst on missing tick-0 actor; wait for native actor.
    if (campfire && !actor) return;
    if (v.message.removed || state.world!=shooter::worldToken() ||
        state.pack!=TaczMod::getInstance().gunPacks().generation() ||
        v.message.dimension!=state.dimension) return;
    auto routeSample=named ? trailbreadcrumb::route() : 0;
    TACZ_TRAIL_WRITE(routeSample,"particles.named.enter",0,"serial="+std::to_string(v.message.serial)+" age="+std::to_string(age));
    TACZ_TRAIL_WRITE(routeSample,"particles.clientLookup.before");
    auto client=ll::service::getClientInstance();
    TACZ_TRAIL_WRITE(routeSample,"particles.clientLookup.after");
    TACZ_TRAIL_WRITE(routeSample,"particles.residency.before");
    if (!client || !shooter::ownsClient(&*client)) return;
    Level* level = actor ? &actor->getLevel() : client->getLevel();
    if (!level) return;
    if (campfire) {
        if (actor->mRemoved) return;
        TACZ_TRAIL_WRITE(routeSample,"particles.actorIdentity.before");
        auto unique=actor->getOrCreateUniqueID().rawID;
        TACZ_TRAIL_WRITE(routeSample,"particles.actorIdentity.after");
        if (unique!=v.message.unique) return;
        TACZ_TRAIL_WRITE(routeSample,"particles.actorLevel.before");
        auto& actorLevel=actor->getLevel();
        TACZ_TRAIL_WRITE(routeSample,"particles.actorLevel.after");
        TACZ_TRAIL_WRITE(routeSample,"particles.runtimeEntity.before");
        auto* resolved=actorLevel.getRuntimeEntity(ActorRuntimeID{v.message.runtime},false);
        TACZ_TRAIL_WRITE(routeSample,"particles.runtimeEntity.after");
        if (resolved!=actor) return;
        TACZ_TRAIL_WRITE(routeSample,"particles.actorDimension.before");
        auto dimension=int(actor->getDimensionId());
        TACZ_TRAIL_WRITE(routeSample,"particles.actorDimension.after");
        if (dimension!=state.dimension) return;
        TACZ_TRAIL_WRITE(routeSample,"particles.clientLevel.before");
        auto* clientLevel=client->getLevel();
        TACZ_TRAIL_WRITE(routeSample,"particles.clientLevel.after");
        if (clientLevel!=&actorLevel) return;
    } else if (actor && (actor->mRemoved || client->getLevel()!=level)) {
        return;
    }
    if (age==0) cancelFirstLocked(v.message.serial,f::DropReason::Duplicate); // normal age0 won: never replay it
    v.particleAge=age;
    TACZ_TRAIL_WRITE(routeSample,"particles.residency.after");
    ParticleType const type = bedrockParticleType(p.name);
    std::optional<glm::dvec3> owner;
    TACZ_TRAIL_WRITE(routeSample,"particles.owner.before");
    if (auto* found=level->fetchEntity(ActorUniqueID{v.message.owner},false)) owner=vector(found->getPosition());
    TACZ_TRAIL_WRITE(routeSample,"particles.owner.after");
    std::uniform_real_distribution<double> uniform(0,1); std::normal_distribution<double> normal(0,1);
    auto gauss=[&] { return glm::dvec3(normal(random),normal(random),normal(random)); };
    a::EmissionCounts counts;
    auto* trace=state.diagnostic.find(v.message.serial,v.message.runtime,v.message.unique);
    bool diagnostic=trace && diagnosticWindow() && trace->line();
    float radius=-1,distanceMin=std::numeric_limits<float>::max(),distanceMax=0;
    ParticleSystemInterface* particleSystem=nullptr;
    if (diagnostic || named) {
        TACZ_TRAIL_WRITE(routeSample,"particles.provider.before");
        particleSystem=level->mParticleProvider.get()->mParticleSystemInterface.get();
        TACZ_TRAIL_WRITE(routeSample,"particles.provider.after");
        if (particleSystem && !named) radius=a::particleRadius(particleSystem->getViewDistanceChunks(),particleSystem->getParticleViewDistance());
    }
    Emission sample{name,{},p.lifetime};
    bool sampled=false;
    unsigned namedRequests=0;
    auto count=std::max(1,p.count);
    counts.candidates=unsigned(count);
    // Only actual native appends consume reservations. Once an explicit accepted
    // budget is exhausted, reject the remaining candidates without eviction.
    for (int i=0;i<count;++i) {
        if (campfire && campfiretrail::dropRemainingIfFull(unsigned(count-i))) {
            counts.reservation+=unsigned(count-i); break;
        }
        if (!named && !state.reservations.available(v.message.serial,a::bulletBudget(p))) {
            counts.reservation+=unsigned(count-i); break; // explicit bound: no new emission, no eviction
        }
        a::Candidate c;
        if (!p.count) c=a::zeroCandidate(p,position);
        else {
            auto fraction=uniform(random); auto delta=gauss(); auto speed=gauss();
            c=a::randomCandidate(p,position,velocity,fraction,delta,speed);
            if (!a::outsideOwner(c,owner)) { ++counts.owner; continue; }
        }
        if (named) {
            auto result=campfiretrail::submit(*client,particleSystem,c,p.lifetime,routeSample);
            if (result==campfiretrail::Result::Submitted) { ++namedRequests; continue; }
            if (result==campfiretrail::Result::Dropped || result==campfiretrail::Result::Deadline) { ++counts.reservation; continue; }
            named=false; // preparation failed: this candidate has not been dispatched
        }
        Emission emission{name,c.velocity,p.lifetime};
        emission.diagnostic=diagnostic; emission.position=c.position;
        bool outside=false;
        if (particleSystem && radius>=0) {
            float distance=particleSystem->getDistanceToCameraSqr(native(c.position));
            distanceMin=std::min(distanceMin,distance); distanceMax=std::max(distanceMax,distance);
            outside=distance>radius*radius;
        }
        {
            RequestScope scope(emission);
            level->addParticle(type,native(c.position),Vec3{0,0,0},0,nullptr,false);
        }
        if (emission.appended) {
            ++counts.appended; state.reservations.added(v.message.serial,state.tick,p.lifetime);
            if (campfire) campfiretrail::rememberNativeAppend(p.lifetime);
        }
        else counts.rejected(emission.entered,outside);
        if (diagnostic && emission.entered && !emission.appended && emission.liveBefore>=emission.maximum) ++counts.initializerFull;
        if (diagnostic && emission.entered && (!sampled || !emission.appended)) { sample=emission; sampled=true; }
    }
    if (diagnostic) log().info("[ammo-client] serial={} tick={} age={} metadataAge={} candidates={} ownerExcluded={} ownerFound={} particles={} rejected={} reservation={} distance={} upstream={} initializer={} initializerFull={} cameraProbe={} radius={} distanceSqr=({}, {}) sample={} live=({},{}) maximum={} lifetimeNs={} positionError={} speedPerTick={} position=({},{},{}) segmentEnd=({},{},{}) reservationsLive={} namedRequests={}",
        v.message.serial,state.tick,age,v.message.age,counts.candidates,counts.owner,owner.has_value(),counts.appended,counts.rejected(),counts.reservation,counts.distance,counts.upstream,counts.initializer,counts.initializerFull,
        particleSystem!=nullptr,radius,distanceMin==std::numeric_limits<float>::max() ? -1.f : distanceMin,distanceMax,
        sampled,sample.liveBefore,sample.liveAfter,sample.maximum,sample.lifetimeNs,sample.positionError,glm::length(velocity),
        position.x,position.y,position.z,position.x+velocity.x,position.y+velocity.y,position.z+velocity.z,state.reservations.size(),namedRequests);
}
void observeStep(Visual& v,Actor* actor,glm::dvec3 position,glm::dvec3 velocity,int age,char const* source) {
    if (auto* d=state.diagnostic.find(v.message.serial,v.message.runtime,v.message.unique);d && diagnosticWindow()) {
        if (!actor) {
            if (++d->missingActor==1) log().info("[ammo-client-gate] serial={} tick={} age={} source={} reason=actor-missing",v.message.serial,state.tick,age,source);
        } else {
            if (d->actor(age,state.tick)) log().info("[ammo-client-gate] serial={} tick={} age={} source={} reason=actor-observed",v.message.serial,state.tick,age,source);
            if (v.particleAge>=age) ++d->duplicateAge;
            else if (d->eligible(age,state.tick)) log().info("[ammo-client-gate] serial={} tick={} age={} metadataAge={} source={} reason=first-eligible particlePresent={} particleSupported={} speedPerTick={} position=({},{},{})",
                v.message.serial,state.tick,age,v.message.age,source,v.assets.particle.has_value(),v.assets.particle && !a::bedrockParticle(v.assets.particle->name).empty(),glm::length(velocity),position.x,position.y,position.z);
        }
    }
}
void step(Visual& v,Actor* actor,glm::dvec3 position,glm::dvec3 velocity,int age,char const* source) {
    v.velocity=velocity;
    v.velocityFallback=std::string_view(source)=="fallback";
    observeStep(v,actor,position,velocity,age,source);
    if (v.rotationAge<age) { v.rotation.tick(velocity); v.rotationAge=age; }
    particles(v,actor,position,velocity,age);
}
Asset* assetFor(Visual const& v,IClientInstance& client,bool tracer=false) {
    if (!tracer && (!v.assets.model || !v.assets.texture)) return nullptr;
    auto colourKey=std::to_string(int(std::lround(v.tracerColour.r*255)))+"_"+std::to_string(int(std::lround(v.tracerColour.g*255)))+"_"+std::to_string(int(std::lround(v.tracerColour.b*255)));
    auto key=tracer ? std::make_pair(pack::ResourceId{"tacz_internal","tracer_model"},pack::ResourceId{"tacz_internal","tracer_colour/"+colourKey})
        : std::make_pair(*v.assets.model,*v.assets.texture);
    auto [it,inserted]=state.assets.try_emplace(key);
    if (!inserted) return it->second->failed ? nullptr : it->second.get();
    it->second=std::make_unique<Asset>(); auto& asset=*it->second;
    try {
        auto const& packs = TaczMod::getInstance().gunPacks();
        if (tracer) {
            asset.colour=v.tracerColour;
            asset.cpu.vertices=a::buildJavaTracerVertices();
            asset.cpu.png=packs.readFile("assets/tacz/textures/entity/basic_bullet.png", pack::ResourceLookup::Direct).value_or("");
        } else asset.cpu=pack::loadAmmoModel(packs,v.assets);
        int width=0,height=0,channels=0;
        if (asset.cpu.png.size()>INT_MAX) throw std::runtime_error("PNG too large");
        auto* pixels=asset.cpu.png.empty() ? nullptr : stbi_load_from_memory(
            reinterpret_cast<stbi_uc const*>(asset.cpu.png.data()),int(asset.cpu.png.size()),&width,&height,&channels,4);
        std::unique_ptr<stbi_uc,decltype(&stbi_image_free)> decoded(pixels,stbi_image_free);
        stbi_uc white[4]={255,255,255,255};
        auto const* decodedPixels=pixels;
        if (!decodedPixels && tracer) {
            diagnosticOnce("tracer-texture", "basic_bullet.png unavailable, using a white pixel");
            decodedPixels=white; width=height=1;
        }
        if (!decodedPixels) throw std::runtime_error("unsupported ammo PNG");
        std::vector<uint8_t> rgba(decodedPixels, decodedPixels + size_t(width) * size_t(height) * 4);
        if (tracer) a::tintTracerRgba(rgba, v.tracerColour);
        mce::Image image(uint32_t(width),uint32_t(height),mce::ImageFormat::RGBA8Unorm,mce::ImageUsage::SRGB);
        image.mAlphaUsage=mce::AlphaUsage::Transparent;
        image.setRawImage(mce::Blob(rgba.data(), rgba.size()));
        auto group=client.getTextureGroup(); if (!group) throw std::runtime_error("texture group unavailable");
        auto name="tacz/runtime/ammo/"+std::to_string(state.world)+"/"+std::to_string(++state.textureSerial);
        asset.location=std::make_unique<ResourceLocation>(Core::PathView(name),ResourceFileSystem::Raw);
        cg::ImageBuffer buffer(std::move(image));
        auto& texture=group->uploadTexture(*asset.location,std::move(buffer));
        if (tracer) {
            // Arke / Deferred reads PBR emissiveness from mBedrockMERSTextureData (channel G).
            std::array<uint8_t, 4> mersPx{0, 254, 255, 0};
            mce::Image mers(1, 1, mce::ImageFormat::RGBA8Unorm, mce::ImageUsage::Data);
            mers.mAlphaUsage=mce::AlphaUsage::Data;
            mers.setRawImage(mce::Blob(mersPx.data(), mersPx.size()));
            asset.mersLocation=std::make_unique<ResourceLocation>(Core::PathView(name + "_mer"), ResourceFileSystem::Raw);
            auto& mersTex=group->uploadTexture(*asset.mersLocation, cg::ImageBuffer(std::move(mers)));
            texture.mBedrockMERSTextureData=mersTex.mBedrockTextureData;
        }
        asset.texture.emplace(texture,*asset.location,cg::TextureSetLayerType::Color); asset.owner=group;
        asset.cpu.png.clear();
    } catch (std::exception const& e) {
        asset.failed=true; diagnosticOnce("asset:"+key.first.toString()+":"+key.second.toString(),e.what()); return nullptr;
    }
    return &asset;
}
mce::MaterialPtr const* tracerEnergyMaterial(int lighting) {
    if (lighting == 1) return nullptr;
    auto& material = state.tracerEnergyMaterial;
    if (!material) material.emplace(mce::RenderMaterialGroup::switchable(), HashedString{a::JavaTracerMaterial});
    auto* info = material->mRenderMaterialInfoPtr.get();
    return info && info->mPtr.get() ? &*material : nullptr;
}

std::unique_ptr<mce::Mesh> uploadMesh(ScreenContext& screen,std::span<model::Vertex const> vertices,
    int sky,glm::vec3 colour,bool twoSided,float alpha=1.f,bool generateFields=true) {
    size_t vertexCount=vertices.size()*(twoSided ? 2 : 1);
    Tessellator batch(screen.tessellator.mBufferResourceService);
    batch.begin({},mce::PrimitiveMode::QuadList,int(vertexCount),false); batch.color(colour.r,colour.g,colour.b,alpha);
    auto emit=[&](model::Vertex const& v,float normalSign) {
        batch.mNextUV[0]=v.uv; batch.mNextUV[1]=a::lightUV(sky);
        batch.mNextNormal=glm::vec4(v.normal*normalSign,0); batch.mNextPBRTextureIdx=65535;
        batch.vertex(v.pos.x,v.pos.y,v.pos.z);
    };
    for (size_t q=0;q<vertices.size();q+=4) {
        for (size_t k=0;k<4;++k) emit(vertices[q+k],1.f);
        if (twoSided) for (size_t k=4;k-- > 0;) emit(vertices[q+k],-1.f);
    }
    static_assert(static_cast<unsigned>(SupplementaryFieldAutoGenerationMode::None)==0);
    auto fields=generateFields ? static_cast<SupplementaryFieldAutoGenerationMode>(3) : SupplementaryFieldAutoGenerationMode::None;
    auto mesh=std::make_unique<mce::Mesh>(batch.end(Tessellator::UploadMode::Buffered,"tacz ammo",fields));
    if (!mesh->isValid() || (generateFields && mesh->mMeshData->mTangents->size()!=vertexCount)) throw std::runtime_error("ammo mesh/tangents invalid");
    return mesh;
}
mce::Mesh& meshFor(Asset& asset,ScreenContext& screen,int sky) {
    auto& mesh=asset.meshes[sky];
    if (!mesh) mesh=uploadMesh(screen,model::packedRepeatUVQuads(asset.cpu.vertices),sky,asset.colour,false);
    return *mesh;
}
mce::Mesh& tracerMeshFor(Asset& asset,ScreenContext& screen,uint16_t sortKey) {
    auto& mesh=asset.tracerMeshes[sortKey];
    if (!mesh) mesh=uploadMesh(screen,a::buildJavaTracerVertices(sortKey),15,glm::vec3(1),false,1.f,false);
    return *mesh;
}
struct MatrixScope {
    MatrixStack::MatrixStackRef ref;
    explicit MatrixScope(MatrixStack& stack):ref(stack.push(false)) { ref.stack->_isDirty=true; }
    ~MatrixScope() {
        ref.stack->_isDirty=true;
        if (ref.stack->sortOrigin->has_value() && ref.stack->stack->size()-1<=ref.stack->sortOrigin->value()) ref.stack->sortOrigin->reset();
        ref.stack->stack->pop_back(); ref.mat=nullptr; ref.stack=nullptr;
    }
};
} // namespace
void clear() { std::lock_guard lock(mutex); clearLocked(); }
void beginTick(ClientLevel& level) {
    if (!shooter::worldToken()) return;
    auto client=ll::service::getClientInstance(); if (!client || !shooter::ownsClient(&*client) || client->getLevel()!=&level) return;
    auto* player=client->getLocalPlayer(); if (!player) return;
    std::lock_guard lock(mutex); if (!state.enabled) return;
    sync(player->getDimensionId()); ++state.tick; state.reservations.retire(state.tick);
    campfiretrail::tick(*client,state.tick); // prepare before inbox/age0 capture, never emit here
    if (state.diagnostic.expired(state.tick) || (!diagnosticWindow() && !state.diagnostic.shots.empty())) finishDiagnostics("window-expired");
    for (auto& [world,m]:state.inbox) {
        if (world!=state.world || m.dimension!=state.dimension) continue;
        if (m.removed) {
            cancelFirstLocked(m.serial,f::DropReason::Removed); state.firstSegments.forget(m.serial);
            finishDiagnostic(m.serial,"server-remove");
            auto it=state.visuals.find(m.serial);
            if (it==state.visuals.end() || it->second.message.removed ||
                it->second.message.runtime!=m.runtime || it->second.message.unique!=m.unique) continue;
            if (m.tracerEnd && (m.tracer || state.tracerForce)) {
                auto& v=it->second;
                auto terminal=a::makeTerminalSegment(v.simAge>=0,v.simPos,*m.tracerEnd,m.velocity);
                if (!terminal.active) {
                    state.visuals.erase(it);
                } else {
                    // A hit and its spawn can arrive in one tick. Interpolate from the
                    // last simulated position (or end - velocity) to the confirmed endpoint.
                    v.markRemoved();
                    v.message=m;
                    v.seen=state.tick;
                    v.velocity=m.velocity;
                    v.velocityFallback=false;
                    v.terminalFrom=terminal.from;
                    v.terminalTo=terminal.to;
                    v.rotation.launch(m.velocity);
                }
            } else {
                state.visuals.erase(it);
            }
            continue;
        }
        auto [it,created]=state.visuals.try_emplace(m.serial); auto& v=it->second;
        if (!created && (v.message.removed || v.message.runtime!=m.runtime || v.message.unique!=m.unique || m.age<v.message.age)) continue;
        v.message=m; v.seen=state.tick;
        if (auto* d=state.diagnostic.find(m.serial,m.runtime,m.unique);d && !d->metadataApplied) {
            d->metadataApplied=true;
            log().info("[ammo-client-arrival] serial={} runtime={} unique={} phase=metadata-applied tick={} age={}",m.serial,m.runtime,m.unique,state.tick,m.age);
        }
        if (created) {
            v.velocity=m.velocity;
            if ((m.tracer || state.tracerForce) && m.owner==player->getOrCreateUniqueID().rawID && state.tracerFirstPerson) {
                if (auto muzzle=render::muzzleOffset()) {
                    auto rot=interpolatedRotation(*player,client->getFrameAlpha());
                    v.firstTracer.capture(muzzle->tracerView,rot.x,rot.y);
                }
            }
            if ((m.tracer || state.tracerForce) && std::chrono::steady_clock::now()<state.tracerDeadline)
                v.tracerDiagnostic.active=state.tracerDiagnostic.take();
            v.rotation.launch(m.velocity);
            try { v.assets=pack::ammoVisualAssets(TaczMod::getInstance().gunPacks(),m); }
            catch (std::exception const& e) { diagnosticOnce("display:"+m.ammo+":"+m.display,e.what()); }
            try { v.tracerColour=pack::ammoTracerColour(TaczMod::getInstance().gunPacks(),m); }
            catch (std::exception const& e) { diagnosticOnce("tracer-colour:"+m.ammo,e.what()); }
            v.diagnostic=state.diagnostic.find(m.serial,m.runtime,m.unique) && diagnosticWindow();
            if (v.diagnostic) {
                auto const& p=v.assets.particle;
                log().info("[ammo-client] serial={} ammo={} gun={} display={} model={} gunResolved={} particleDeclared={} particle={} count={} lifetime={} delta=({},{},{}) particleSpeed={}",
                    m.serial,m.ammo,m.gun,m.display,v.assets.model ? v.assets.model->toString() : "none",v.assets.gunResolved,v.assets.particleDeclared,
                    p ? p->name : "none",p ? p->count : -1,p ? p->lifetime : -1,p ? p->delta.x : 0.,p ? p->delta.y : 0.,p ? p->delta.z : 0.,p ? p->speed : 0.);
            }
            if (v.assets.entityDeclared && (!v.assets.model || !v.assets.texture)) diagnosticOnce("entity:"+m.ammo,"entity requires model and texture: "+m.ammo);
        }
    }
    state.inbox.clear();
    state.firstSegments.expire(state.tick,firstNowMs(),[](uint64_t,f::DropReason reason) { firstDrop(f::reasonName(reason)); });
    for (auto& [serial,v]:state.visuals) v.driven=false;
}
void endTick(ClientLevel& level) {
    if (!shooter::worldToken()) return;
    auto client=ll::service::getClientInstance(); if (!client || !shooter::ownsClient(&*client) || client->getLevel()!=&level) return;
    auto* player=client->getLocalPlayer(); if (!player) return;
    std::lock_guard lock(mutex); if (!state.enabled) return;
    sync(player->getDimensionId());
    for (auto it=state.visuals.begin();it!=state.visuals.end();) {
        auto& v=it->second;
        if (v.message.removed) {
            if (v.seen!=state.tick) it=state.visuals.erase(it);
            else ++it;
            continue;
        }
        if (state.tick-v.seen>uint64_t(std::max(1,v.message.life-v.message.age))+2) {
            cancelFirstLocked(it->first,f::DropReason::Expired); state.firstSegments.forget(it->first);
            finishDiagnostic(it->first,"visual-expire"); it=state.visuals.erase(it); continue;
        }
        if (auto* pending=state.firstSegments.find(it->first);pending && pending->state==f::State::Pending && state.tick>pending->captureTick)
            cancelFirstLocked(it->first,f::DropReason::NoActor); // no matching driver callback this tick: never fallback replay
        if (!v.driven && !v.actorRemoved) {
            auto* actor=resolve(level,v);
            if (actor && actor->mRemoved) v.markRemoved();
            else if (actor) try {
                step(v,actor,vector(actor->getPosition()),v.message.velocity,v.message.age,"fallback");
            } catch (std::exception const& e) {
                diagnosticOnce("emission:"+v.message.ammo,e.what()); v.assets.particle.reset();
            }
            else observeStep(v,nullptr,{},v.message.velocity,v.message.age,"fallback");
        }
        ++it;
    }
    firstSummary();
}
void driverArrived(uint64_t serial,uint64_t runtime,int64_t unique,int age) {
    if (!shooter::worldToken()) return;
    std::lock_guard lock(mutex); if (!state.enabled || !diagnosticWindow()) return;
    auto* d=state.diagnostic.observe(serial,runtime,unique,state.tick); if (!d || d->driverAge>=0) return;
    d->driverAge=age; d->driverTick=state.tick;
    log().info("[ammo-client-arrival] serial={} runtime={} unique={} phase=driver-inbox tick={} age={}",serial,runtime,unique,state.tick,age);
}
void cancelFirst(uint64_t serial,uint64_t runtime,int64_t unique,FirstCancel reason) {
    std::lock_guard lock(mutex);
    if (auto it=state.visuals.find(serial);it!=state.visuals.end() && it->second.message.runtime==runtime && it->second.message.unique==unique) {
        if (reason!=FirstCancel::Correction) it->second.markRemoved();
        it->second.firstGate.cancel();
        cancelFirstLocked(serial,reason==FirstCancel::Correction ? f::DropReason::Correction :
            reason==FirstCancel::Removed ? f::DropReason::Removed : f::DropReason::Expired);
    }
}
void beforeDrive(uint64_t serial,uint64_t runtime,int64_t unique,Actor* actor,glm::dvec3 position,glm::dvec3 velocity,int age,bool firstAllowed) {
    if (!shooter::worldToken()) return;
    std::lock_guard lock(mutex); if (!state.enabled) return;
    if (auto* d=state.diagnostic.find(serial,runtime,unique);d && diagnosticWindow()) {
        ++d->callbacks;
        if (actor && d->actor(age,state.tick)) log().info("[ammo-client-gate] serial={} tick={} age={} source=driver reason=actor-observed",serial,state.tick,age);
        if (!state.visuals.contains(serial)) {
            if (!actor && ++d->missingActor==1)
                log().info("[ammo-client-gate] serial={} tick={} age={} source=driver reason=actor-missing",serial,state.tick,age);
            if (++d->missingMetadata==1) log().info("[ammo-client-gate] serial={} tick={} age={} source=driver reason=metadata-missing actorPresent={} speedPerTick={} position=({},{},{})",
                serial,state.tick,age,actor!=nullptr,glm::length(velocity),position.x,position.y,position.z);
        }
    }
    if (auto it=state.visuals.find(serial);it!=state.visuals.end()) {
        it->second.driven=true;
        if (it->second.assets.particle && model::campfiretrail::matches(it->second.assets.particle->name) &&
            (it->second.message.runtime!=runtime || it->second.message.unique!=unique)) {
            cancelFirstLocked(serial,f::DropReason::Identity); return;
        }
        try {
            auto& v=it->second;
            if (v.message.runtime==runtime && v.message.unique==unique) {
                if (actor && actor->mRemoved) v.markRemoved();
                if (v.actorRemoved) return;
                if (!actor) captureFirst(v,position,velocity,age,firstAllowed);
                else v.firstGate.beforeDrive(age,v.message.age,true,false,false,firstAllowed);
                replayFirst(v,actor,age,firstAllowed);
            }
            step(v,actor,position,velocity,age,"driver");
        }
        catch (std::exception const& e) {
            diagnosticOnce("emission:"+it->second.message.ammo,e.what()); it->second.assets.particle.reset();
        }
    }
}
void afterDrive(uint64_t serial,uint64_t runtime,int64_t unique,glm::dvec3 previous,glm::dvec3 position,glm::dvec3 velocity,int age) {
    std::lock_guard lock(mutex);
    auto it=state.visuals.find(serial);
    if (it==state.visuals.end()) return;
    auto& v=it->second;
    if (v.actorRemoved || v.message.runtime!=runtime || v.message.unique!=unique) return;
    v.simPrevPos=previous;
    v.simPos=position;
    v.velocity=velocity;
    v.simAge=age;
}
void drawImpl(LevelRendererPlayer& renderer,BaseActorRenderContext& context) {
    if (!shooter::worldToken() || !shooter::ownsClient(&context.mClientInstance) || !context.mImpl) return;
    auto& client=context.mClientInstance; auto* player=client.getLocalPlayer(); if (!player) return;
    auto* level=client.getLevel(); if (!level) return;
    std::lock_guard lock(mutex); if (!state.enabled || state.failed) return; sync(player->getDimensionId());
    auto& screen=context.mScreenContext; auto textures=client.getTextureGroup();
    auto buffers=screen.tessellator.mBufferResourceService.lock(); auto* builder=renderDragonFrameBuilder();
    int lighting=builder && builder->isRayTracingEnabled() ? 1 : builder && builder->isDeferredEnabled() ? 2 : 0;
    model::RenderResourceKey key{state.world,reinterpret_cast<uintptr_t>(&client),reinterpret_cast<uintptr_t>(textures.get()),reinterpret_cast<uintptr_t>(buffers.get()),reinterpret_cast<uintptr_t>(builder),lighting};
    if (!key.ready()) return;
    if (state.resources && *state.resources!=key) release(); state.resources=key;
    auto* light=client.getLightTexture(); auto& stack=screen.camera.worldMatrixStack.get();
    if (!light || stack.stack->empty()) return;
    auto& renderers=client.getBlockEntityRenderDispatcher().mRenderers.get();
    auto* moving=static_cast<MovingBlockActorRenderer*>(renderers[BlockActorRendererId::MovingBlock].get());
    auto const& material=lighting && moving ? moving->mBlockMaterials[int(BlockRenderLayer::RenderlayerBlend)].get() : context.mItemInHandRenderer.mMatBlendBlock.get();
    ++state.drawFrame;
    state.deferredTracerMeshes[state.drawFrame%3].clear();
    auto camera=context.mImpl->mCameraPosition.get(); auto base=stack.top()._m.get();
    for (auto& [serial,v]:state.visuals) {
        auto const& tracerEnd=v.message.tracerEnd;
        if (v.actorRemoved && !tracerEnd) continue;
        auto* actor=v.actorRemoved ? nullptr : resolve(*level,v);
        if (actor && actor->mRemoved) { v.markRemoved(); continue; }
        bool actorDrawable=actor && renderer.mActorRenderQueue->find(gsl::not_null<Actor*>{actor})!=renderer.mActorRenderQueue->end();
        bool drawTracer=(v.message.tracer || state.tracerForce) && !state.tracerFailed;
        if (!actorDrawable && !(drawTracer && (tracerEnd || v.simAge>=0))) continue;
        auto actorPosition=actorDrawable ? actor->getInterpolatedPosition(context.mFrameAlpha) : Vec3{};
        auto& region=actorDrawable ? actor->getDimensionBlockSource() : player->getDimensionBlockSource();
        if (drawTracer) try {
            auto* owner=level->fetchEntity(ActorUniqueID{v.message.owner},false);
            if (owner && !owner->mRemoved && int(owner->getDimensionId())==state.dimension) {
                // getHeadPos already links through server hit detection in both builds.
                auto head=vector(owner->getHeadPos());
                auto eye=head+vector(owner->getInterpolatedPosition(context.mFrameAlpha))-vector(owner->getPosition());
                bool first=owner==player && glm::length(vector(camera)-eye)<.75;
                // Draw from the same simulation that produced the velocity, even
                // when the native actor is visible and still interpolating a placement.
                auto position=vector(actorPosition);
                auto age=v.message.age;
                if (tracerEnd) position=a::interpolateTerminal(v.terminalFrom,v.terminalTo,context.mFrameAlpha);
                else if (v.simAge>=0) {
                    position=glm::mix(v.simPrevPos,v.simPos,double(context.mFrameAlpha));
                    age=v.simAge;
                }
                auto eyeDistance=glm::length(position-eye);
                auto headDistance=glm::length(position-head);
                auto speed=glm::length(v.velocity);
                // No camera-mode accessor is used elsewhere in this client; retain
                // the existing near-eye fallback. Snapshot at first eligible render,
                // before the Java age/distance visibility gate, independently per bullet.
                bool const fpTracer = state.tracerFirstPerson && config::clientConfig().firstPersonBulletTracerEnable;
                if (first && fpTracer && !v.firstTracer.locked) {
                    if (auto muzzle=render::muzzleOffset()) {
                        auto rot=interpolatedRotation(*player,context.mFrameAlpha);
                        v.firstTracer.capture(muzzle->tracerView,rot.x,rot.y);
                    }
                }
                auto beam=gun::tracer::beam(age,eyeDistance,speed,first,v.message.tracerSize,headDistance,fpTracer);
                bool submitted=false;
                auto renderWidth=beam.width;
                auto const* energy=beam.visible ? tracerEnergyMaterial(lighting) : nullptr;
                if (beam.visible && (energy || lighting==1)) if (auto* tracer=assetFor(v,client,true);tracer && tracer->texture) {
                    Vec4 uvAnim=energy
                        ? Vec4{a::JavaTracerUvAnim[0],a::JavaTracerUvAnim[1],a::JavaTracerUvAnim[2],a::JavaTracerUvAnim[3]}
                        : Vec4{0,0,0,0};
                    auto yaw=float(v.rotation.previousYaw+(v.rotation.yaw-v.rotation.previousYaw)*context.mFrameAlpha);
                    auto pitch=float(v.rotation.previousPitch+(v.rotation.pitch-v.rotation.previousPitch)*context.mFrameAlpha);
                    auto pose=first && v.firstTracer.locked ? v.firstTracer.transform(eyeDistance) : glm::mat4(1);
                    pose=glm::rotate(pose,glm::radians(yaw-180.f),glm::vec3(0,1,0));
                    pose=glm::rotate(pose,glm::radians(pitch),glm::vec3(1,0,0));
                    pose=glm::translate(pose,gun::tracer::beamTranslation(first,beam.length));
                    auto relTransform=glm::translate(glm::mat4(1),glm::vec3(position-vector(camera)))*pose;
                    auto transform=base*relTransform;
                    auto scaleVec=glm::vec3(float(renderWidth),float(renderWidth),float(beam.length));
                    auto relModel=glm::scale(relTransform,scaleVec);
                    auto camLocal=glm::vec3(glm::inverse(relModel)*glm::vec4(0,0,0,1));
                    uint16_t const sortKey=a::tracerSortKey(camLocal);
                    Texture texture=*tracer->texture;
                    MatrixScope matrix(stack);
                    mce::Mesh* drawMeshPtr=nullptr;
                    if (lighting==2 && energy) {
                        auto bp=region.getBrightnessPair(BlockPos{native(a::lightProbe(position))});
                        bp.block->mValue=15;
                        int const sky=std::clamp(int(bp.sky->mValue),0,15);
                        ActorShaderManager::setupShaderParameters(screen,region,bp,glm::vec4(1),1.f,true,*light,Vec2{1,1},uvAnim);
                        auto bakedVerts=a::buildTransformedTracerVertices(sortKey,glm::scale(transform,scaleVec));
                        auto& slotVec=state.deferredTracerMeshes[state.drawFrame%3];
                        slotVec.push_back(uploadMesh(screen,bakedVerts,sky,glm::vec3(1),false,1.f,false));
                        drawMeshPtr=slotVec.back().get();
                        matrix.ref.mat->_m=glm::mat4(1.0f);
                    } else {
                        BrightnessPair full; full.sky->mValue=15; full.block->mValue=15;
                        ActorShaderManager::setupShaderParameters(screen,region,full,glm::vec4(1),1.f,true,*light,Vec2{1,1},uvAnim);
                        drawMeshPtr=&tracerMeshFor(*tracer,screen,sortKey);
                        matrix.ref.mat->_m=glm::scale(transform,scaleVec);
                    }
                    if (energy) {
                        drawMeshPtr->renderMesh(screen,*energy,texture,0,uint(drawMeshPtr->mMeshData->mPositions->size()),OffscreenCaptureDescription{},nullptr);
                    } else if (lighting==1) {
                        std::optional<model::hole::SingleBlockScope> flags;
                        if (moving) flags.emplace(screen.isDrawingMovingBlock,screen.isAlphaMaskedTintEnabled);
                        drawMeshPtr->renderMesh(screen,material,texture,0,uint(drawMeshPtr->mMeshData->mPositions->size()),OffscreenCaptureDescription{},nullptr);
                    }
                    submitted=true;
                    if (state.diagnostics.insert("tracer-backend:"+std::to_string(lighting)).second) {
                        log().info("[tracer-model] backend={} path={} texture=basic_bullet.png",
                            lighting, energy ? "charged_creeper" : "blend-fallback");
                    }
                }
                if (v.tracerDiagnostic.active && std::chrono::steady_clock::now()<state.tracerDeadline &&
                    (tracerEnd || v.simAge>=0 || (actorDrawable && firstActorValid(v,actor,client)))) {
                    // Interpolated position spans previous/current simulation ticks.
                    // The constant -1 cancels in deltas; never divide by frame count or wall-clock FPS.
                    auto sample=v.tracerDiagnostic.observe(submitted,double(state.tick)-1+double(context.mFrameAlpha),position);
                    if (sample.emit) log().info("[tracer-diag] serial={} age={} tick={} alpha={} line={} speedPerTick={} eyeDistance={} headDistance={} length={} width={} visible={} first={} locked={} fallback={} submitted={} deltaValid={} deltaTicks={} delta=({},{},{}) deltaDistance={} displacementPerTick={} backend={} renderWidth={} terminal={}",
                        serial,age,state.tick,context.mFrameAlpha,v.tracerDiagnostic.lines,
                        speed,eyeDistance,headDistance,beam.length,beam.width,beam.visible,
                        first,v.firstTracer.locked,v.velocityFallback,submitted,sample.deltaValid,sample.deltaTicks,sample.delta.x,sample.delta.y,sample.delta.z,
                        sample.deltaDistance,sample.speedPerTick,lighting,renderWidth,tracerEnd.has_value());
                }
            }
        } catch (std::exception const& e) {
            state.tracerFailed=true; diagnosticOnce("tracer-failed",std::string("tracer disabled until resource/lifecycle reset: ")+e.what());
        }
        if (!actorDrawable || !moving) continue;
        auto* asset=assetFor(v,client); if (!asset) continue;
        auto brightness=region.getBrightnessPair(BlockPos{native(a::lightProbe(vector(actorPosition)))});
        brightness.block->mValue=15;
        int sky=std::clamp(int(brightness.sky->mValue),0,15); auto& mesh=meshFor(*asset,screen,sky);
        ActorShaderManager::setupShaderParameters(screen,region,brightness,glm::vec4(0),1.f,false,*light,Vec2{1,1},Vec4{0,0,0,0});
        MatrixScope matrix(stack);
        matrix.ref.mat->_m=glm::translate(base,glm::vec3(vector(actorPosition)-vector(camera)))*a::pose(v.rotation,context.mFrameAlpha);
        model::hole::SingleBlockScope flags(screen.isDrawingMovingBlock,screen.isAlphaMaskedTintEnabled);
        if (!asset->texture) continue;
        Texture texture=*asset->texture;
        mesh.renderMesh(screen,material,texture,0,uint(mesh.mMeshData->mPositions->size()),OffscreenCaptureDescription{},nullptr);
        if (v.diagnostic && diagnosticWindow() && !v.drawLogged) {
            v.drawLogged=true;
            log().info("[ammo-client] serial={} pose yaw={} pitch={} backend={} block=15 sky={} collected=true model={}",
                serial,v.rotation.yaw,v.rotation.pitch,lighting,sky,v.assets.model->toString());
        }
    }
}
void draw(LevelRendererPlayer& renderer,BaseActorRenderContext& context) {
    try { drawImpl(renderer,context); }
    catch (std::exception const& e) {
        std::lock_guard lock(mutex);
        if (!state.failed) log().error("[ammo-client] draw disabled until lifecycle reset: {}",e.what());
        state.failed=true;
    }
}
void enable() {
    campfiretrail::initializeDiagnostics();
    initializedHook=AmmoInitialize::hook()==0;
    state.enabled=initializedHook;
    if (!state.enabled) log().error("[ammo-client] particle initialization hook unavailable; ammo effects disabled");
}
void disable() {
    if (initializedHook) AmmoInitialize::unhook();
    initializedHook=false;
    std::lock_guard lock(mutex); clearLocked(); state.enabled=false;
}
size_t spawnTerrainHitParticles(Level& level, BlockPos const& blockPos, Block const& block, std::span<HitParticleSpec const> specs) {
    if (specs.empty() || !shooter::worldToken()) return 0;
    int const blockNetId = static_cast<int>(block.mNetworkId);
    size_t    spawned    = 0;
    if (spawnStandardHitParticle(level, ParticleType::Terrain, specs[0], blockNetId)) {
        ++spawned;
        for (size_t i = 1; i < specs.size(); ++i) {
            if (spawnStandardHitParticle(level, ParticleType::Terrain, specs[i], blockNetId)) {
                ++spawned;
            }
        }
        static uint64_t loggedLegacyWorld = 0;
        if (loggedLegacyWorld != shooter::worldToken()) {
            loggedLegacyWorld = shooter::worldToken();
            log().info("[hit-particle] terrain path=legacy-terrain blockSpawned={}/{}", spawned, specs.size());
        }
        return spawned;
    }

    // Fallback when addParticle(ParticleType::Terrain) returns null: invoke addTerrainParticleEffect per spec
    // without early-break so all configured blockCount bursts actually spawn.
    HitEmission     req{specs};
    HitRequestScope scope(req);
    for (size_t i = 0; i < specs.size(); ++i) {
        level.addTerrainParticleEffect(blockPos, block, native(specs[i].position), 1.f, 1.f, 0.02f);
        ++spawned;
    }
    static uint64_t loggedEffectWorld = 0;
    if (loggedEffectWorld != shooter::worldToken()) {
        loggedEffectWorld = shooter::worldToken();
        log().info("[hit-particle] terrain path=terrain-effect reqConsumed={} blockSpawned={}/{}", req.consumed, spawned, specs.size());
    }
    return spawned;
}
bool spawnStandardHitParticle(Level& level, ParticleType type, HitParticleSpec const& spec, int data) {
    if (!shooter::worldToken()) return false;
    std::array<HitParticleSpec,1> single{spec};
    HitEmission req{single};
    HitRequestScope scope(req);
    Particle* legacy=level.addParticle(type,native(spec.position),Vec3{0,0,0},data,nullptr,false);
    if (req.consumed>0) return true;
    if (legacy) {
        legacy->mPos=native(spec.position);
        legacy->mPosOld=legacy->mPos;
        legacy->mPosDelta=native(spec.velocity);
        if (spec.lifetimeTicks && *spec.lifetimeTicks>0) {
            legacy->mLifetime=*spec.lifetimeTicks;
        }
        if (spec.color) {
            legacy->mColor=mce::Color{spec.color->r,spec.color->g,spec.color->b,legacy->mColor->a};
        }
        if (spec.scale && *spec.scale>0.f) {
            legacy->mSize=legacy->mSize**spec.scale;
        }
        return true;
    }
    return false;
}
} // namespace tacz::client::ammo
