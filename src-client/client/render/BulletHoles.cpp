#include "client/render/BulletHoles.h"
#include "client/render/AmmoEffects.h"
#include "client/render/CampfireTrail.h"
#include "client/render/TaczBlockRenderer.h"
#include "config/RuntimeConfig.h"

#include <chrono>
#include <deque>
#include <fstream>
#include <memory>
#include <mutex>
#include <random>
#include <type_traits>
#include <variant>
#include <glm/gtc/matrix_transform.hpp>
#include "ll/api/memory/Hook.h"
#include "ll/api/service/TargetedBedrock.h"
#include "mc/client/game/ClientInstance.h"
#include "mc/client/gui/screens/ScreenContext.h"
#include "mc/client/player/LocalPlayer.h"
#include "mc/client/renderer/ActorShaderManager.h"
#include "mc/client/renderer/BaseActorRenderContext.h"
#include "mc/client/renderer/RenderMaterialGroup.h"
#include "mc/client/renderer/SupplementaryFieldAutoGenerationMode.h"
#include "mc/client/renderer/Tessellator.h"
#include "mc/client/renderer/TextureGroup.h"
#include "mc/client/renderer/block/BlockGraphics.h"
#include "mc/client/renderer/blockactor/BlockActorRenderDispatcher.h"
#include "mc/client/renderer/blockactor/MovingBlockActorRenderer.h"
#include "mc/client/renderer/game/LevelRendererPlayer.h"
#include "mc/client/renderer/ptexture/LightTexture.h"
#include "mc/client/renderer/texture/TextureUVCoordinateSet.h"
#include "mc/common/Globals.h"
#include "mc/deps/core/container/Blob.h"
#include "mc/deps/core/file/PathView.h"
#include "mc/deps/core/image/Image.h"
#include "mc/deps/core/image/ImageFormat.h"
#include "mc/deps/core/image/ImageUsage.h"
#include "mc/deps/core/math/Matrix.h"
#include "mc/deps/core/math/Vec2.h"
#include "mc/deps/core/math/Vec4.h"
#include "mc/deps/core/renderer/RenderMaterialInfo.h"
#include "mc/deps/core/resource/ResourceFileSystem.h"
#include "mc/deps/core/resource/ResourceLocation.h"
#include "mc/deps/core_graphics/ImageBuffer.h"
#include "mc/deps/core_graphics/enums/PrimitiveMode.h"
#include "mc/deps/json/Value.h"
#include "mc/deps/minecraft_renderer/framebuilder/FrameBuilder.h"
#include "mc/deps/minecraft_renderer/renderer/MaterialPtr.h"
#include "mc/deps/minecraft_renderer/renderer/Mesh.h"
#include "mc/deps/minecraft_renderer/renderer/MeshData.h"
#include "mc/deps/minecraft_renderer/renderer/BedrockTexture.h"
#include "mc/deps/minecraft_renderer/renderer/BedrockTextureData.h"
#include "mc/deps/minecraft_renderer/renderer/TexturePtr.h"
#include "mc/deps/minecraft_renderer/resources/ClientTexture.h"
#include "mc/deps/minecraft_renderer/resources/ServerTexture.h"
#include "mc/deps/renderer/Camera.h"
#include "mc/deps/renderer/MatrixStack.h"
#include "mc/deps/shared_types/legacy/LevelSoundEvent.h"
#include "mc/resources/ResourcePackManager.h"
#include "mc/util/MolangScriptArg.h"
#include "mc/util/MolangSerializer.h"
#include "mc/util/MolangVariableMap.h"
#include "mc/world/ParticleSystemInterface.h"
#include "mc/world/actor/ActorSoundIdentifier.h"
#include "mc/world/level/block/Block.h"
#include "mc/world/level/block/BlockRenderLayer.h"
#include "mc/world/level/Level.h"
#include "mc/world/level/Tick.h"
#include "mc/world/level/block/BrightnessPair.h"
#include "mc/world/level/block/actor/BlockActorRendererId.h"
#include "client/gameplay/ClientShooter.h"
#include "client/render/HitboxDebug.h"
#include "model/HitSurfaceParticles.h"
#include "model/RenderResourceKey.h"
#include "native/BulletHole.h"
#include "net/BulletHolePacket.h"
#include "pack/HoleAssets.h"
#include "mod/TaczMod.h"

namespace tacz::client::holes {
namespace {
namespace h=model::hole;
using Clock=std::chrono::steady_clock;
using Effects=void (LevelRendererPlayer::*)(BaseActorRenderContext&);
static_assert(std::is_same_v<decltype(&LevelRendererPlayer::renderEntityEffects),Effects>);
static_assert(std::is_same_v<decltype(&LevelRendererPlayer::$renderEntityEffects),Effects>);
using Packs=void (ClientInstance::*)(Bedrock::NotNullNonOwnerPtr<ActorResourceDefinitionGroup> const&);
static_assert(std::is_same_v<decltype(&ClientInstance::onActiveResourcePacksChanged),Packs>);
static_assert(std::is_same_v<decltype(&ClientInstance::$onActiveResourcePacksChanged),Packs>);
using Texture=std::variant<std::monostate,mce::TexturePtr,mce::ClientTexture,mce::ServerTexture>;
using Draw=void (mce::Mesh::*)(mce::MeshContext&,mce::MaterialPtr const&,Texture const&,uint,uint,
    OffscreenCaptureDescription const&,mce::IndexBufferContainer const*) const;
static_assert(std::is_same_v<decltype(static_cast<Draw>(&mce::Mesh::renderMesh)),Draw>);
using End=mce::Mesh (Tessellator::*)(Tessellator::UploadMode,std::string_view,SupplementaryFieldAutoGenerationMode);
static_assert(std::is_same_v<decltype(&Tessellator::end),End>);
static_assert(static_cast<unsigned>(SupplementaryFieldAutoGenerationMode::NormalsAndTangents)==1);
static_assert(static_cast<unsigned>(SupplementaryFieldAutoGenerationMode::UVBias)==2);
// Native end() tests these independently as bits, normals/tangents BEFORE UVBias.
constexpr auto HoleFields=static_cast<SupplementaryFieldAutoGenerationMode>(
    static_cast<unsigned>(SupplementaryFieldAutoGenerationMode::NormalsAndTangents)
    |static_cast<unsigned>(SupplementaryFieldAutoGenerationMode::UVBias));
using ParticleSprite=TextureUVCoordinateSet (*)(IRandom&,Block const&);
static_assert(std::is_same_v<decltype(&LevelRendererPlayer::getDestructionParticlesTexture),ParticleSprite>);
static_assert(std::is_same_v<decltype((std::declval<ScreenContext&>().isDrawingMovingBlock)),bool&>);
static_assert(std::is_same_v<decltype((std::declval<ScreenContext&>().isAlphaMaskedTintEnabled)),bool&>);
auto& log() { return TaczMod::getInstance().getSelf().getLogger(); }
struct Hole {
    h::Message message;
    int64_t age=0,life=0;
    unsigned u=0,v=0;
    glm::vec3 offset{0};
    glm::vec3 tracer{1};
    glm::vec4 uv{};
    bool prepared=false,diagnostic=false,drawLogged=false;
    std::optional<mce::Mesh> mesh;
    std::optional<mce::Mesh> glowMesh;
    int meshLight=-1;
    int glowLighting=-1;
    float meshAlpha=-1;
};
struct Pending { uint64_t world,epoch; h::Message message; };
struct GlowTex {
    std::unique_ptr<ResourceLocation> loc, mersLoc;
    std::optional<mce::TexturePtr> tex;
};
struct State {
    h::Pool<std::unique_ptr<Hole>> pool;
    std::deque<Pending> inbox;
    uint64_t epoch=1,packGeneration=0;
    std::optional<model::RenderResourceKey> resources;
    std::optional<mce::MaterialPtr> glowEnergyMaterial;
    std::array<GlowTex, 15> glowTextures;
    std::weak_ptr<mce::TextureGroup> glowOwner;
    uint64_t glowSerial=0;
    unsigned diagnostic=0;
    Clock::time_point deadline;
    Clock::time_point rearmAfter;
    bool enabled=false,failed=false;
    int configLife=400;
    double configFade=.98;
    bool configHitParticleEnable=true,configHitExtraParticleEnable=true;
    int configHitParticleMaxDistance=64;
    bool hitParticleLogged=false;
    bool hitCloudLogged=false;
    bool hitSoundLogged=false;
    uint64_t cloudCheckWorld=0;
    bool cloudChecked=false,cloudReady=false;
    model::hitparticle::HitSoundThrottle hitSoundThrottle;
};
// Explicit pre-teardown release, never GPU destruction at process shutdown.
auto& state=*new State;
std::mutex mutex;
std::mt19937 random{std::random_device{}()};
bool effectsHook=false,packsHook=false;
size_t holesConfigListenerId=0;
void removed(Hole const& hole,char const* reason) {
    if (hole.diagnostic) log().info("[hole-client] remove block=({},{},{}) age={} life={} reason={}",
        hole.message.block.x,hole.message.block.y,hole.message.block.z,hole.age,hole.life,reason);
}
void clearLocked(char const* reason) {
    for (auto const& hole:state.pool.values) removed(*hole,reason);
    state.pool.values.clear(); state.pool.scope={}; state.inbox.clear();
    if (auto owner = state.glowOwner.lock()) {
        for (auto& gt : state.glowTextures) {
            gt.tex.reset();
            if (gt.loc) owner->unloadTexture(*gt.loc, false);
            if (gt.mersLoc) owner->unloadTexture(*gt.mersLoc, false);
        }
    }
    state.glowTextures = {};
    state.glowOwner.reset();
    state.glowEnergyMaterial.reset();
    state.resources.reset(); ++state.epoch; state.failed=false;
    state.diagnostic=0;
    state.cloudCheckWorld=0; state.cloudChecked=false; state.cloudReady=false;
    state.hitSoundThrottle.reset();
}
mce::MaterialPtr const* glowEnergyMaterial() {
    auto& mat = state.glowEnergyMaterial;
    if (!mat) mat.emplace(mce::RenderMaterialGroup::switchable(), HashedString{"charged_creeper"});
    auto* info = mat->mRenderMaterialInfoPtr.get();
    return info && info->mPtr.get() ? &*mat : nullptr;
}
bool ensureGlowTextures(IClientInstance& client) {
    auto group = client.getTextureGroup();
    if (!group) return false;
    if (state.glowOwner.lock().get() == group.get() && state.glowTextures[0].tex.has_value()) return true;
    if (auto prev = state.glowOwner.lock()) {
        for (auto& gt : state.glowTextures) {
            gt.tex.reset();
            if (gt.loc) prev->unloadTexture(*gt.loc, false);
            if (gt.mersLoc) prev->unloadTexture(*gt.mersLoc, false);
        }
    }
    state.glowTextures = {};
    state.glowOwner = group;
    uint64_t const serial = ++state.glowSerial;
    for (int level = 1; level <= 15; ++level) {
        auto& gt = state.glowTextures[static_cast<size_t>(level - 1)];
        std::string const baseName = "tacz/runtime/hole_glow/" + std::to_string(serial) + "/" + std::to_string(level);
        std::array<uint8_t, 4> const whitePx{255, 255, 255, 255};
        mce::Image whiteImg(1, 1, mce::ImageFormat::RGBA8Unorm, mce::ImageUsage::SRGB);
        whiteImg.mAlphaUsage = mce::AlphaUsage::Transparent;
        whiteImg.setRawImage(mce::Blob(whitePx.data(), whitePx.size()));
        gt.loc = std::make_unique<ResourceLocation>(Core::PathView(baseName), ResourceFileSystem::Raw);
        auto& tex = group->uploadTexture(*gt.loc, cg::ImageBuffer(std::move(whiteImg)));

        uint8_t const emissive = static_cast<uint8_t>((level * 254) / 15);
        std::array<uint8_t, 4> const mersPx{0, emissive, 255, 0};
        mce::Image mersImg(1, 1, mce::ImageFormat::RGBA8Unorm, mce::ImageUsage::Data);
        mersImg.mAlphaUsage = mce::AlphaUsage::Data;
        mersImg.setRawImage(mce::Blob(mersPx.data(), mersPx.size()));
        gt.mersLoc = std::make_unique<ResourceLocation>(Core::PathView(baseName + "_mer"), ResourceFileSystem::Raw);
        auto& mersTex = group->uploadTexture(*gt.mersLoc, cg::ImageBuffer(std::move(mersImg)));
        tex.mBedrockMERSTextureData = mersTex.mBedrockTextureData;
        gt.tex.emplace(tex, *gt.loc, cg::TextureSetLayerType::Color);
    }
    return true;
}
class Handler final:public ll::network::PacketHandlerBase<Handler,net::BulletHolePacket> {
public:
    void handlePacket(NetworkIdentifier const&,NetEventCallback&,ll::network::PacketSide,net::BulletHolePacket const& p) const {
        auto world=shooter::worldToken(); if (!world || !p.message) return;
        std::lock_guard lock(mutex);
        if (!state.enabled || world!=shooter::worldToken()) return;
        if (state.inbox.size()==h::Capacity) state.inbox.pop_front();
        state.inbox.push_back({world,state.epoch,*p.message}); // pure data only on network thread
    }
};
void sync(uint64_t world,int dimension) {
    auto const& scope=state.pool.scope;
    if (scope.world==world && scope.dimension==dimension) return;
    // First live scope retains its generation-stamped incoming packets. A transfer
    // drops old packets, including a previous visit to the same dimension.
    if (scope.world) clearLocked("world/dimension");
    state.pool.sync({world,state.epoch,dimension});
}
bool ensureHitCloudReady(uint64_t world) {
    if (state.cloudCheckWorld==world && state.cloudChecked) return state.cloudReady;
    state.cloudCheckWorld=world;
    state.cloudChecked=true;
    state.cloudReady=false;
    auto client=ll::service::getClientInstance();
    if (!client || !shooter::ownsClient(&*client)) return false;
    ResourceLocation loc(Core::PathView(model::hitparticle::HitCloudResourcePath),ResourceFileSystem::UserPackage);
    std::string bytes;
    state.cloudReady=client->getResourcePackManager().load(loc,bytes) && !bytes.empty();
    if (!state.cloudReady) {
        log().warn("[hit-particle] {} missing from active RP stack; falling back to native particle",
            model::hitparticle::HitCloudResourcePath);
    }
    return state.cloudReady;
}
bool spawnCustomCloudParticle(
    Level& level,
    ammo::HitParticleSpec const& spec,
    model::hitparticle::StandardId id,
    float randUnit
) {
    namespace hp=model::hitparticle;
    Json::Value arr(Json::ValueType::ArrayValue);
    auto vars=MolangSerializer::deserializeVariableMap(arr);
    if (!vars) return false;
    auto setVar=[&](char const* name,float value) {
        HashedString key(name);
        vars->setMolangVariable(key.getHash(),key.c_str(),MolangScriptArg(value),false);
    };
    auto const vel=spec.velocity*20.0;
    float const life=spec.lifetimeTicks ? std::max(0.05f,static_cast<float>(*spec.lifetimeTicks)*0.05f) : 1.0f;
    glm::vec3 const rgb=hp::resolveCloudColor(id,spec.color,randUnit);
    float const size=hp::resolveCloudSize(id,spec.scale,randUnit);
    float const ay=hp::resolveCloudAccelY(id);
    setVar("variable.tacz_vx",static_cast<float>(vel.x));
    setVar("variable.tacz_vy",static_cast<float>(vel.y));
    setVar("variable.tacz_vz",static_cast<float>(vel.z));
    setVar("variable.tacz_life",life);
    setVar("variable.tacz_r",rgb.r);
    setVar("variable.tacz_g",rgb.g);
    setVar("variable.tacz_b",rgb.b);
    setVar("variable.tacz_size",size);
    setVar("variable.tacz_ay",ay);
    level.addParticleEffect(
        HashedString{hp::HitCloudEffectId},
        Vec3{static_cast<float>(spec.position.x),static_cast<float>(spec.position.y),static_cast<float>(spec.position.z)},
        *vars
    );
    if (!state.hitCloudLogged) {
        state.hitCloudLogged=true;
        log().info("[hit-particle] first custom cloud rgb=({:.3f},{:.3f},{:.3f}) size={:.3f} life={:.2f}s",
            rgb.r,rgb.g,rgb.b,size,life);
    }
    return true;
}
void playHitBlockSound(LocalPlayer& player,Block const& block,h::Message const& m) {
    namespace hp=model::hitparticle;
    auto const pos=player.getPosition();
    if (!hp::isCloseEnough({pos.x,pos.y,pos.z},m.hit,state.configHitParticleMaxDistance)) return;
    std::string soundKey="stone";
    if (auto const* gfx=BlockGraphics::getForBlock(block);gfx) {
        auto const& soundOpt=gfx->mSoundType.get();
        if (soundOpt && !soundOpt->empty()) {
            soundKey=*soundOpt;
        }
    }
    uint64_t const tick=player.getLevel().getCurrentTick().tickID;
    if (!state.hitSoundThrottle.tryAcquire(tick,soundKey)) return;
    player.getLevel().playSound(
        SharedTypes::Legacy::LevelSoundEvent::Step,
        Vec3{static_cast<float>(m.hit.x),static_cast<float>(m.hit.y),static_cast<float>(m.hit.z)},
        static_cast<int>(block.mNetworkId),
        ActorSoundIdentifier{player},
        false
    );
    if (!state.hitSoundLogged) {
        state.hitSoundLogged=true;
        log().info("[hit-sound] first play block={} soundType={} netId={}",
            block.getTypeName(),soundKey,static_cast<int>(block.mNetworkId));
    }
}
void spawnHitParticles(LocalPlayer& player,pack::GunPackRegistry const& packs,Block const& block,h::Message const& m) {
    namespace hp=model::hitparticle;
    if (!state.configHitParticleEnable) return;
    auto const pos=player.getPosition();
    if (!hp::isCloseEnough({pos.x,pos.y,pos.z},m.hit,state.configHitParticleMaxDistance)) return;
    Level& level=player.getLevel();
    BlockPos const blockPos{m.block.x,m.block.y,m.block.z};
    std::normal_distribution<double> gauss(0.0,1.0);
    auto gauss3=[&] { return glm::dvec3{gauss(random),gauss(random),gauss(random)}; };

    size_t blockSpawned=0;
    auto const configuredCount=pack::holeBlockParticleCount(packs,m);
    int const blockCount=configuredCount
        ? std::min(*configuredCount,hp::MaxBlockParticleCount)
        : hp::DefaultBlockParticleCount;
    if (blockCount>0) {
        std::vector<ammo::HitParticleSpec> specs;
        specs.reserve(static_cast<size_t>(blockCount));
        for (int i=0;i<blockCount;++i) {
            ammo::HitParticleSpec s;
            s.position=hp::randomPosition(m.hit,m.face,hp::DefaultSurfaceOffset,hp::DefaultRandomOffset,gauss3());
            s.velocity=hp::randomVelocity(m.face,hp::DefaultBlockNormalSpeed,hp::DefaultBlockRandomSpeed,
                hp::DefaultBlockSpreadAngle,gauss(random),gauss(random),gauss3());
            specs.push_back(s);
        }
        if (m.incendiary) {
            for (auto const& s:specs) {
                if (ammo::spawnStandardHitParticle(level,ParticleType::Lava,s)) ++blockSpawned;
            }
        } else {
            blockSpawned=ammo::spawnTerrainHitParticles(level,blockPos,block,specs);
        }
    }

    int extraSpawned=0;
    if (state.configHitExtraParticleEnable) {
        if (auto list=pack::holeSurfaceParticles(packs,m); list && !list->empty()) {
            auto standardParticle=[](hp::StandardId id) -> std::optional<ParticleType> {
                switch (id) {
                case hp::StandardId::Smoke: return ParticleType::Smoke;
                case hp::StandardId::LargeSmoke: return ParticleType::LargeSmoke;
                case hp::StandardId::Flame: return ParticleType::Flame;
                case hp::StandardId::BlueFlame: return ParticleType::BlueFlame;
                case hp::StandardId::Lava: return ParticleType::Lava;
                case hp::StandardId::Crit: return ParticleType::Crit;
                case hp::StandardId::ElectricSpark: return ParticleType::ElectricSpark;
                case hp::StandardId::EndRod: return ParticleType::EndRod;
                case hp::StandardId::Explode: return ParticleType::Explode;
                case hp::StandardId::HugeExplosion: return ParticleType::HugeExplosion;
                case hp::StandardId::CampfireSmoke: return ParticleType::CampfireSmoke;
                case hp::StandardId::CampfireSmokeTall: return ParticleType::CampfireSmokeTall;
                case hp::StandardId::MyceliumDust: return ParticleType::MyceliumDust;
                case hp::StandardId::Portal: return ParticleType::Portal;
                case hp::StandardId::DragonBreath: return ParticleType::DragonBreath;
                case hp::StandardId::WaterSplash: return ParticleType::WaterSplash;
                case hp::StandardId::Bubble: return ParticleType::Bubble;
                case hp::StandardId::WhiteSmoke: return ParticleType::WhiteSmoke;
                case hp::StandardId::DustPlume: return ParticleType::DustPlume;
                case hp::StandardId::Snowflake: return ParticleType::Snowflake;
                case hp::StandardId::Soul: return ParticleType::Soul;
                case hp::StandardId::SculkSoul: return ParticleType::SculkSoul;
                case hp::StandardId::Wax: return ParticleType::Wax;
                case hp::StandardId::CherryLeaves: return ParticleType::CherryLeaves;
                default: return std::nullopt;
                }
            };
            int remaining=hp::MaxDisplayParticleCountPerHit;
            for (auto const& entry:*list) {
                auto const resolved=hp::classifyParticle(entry.name);
                if (resolved.kind==hp::Kind::Unsupported || remaining<=0) continue;
                int const count=std::min(hp::randomCount(entry,[&](int bound) {
                    std::uniform_int_distribution<int> dist(0,bound-1);
                    return dist(random);
                }),remaining);
                if (count<=0) continue;
                std::vector<ammo::HitParticleSpec> specs;
                specs.reserve(static_cast<size_t>(count));
                std::optional<glm::vec3> color=entry.color ? hp::parseColorHex(*entry.color) : std::nullopt;
                if (!color && (resolved.kind==hp::Kind::Dust || resolved.kind==hp::Kind::DustColorTransition)) {
                    color=hp::DefaultDustColor;
                }
                std::optional<float> scale;
                if (entry.scale && *entry.scale>0.f) {
                    scale=*entry.scale;
                } else if (resolved.kind==hp::Kind::Dust || resolved.kind==hp::Kind::DustColorTransition) {
                    float const posScale=hp::positiveScale(entry);
                    if (posScale>0.f) scale=posScale;
                }
                int const life=entry.clampedLifeTime();
                float const surfOff=entry.clampedSurfaceOffset();
                float const randOff=entry.clampedRandomOffset();
                float const normSpd=entry.clampedNormalSpeed();
                float const randSpd=entry.clampedRandomSpeed();
                float const spread=entry.clampedSpreadAngle();
                for (int i=0;i<count;++i) {
                    ammo::HitParticleSpec s;
                    s.position=hp::randomPosition(m.hit,m.face,surfOff,randOff,gauss3());
                    s.velocity=hp::randomVelocity(m.face,normSpd,randSpd,spread,gauss(random),gauss(random),gauss3());
                    s.lifetimeTicks=life;
                    s.color=color;
                    s.scale=scale;
                    specs.push_back(s);
                }
                int spawned=0;
                switch (resolved.kind) {
                case hp::Kind::Block:
                    spawned=static_cast<int>(ammo::spawnTerrainHitParticles(level,blockPos,block,specs));
                    break;
                case hp::Kind::FallingDust: {
                    int const netId=static_cast<int>(block.mNetworkId);
                    if (ammo::spawnStandardHitParticle(level,ParticleType::FallingDust,specs[0],netId)) {
                        ++spawned;
                        for (size_t i=1;i<specs.size();++i) {
                            if (ammo::spawnStandardHitParticle(level,ParticleType::FallingDust,specs[i],netId)) ++spawned;
                        }
                    } else {
                        spawned=static_cast<int>(ammo::spawnTerrainHitParticles(level,blockPos,block,specs));
                    }
                    break;
                }
                case hp::Kind::Dust:
                case hp::Kind::DustColorTransition:
                    for (auto const& s:specs) {
                        if (ammo::spawnStandardHitParticle(level,ParticleType::RedDust,s)) ++spawned;
                    }
                    break;
                case hp::Kind::Standard:
                    if (hp::usesCustomCloudEffect(resolved.standard) && ensureHitCloudReady(state.pool.scope.world)) {
                        std::uniform_real_distribution<float> unit(0.0f,1.0f);
                        for (auto const& s:specs) {
                            if (spawnCustomCloudParticle(level,s,resolved.standard,unit(random))) ++spawned;
                        }
                    } else if (auto type=standardParticle(resolved.standard)) {
                        for (auto const& s:specs) {
                            if (ammo::spawnStandardHitParticle(level,*type,s)) ++spawned;
                        }
                    }
                    break;
                default:
                    break;
                }
                extraSpawned+=spawned;
                remaining-=spawned;
                if (remaining<=0) break;
            }
        }
    }
    if (!state.hitParticleLogged) {
        state.hitParticleLogged=true;
        log().info("[hit-particle] first spawn block=({},{},{}) incendiary={} blockSpawned={} extraSpawned={}",
            m.block.x,m.block.y,m.block.z,m.incendiary,blockSpawned,extraSpawned);
    }
}
void receive(LocalPlayer& player) {
    auto world=shooter::worldToken(); int dimension=player.getDimensionId();
    sync(world,dimension);
    auto& region=player.getDimensionBlockSource();
    while (!state.inbox.empty()) {
        auto p=std::move(state.inbox.front()); state.inbox.pop_front();
        if (p.world!=world || p.epoch!=state.epoch || p.message.dimension!=dimension) continue;
        auto const& packs=TaczMod::getInstance().gunPacks();
        auto const& block=region.getBlock(BlockPos{p.message.block.x,p.message.block.y,p.message.block.z});
        auto why=native::holeAttachment(region,p.message);
        if (native::holeTarget(block) || why!=h::Removal::Keep) {
            if (state.diagnostic && Clock::now()<state.deadline) {
                --state.diagnostic;
                log().info("[hole-client] skip block=({},{},{}) reason={}",p.message.block.x,p.message.block.y,
                    p.message.block.z,native::holeTarget(block) ? "target" : h::reason(why));
            }
            continue;
        }
        spawnHitParticles(player,packs,block,p.message);
        playHitBlockSound(player,block,p.message);
        if (!pack::holeEnabled(packs,p.message)) continue;
        auto hole=std::make_unique<Hole>(); hole->message=std::move(p.message);
        hole->diagnostic=state.diagnostic && Clock::now()<state.deadline;
        if (hole->diagnostic) --state.diagnostic;
        std::uniform_int_distribution<unsigned> uvOffset(0,15);
        std::uniform_real_distribution<float> posOffset(0.f,1.f);
        hole->u=uvOffset(random); hole->v=uvOffset(random);
        hole->offset=h::randomOffset(hole->message.face,posOffset(random));
        if (state.configLife<=1) hole->life=state.configLife;
        else {
            std::uniform_int_distribution<uint32_t> life(0,uint32_t(state.configLife/2-1));
            hole->life=h::lifetime(state.configLife,life(random));
        }
        hole->tracer=pack::holeTracer(packs,hole->message);
        if (hole->diagnostic) log().info("[hole-client] received block=({},{},{}) face={} life={} offsets={}/{} tint=({:.4f},{:.4f},{:.4f})",
            hole->message.block.x,hole->message.block.y,hole->message.block.z,hole->message.face,hole->life,
            hole->u,hole->v,hole->tracer.x,hole->tracer.y,hole->tracer.z);
        if (!hole->life) { removed(*hole,"lifetime"); continue; }
        if (state.pool.values.size()==h::Capacity) removed(*state.pool.values.front(),"cap-oldest");
        state.pool.push(std::move(hole));
    }
}
void applyHoleConfig(model::config::ClientConfig const& cfg) {
    std::lock_guard lock(mutex);
    state.configLife                   = cfg.bulletHoleParticleLife;
    state.configFade                   = cfg.bulletHoleParticleFadeThreshold;
    state.configHitParticleEnable      = cfg.hitParticleEnable;
    state.configHitExtraParticleEnable = cfg.hitExtraParticleEnable;
    state.configHitParticleMaxDistance = cfg.hitParticleMaxDistance;
}
void configure() {
    applyHoleConfig(config::clientConfig());
}
void build(ScreenContext& screen,Hole& hole,int lighting) {
    auto alpha=h::alpha(hole.age,hole.life,state.configFade);
    auto light=h::light(hole.age);
    bool const baseDirty = !hole.mesh || hole.meshLight!=light || hole.meshAlpha!=alpha;
    bool const glowDirty = (light > 0) ? (!hole.glowMesh || hole.meshLight!=light || hole.glowLighting!=lighting) : hole.glowMesh.has_value();
    if (!baseDirty && !glowDirty) return;

    auto vertices=h::vertices(hole.message.face);
    if (baseDirty) {
        hole.mesh.reset();
        auto colour=h::tint(hole.tracer,hole.age);
        auto uv=hole.uv;
        std::array<glm::vec2,4> tex={glm::vec2{uv.z,uv.w},{uv.z,uv.y},{uv.x,uv.y},{uv.x,uv.w}};
        Tessellator batch(screen.tessellator.mBufferResourceService);
        batch.begin({},mce::PrimitiveMode::QuadList,4,false);
        batch.color(colour.r,colour.g,colour.b,alpha);
        for (size_t i=0;i<4;++i) {
            batch.mNextUV[0]=tex[i]; // native end(UVBias) packs once, with per-quad edge flags
            batch.mNextUV[1]=h::lightUV(hole.age);
            batch.mNextNormal=glm::vec4(h::normals[hole.message.face],0);
            batch.mNextPBRTextureIdx=h::NoPbr;
            // Keep geometry near origin: native half-position packing must not swallow
            // the .0005 lift at large world coordinates. Translate only in the matrix.
            batch.vertex(vertices[i].x,vertices[i].y,vertices[i].z);
        }
        hole.mesh.emplace(batch.end(Tessellator::UploadMode::Buffered,"tacz bullet hole",
            HoleFields));
        if (!hole.mesh->isValid() || hole.mesh->mMeshData->mTangents->size()!=4)
            throw std::runtime_error("SingleBlock hole mesh/tangent generation incomplete");
    }

    if (light <= 0) {
        hole.glowMesh.reset();
        hole.glowLighting = lighting;
    } else if (glowDirty) {
        hole.glowMesh.reset();
        float const intensity = static_cast<float>(light) / 15.0f;
        glm::vec3 const lift = h::normals[hole.message.face] * 0.0004f;
        std::array<glm::vec2, 4> const glowUV{glm::vec2{0.f, 0.f}, {1.f, 0.f}, {1.f, 1.f}, {0.f, 1.f}};
        bool const isRtx = (lighting == 1);
        Tessellator batch(screen.tessellator.mBufferResourceService);
        batch.begin({}, mce::PrimitiveMode::QuadList, 4, false);
        if (isRtx) {
            batch.color(hole.tracer.r * intensity, hole.tracer.g * intensity, hole.tracer.b * intensity, 0.85f * intensity);
        } else {
            batch.color(hole.tracer.r * intensity * 0.85f, hole.tracer.g * intensity * 0.85f, hole.tracer.b * intensity * 0.85f, 1.0f);
        }
        for (size_t i = 0; i < 4; ++i) {
            batch.mNextUV[0] = glowUV[i];
            batch.mNextUV[1] = h::lightUV(0);
            batch.mNextNormal = glm::vec4(h::normals[hole.message.face], 0);
            batch.mNextPBRTextureIdx = h::NoPbr;
            glm::vec3 const v = vertices[i] + lift;
            batch.vertex(v.x, v.y, v.z);
        }
        hole.glowMesh.emplace(batch.end(
            Tessellator::UploadMode::Buffered,
            "tacz bullet hole glow",
            isRtx ? HoleFields : SupplementaryFieldAutoGenerationMode::None
        ));
        hole.glowLighting = lighting;
    }
    hole.meshLight=light; hole.meshAlpha=alpha;
}
struct MatrixScope {
    MatrixStack::MatrixStackRef ref;
    explicit MatrixScope(MatrixStack& stack):ref(stack.push(false)) { ref.stack->_isDirty=true; }
    ~MatrixScope() {
        ref.stack->_isDirty=true;
        if (ref.stack->sortOrigin->has_value() && ref.stack->stack->size()-1<=ref.stack->sortOrigin->value())
            ref.stack->sortOrigin->reset();
        ref.stack->stack->pop_back(); ref.mat=nullptr; ref.stack=nullptr;
    }
};
void draw(BaseActorRenderContext& context) {
    auto& client=context.mClientInstance; auto* player=client.getLocalPlayer();
    if (!player) return;
    sync(shooter::worldToken(),player->getDimensionId());
    auto& screen=context.mScreenContext;
    auto textures=client.getTextureGroup(); auto buffers=screen.tessellator.mBufferResourceService.lock();
    auto* builder=renderDragonFrameBuilder();
    int lighting=builder && builder->isRayTracingEnabled() ? 1 : builder && builder->isDeferredEnabled() ? 2 : 0;
    model::RenderResourceKey key{shooter::worldToken(),reinterpret_cast<uintptr_t>(&client),
        reinterpret_cast<uintptr_t>(textures.get()),reinterpret_cast<uintptr_t>(buffers.get()),
        reinterpret_cast<uintptr_t>(builder),lighting};
    if (!key.ready()) return;
    auto generation=TaczMod::getInstance().gunPacks().generation();
    if ((state.resources && *state.resources!=key) || (state.packGeneration && state.packGeneration!=generation)) {
        clearLocked("render resources/pack reload"); sync(shooter::worldToken(),player->getDimensionId());
    }
    state.resources=key; state.packGeneration=generation;
    if (state.failed || state.pool.values.empty() || !context.mImpl) return;
    auto& renderers=client.getBlockEntityRenderDispatcher().mRenderers.get();
    auto* moving=static_cast<MovingBlockActorRenderer*>(renderers[BlockActorRendererId::MovingBlock].get());
    auto* lightTexture=client.getLightTexture();
    auto& stack=screen.camera.worldMatrixStack.get();
    if (!moving || !lightTexture || stack.stack->empty()) return;
    auto camera=context.mImpl->mCameraPosition.get();
    auto base=stack.top()._m.get();
    auto& region=player->getDimensionBlockSource();
    Texture atlas=moving->mAtlasTexture.get(); // borrow native block atlas for this submission only
    auto const& material=moving->mBlockMaterials[static_cast<int>(BlockRenderLayer::RenderlayerBlend)].get();
    for (auto const& ptr:state.pool.values) {
        auto& hole=*ptr;
        if (!hole.prepared) {
            auto const& m=hole.message;
            auto const& block=region.getBlock(BlockPos{m.block.x,m.block.y,m.block.z});
            // Vanilla destruction-particle sprite, independent of the hit face.
            auto sprite=LevelRendererPlayer::getDestructionParticlesTexture(player->getLevel().getIRandom(),block);
            hole.uv=h::patch({sprite._u0,sprite._v0,sprite._u1,sprite._v1},hole.u,hole.v);
            if (hole.diagnostic) {
                // Log native metadata while the sprite is alive; never retain
                // texture-set pointers/handles across reloads or use its block
                // PBR handle as a substitute for per-hole emission.
                log().info("[hole-client] source block=({},{},{}) sourceFile={} textureSetTranslation={} layer=Color(0) spritePBR={} submittedPBR={} atlasUV=({:.9f},{:.9f})..({:.9f},{:.9f}) texSize={}x{} sourceSize={}x{} offsets={}/{}",
                    m.block.x,m.block.y,m.block.z,sprite.sourceFileLocation->mPath->value,
                    sprite.textureSetTranslationIndex,sprite.mPBRTextureDataHandle,h::NoPbr,
                    sprite._u0,sprite._v0,sprite._u1,sprite._v1,
                    sprite._texSizeW,sprite._texSizeH,sprite._sourceImageWidth,sprite._sourceImageHeight,hole.u,hole.v);
                if (auto* texture=std::get_if<mce::TexturePtr>(&atlas)) {
                    auto const& location=texture->mResourceLocationPtr.get();
                    auto const& data=texture->mClientTexture.get();
                    // Resolve through the typed native layer API, not a guessed
                    // texture-set translation layout. This comparison is CPU
                    // resource evidence, not a GPU capture.
                    std::optional<mce::TexturePtr> color;
                    if (location) color.emplace(textures->getTexture(*location,false,std::nullopt,cg::TextureSetLayerType::Color));
                    log().info("[hole-client] atlas block=({},{},{}) resource={} requestedLayer=Color(0) colorResourceMatch={} loaded={} boundSize={}x{}",
                        m.block.x,m.block.y,m.block.z,location ? location->mPath->value : "<unavailable>",
                        data && color && data==color->mClientTexture.get(),bool(data),
                        data ? data->mTextureDescription->mWidth : 0,data ? data->mTextureDescription->mHeight : 0);
                }
            }
            hole.prepared=true;
        }
        build(screen,hole,lighting);
        BrightnessPair brightness; brightness.sky->mValue=h::light(hole.age); brightness.block->mValue=h::light(hole.age);
        ActorShaderManager::setupShaderParameters(screen,region,brightness,glm::vec4(0),1.f,true,
            *lightTexture,Vec2{1,1},Vec4{0,0,0,0});
        auto relative=hole.message.hit-glm::dvec3{camera.x,camera.y,camera.z}+glm::dvec3(hole.offset);
        MatrixScope matrix(stack);
        matrix.ref.mat->_m=glm::translate(base,glm::vec3(relative));
        {
            h::SingleBlockScope flags(screen.isDrawingMovingBlock,screen.isAlphaMaskedTintEnabled);
            hole.mesh->renderMesh(screen,material,atlas,0,4,OffscreenCaptureDescription{},nullptr);
        }
        int const glowLight = h::light(hole.age);
        if (hole.glowMesh && glowLight >= 1 && glowLight <= 15 && ensureGlowTextures(client)) {
            if (auto const& glowTexPtr = state.glowTextures[static_cast<size_t>(glowLight - 1)].tex) {
                BrightnessPair full;
                full.sky->mValue = 15;
                full.block->mValue = 15;
                if (lighting == 1) {
                    ActorShaderManager::setupShaderParameters(screen, region, full, glm::vec4(1), 1.f, true,
                        *lightTexture, Vec2{1, 1}, Vec4{0, 0, 0, 0});
                    h::SingleBlockScope glowFlags(screen.isDrawingMovingBlock, screen.isAlphaMaskedTintEnabled);
                    hole.glowMesh->renderMesh(screen, material, Texture{*glowTexPtr}, 0, 4, OffscreenCaptureDescription{}, nullptr);
                } else if (auto const* energy = glowEnergyMaterial()) {
                    ActorShaderManager::setupShaderParameters(screen, region, full, glm::vec4(1), 1.f, true,
                        *lightTexture, Vec2{1, 1}, Vec4{15.f, 15.f, 1.f, 1.f});
                    hole.glowMesh->renderMesh(screen, *energy, Texture{*glowTexPtr}, 0, 4, OffscreenCaptureDescription{}, nullptr);
                }
            }
        }
        if (hole.diagnostic && !hole.drawLogged) {
            hole.drawLogged=true;
            log().info("[hole-client] draw backend={} encoding=native-UVBias block=({},{},{}) particleUV=({:.9f},{:.9f})..({:.9f},{:.9f}) life={} light={} alpha={:.4f} SingleBlock=true tangents=4 PBR=65535",
                lighting==1 ? "RTX" : lighting==2 ? "deferred" : "normal",hole.message.block.x,hole.message.block.y,hole.message.block.z,
                hole.uv.x,hole.uv.y,hole.uv.z,hole.uv.w,hole.life,h::light(hole.age),hole.meshAlpha);
        }
    }
}
// Fresh production hook. Primary LevelRendererCamera override, original always first.
LL_TYPE_INSTANCE_HOOK(HoleEffects,ll::memory::HookPriority::Normal,LevelRendererPlayer,
    &LevelRendererPlayer::$renderEntityEffects,void,BaseActorRenderContext& context) {
    origin(context);
    if (!shooter::worldToken() || !shooter::ownsClient(&context.mClientInstance)) return;
    ammo::draw(*this,context);
    hitboxdebug::draw(*this,context);
    blockrender::drawDisplaySlotPreview(*this,context);
    std::lock_guard lock(mutex);
    if (!state.enabled) return;
    try { draw(context); }
    catch (std::exception const& e) {
        if (!state.failed) log().error("[hole-client] draw disabled until lifecycle/resource reset: {}",e.what());
        state.failed=true;
    } catch (...) {
        if (!state.failed) log().error("[hole-client] draw disabled until lifecycle/resource reset");
        state.failed=true;
    }
}
LL_TYPE_INSTANCE_HOOK(HolePacksChanged,ll::memory::HookPriority::Normal,ClientInstance,
    &ClientInstance::$onActiveResourcePacksChanged,void,
    Bedrock::NotNullNonOwnerPtr<ActorResourceDefinitionGroup> const& definitions) {
    bool owned=shooter::ownsClient(thisFor<IClientInstance>());
    struct TrailReloadScope {
        bool owned;
        explicit TrailReloadScope(bool value):owned(value) { if (owned) campfiretrail::resourceReload(true); }
        ~TrailReloadScope() { if (owned) campfiretrail::resourceReload(false); }
    } trailReload(owned);
    if (owned) clear();
    origin(definitions);
}
} // namespace
void clear() { ammo::clear(); hitboxdebug::clear(); std::lock_guard lock(mutex); clearLocked("world/resource reload"); }
void tick() {
    hitboxdebug::tick();
    if (!shooter::worldToken()) return;
    auto client=ll::service::getClientInstance();
    if (!client || !shooter::ownsClient(&*client)) return;
    auto* player=client->getLocalPlayer(); if (!player) return;
    std::lock_guard lock(mutex);
    if (!state.enabled) return;
    sync(shooter::worldToken(),player->getDimensionId());
    auto& region=player->getDimensionBlockSource();
    for (auto it=state.pool.values.begin();it!=state.pool.values.end();) {
        auto& hole=**it; ++hole.age;
        auto why=hole.age>=hole.life ? h::Removal::Expired : native::holeAttachment(region,hole.message);
        if (why!=h::Removal::Keep) { removed(hole,h::reason(why)); it=state.pool.values.erase(it); }
        else ++it;
    }
    receive(*player); // newly received particles start at age zero
}
void enable() {
    configure();
    if (!holesConfigListenerId) holesConfigListenerId = config::addClientListener(applyHoleConfig);
    state.enabled=true;
    hitboxdebug::enable();
    effectsHook=HoleEffects::hook()==0; packsHook=HolePacksChanged::hook()==0;
    if (!effectsHook || !packsHook) {
        state.enabled=false;
        log().error("[hole-client] required hook unavailable; holes disabled: effects={} packs={}",effectsHook,packsHook);
    }
}
void disable() {
    if (holesConfigListenerId) {
        config::removeClientListener(holesConfigListenerId);
        holesConfigListenerId = 0;
    }
    if (effectsHook) HoleEffects::unhook(); if (packsHook) HolePacksChanged::unhook();
    effectsHook=packsHook=false;
    std::lock_guard lock(mutex); clearLocked("disable"); state.enabled=false;
    hitboxdebug::disable();
}
} // namespace tacz::client::holes
