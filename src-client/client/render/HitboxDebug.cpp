#include "client/render/HitboxDebug.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <unordered_set>
#include <variant>
#include <vector>

#include <glm/glm.hpp>

#include "ll/api/mod/Mod.h"
#include "ll/api/mod/ModManagerRegistry.h"
#include "ll/api/network/packet/Packet.h"
#include "mc/client/game/IClientInstance.h"
#include "mc/client/gui/screens/ScreenContext.h"
#include "mc/client/options/IOptionRegistry.h"
#include "mc/client/player/LocalPlayer.h"
#include "mc/client/renderer/ActorShaderManager.h"
#include "mc/client/renderer/BaseActorRenderContext.h"
#include "mc/client/renderer/SupplementaryFieldAutoGenerationMode.h"
#include "mc/client/renderer/Tessellator.h"
#include "mc/client/renderer/TextureGroup.h"
#include "mc/client/renderer/blockactor/BlockActorRenderDispatcher.h"
#include "mc/client/renderer/blockactor/MovingBlockActorRenderer.h"
#include "mc/deps/core/container/Blob.h"
#include "mc/deps/core/file/PathView.h"
#include "mc/deps/core/image/Image.h"
#include "mc/deps/core/image/ImageFormat.h"
#include "mc/deps/core/image/ImageUsage.h"
#include "mc/deps/core/math/Color.h"
#include "mc/deps/core/math/Matrix.h"
#include "mc/deps/core/math/Vec2.h"
#include "mc/deps/core/math/Vec3.h"
#include "mc/deps/core/math/Vec4.h"
#include "mc/deps/core/resource/ResourceFileSystem.h"
#include "mc/deps/core/resource/ResourceLocation.h"
#include "mc/deps/core/string/HashedString.h"
#include "mc/deps/core_graphics/ImageBuffer.h"
#include "mc/deps/core_graphics/enums/PrimitiveMode.h"
#include "mc/deps/minecraft_renderer/renderer/BedrockTexture.h"
#include "mc/deps/minecraft_renderer/renderer/BedrockTextureData.h"
#include "mc/deps/minecraft_renderer/renderer/MaterialPtr.h"
#include "mc/deps/minecraft_renderer/renderer/Mesh.h"
#include "mc/deps/minecraft_renderer/renderer/TexturePtr.h"
#include "mc/deps/minecraft_renderer/resources/ClientTexture.h"
#include "mc/deps/minecraft_renderer/resources/OffscreenCaptureDescription.h"
#include "mc/deps/minecraft_renderer/resources/ServerTexture.h"
#include "mc/deps/renderer/Camera.h"
#include "mc/deps/renderer/MatrixStack.h"
#include "mc/deps/renderer/ShaderColor.h"
#include "mc/deps/shared_types/legacy/actor/ActorLocation.h"
#include "mc/world/actor/Actor.h"
#include "mc/world/actor/ActorCategory.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/level/BlockSource.h"
#include "mc/world/level/Level.h"
#include "mc/world/level/block/BlockRenderLayer.h"
#include "mc/world/level/block/BrightnessPair.h"
#include "mc/world/level/block/actor/BlockActorRendererId.h"
#include "mc/world/phys/AABB.h"

#include "client/gameplay/ClientShooter.h"
#include "config/RuntimeConfig.h"
#include "mod/TaczMod.h"
#include "model/AmmoVisual.h"
#include "model/BulletHole.h"
#include "model/HitboxDebug.h"
#include "model/RenderResourceKey.h"
#include "net/BulletDebugHitPacket.h"
#include "net/HeadshotConfigPacket.h"

namespace tacz::client::hitboxdebug {
namespace {

using TextureVariant = std::variant<std::monostate, mce::TexturePtr, mce::ClientTexture, mce::ServerTexture>;

struct MatrixScope {
    MatrixStack::MatrixStackRef ref;
    explicit MatrixScope(MatrixStack& s) : ref(s.push(false)) { ref.stack->_isDirty = true; }
    ~MatrixScope() {
        if (ref.stack && !ref.stack->stack->empty()) {
            ref.stack->_isDirty = true;
            if (ref.stack->sortOrigin->has_value()
                && (ref.stack->stack->size() - 1) <= ref.stack->sortOrigin->value()) {
                ref.stack->sortOrigin->reset();
            }
            ref.stack->stack->pop_back();
        }
        ref.mat   = nullptr;
        ref.stack = nullptr;
    }
};

struct RestoreColor {
    ShaderColor& shader;
    mce::Color   previous;
    ~RestoreColor() {
        shader.color = previous;
        shader.dirty = true;
    }
};

struct State {
    std::mutex                             mutex;
    bool                                   enabled         = false;
    bool                                   lamiumChecked   = false;
    bool                                   lamiumPresent   = false;
    int64_t                                lastPollMs      = 0;
    std::filesystem::path                  settingsPath;
    std::filesystem::file_time_type        lastMtime{};
    bool                                   hasMtime = false;
    model::hitboxdebug::LamiumOverlayState overlay;
    model::hitboxdebug::HeadshotBoxMap     customHeadshotBoxes;
    model::hitboxdebug::HitMarkerPool      pool;

    model::RenderResourceKey        resourceKey{};
    std::weak_ptr<mce::TextureGroup> whiteOwner;
    std::unique_ptr<ResourceLocation> whiteLocation;
    std::unique_ptr<ResourceLocation> mersLocation;
    std::optional<mce::TexturePtr>  whiteTexture;
    uint64_t                        textureSerial = 0;
};

// Intentionally leaked across process teardown so static destruction never races game/GL resources.
State& state = *new State;

int64_t nowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch()
    )
        .count();
}

void releaseWhiteTextureLocked() {
    state.whiteTexture.reset();
    if (auto owner = state.whiteOwner.lock(); owner) {
        if (state.whiteLocation) owner->unloadTexture(*state.whiteLocation, false);
        if (state.mersLocation) owner->unloadTexture(*state.mersLocation, false);
    }
    state.whiteLocation.reset();
    state.mersLocation.reset();
    state.whiteOwner.reset();
}

void ensureSettingsPathLocked() {
    if (!state.settingsPath.empty()) return;
    auto const modDir  = TaczMod::getInstance().getSelf().getModDir();
    state.settingsPath = modDir.parent_path() / "Lamium" / "config" / "settings.json";
}

void pollLamiumLocked(bool force) {
    if (!state.enabled) return;
    int64_t const now = nowMs();
    if (!force && state.lastPollMs > 0 && (now - state.lastPollMs) < 200) return;
    state.lastPollMs = now;

    if (!state.lamiumChecked) {
        state.lamiumPresent = ll::mod::ModManagerRegistry::getInstance().hasMod("Lamium");
        state.lamiumChecked = true;
        if (state.lamiumPresent) {
            ensureSettingsPathLocked();
        }
    }
    if (!state.lamiumPresent) {
        state.overlay = {};
        state.pool.clear();
        return;
    }

    ensureSettingsPathLocked();
    std::error_code ec;
    if (!std::filesystem::exists(state.settingsPath, ec) || ec) {
        state.overlay  = {};
        state.hasMtime = false;
        state.pool.clear();
        return;
    }
    auto const mtime = std::filesystem::last_write_time(state.settingsPath, ec);
    if (ec) return;
    if (!force && state.hasMtime && mtime == state.lastMtime) {
        return;
    }

    std::ifstream in(state.settingsPath, std::ios::binary);
    if (!in) return;
    std::ostringstream ss;
    ss << in.rdbuf();
    // Ignore transient partial writes while keeping the prior state until the file finishes writing.
    auto parsed = model::hitboxdebug::parseLamiumSettingsJson(ss.str());
    if (!parsed) return;

    state.lastMtime      = mtime;
    state.hasMtime       = true;
    bool const turnedOff = state.overlay.hitboxes && !parsed->hitboxes;
    state.overlay        = *parsed;
    if (turnedOff || !state.overlay.hitboxes) {
        state.pool.clear();
    }
}

bool ensureWhiteTextureLocked(IClientInstance& client, model::RenderResourceKey const& key) {
    if (state.resourceKey != key) {
        releaseWhiteTextureLocked();
        state.resourceKey = key;
    }
    if (state.whiteTexture) return true;

    auto group = client.getTextureGroup();
    if (!group) return false;

    std::array<uint8_t, 4> const rgba{255, 255, 255, 255};
    mce::Image image(1, 1, mce::ImageFormat::RGBA8Unorm, mce::ImageUsage::SRGB);
    image.mAlphaUsage = mce::AlphaUsage::Transparent;
    image.setRawImage(mce::Blob(rgba.data(), rgba.size()));

    std::string const name =
        "tacz/runtime/hitbox/" + std::to_string(key.world) + "/" + std::to_string(++state.textureSerial);
    state.whiteLocation = std::make_unique<ResourceLocation>(Core::PathView(name), ResourceFileSystem::Raw);
    auto& texture       = group->uploadTexture(*state.whiteLocation, cg::ImageBuffer(std::move(image)));

    // Deferred / Arke (SingleBlockForwardPBR) reads emissiveness from mBedrockMERSTextureData channel G.
    std::array<uint8_t, 4> const mersPx{0, 254, 255, 0};
    mce::Image                   mers(1, 1, mce::ImageFormat::RGBA8Unorm, mce::ImageUsage::Data);
    mers.mAlphaUsage = mce::AlphaUsage::Data;
    mers.setRawImage(mce::Blob(mersPx.data(), mersPx.size()));
    state.mersLocation = std::make_unique<ResourceLocation>(Core::PathView(name + "_mer"), ResourceFileSystem::Raw);
    auto& mersTex      = group->uploadTexture(*state.mersLocation, cg::ImageBuffer(std::move(mers)));
    texture.mBedrockMERSTextureData = mersTex.mBedrockTextureData;

    state.whiteTexture.emplace(texture, *state.whiteLocation, cg::TextureSetLayerType::Color);
    state.whiteOwner = group;
    return true;
}

void drawColoredBatch(
    ScreenContext&                screen,
    mce::MaterialPtr const&       material,
    TextureVariant const&         whiteTex,
    mce::PrimitiveMode            mode,
    std::vector<glm::vec3> const& vertices,
    glm::vec4 const&              color,
    char const*                   label
) {
    if (vertices.empty()) return;
    static constexpr std::array<glm::vec2, 4> kQuadUvs{
        glm::vec2{0.0f, 0.0f},
        glm::vec2{1.0f, 0.0f},
        glm::vec2{1.0f, 1.0f},
        glm::vec2{0.0f, 1.0f},
    };
    Tessellator batch(screen.tessellator.mBufferResourceService);
    batch.begin({}, mode, static_cast<int>(vertices.size()), false);
    batch.color(color.r, color.g, color.b, color.a);
    glm::vec2 const lightUv = model::ammo::lightUV(15);
    for (size_t i = 0; i < vertices.size(); ++i) {
        auto const& v            = vertices[i];
        batch.mNextUV[0]         = kQuadUvs[i & 3];
        batch.mNextUV[1]         = lightUv;
        batch.mNextNormal        = glm::vec4{0.0f, 1.0f, 0.0f, 0.0f};
        batch.mNextPBRTextureIdx = 65535;
        batch.vertex(v.x, v.y, v.z);
    }
    static_assert(static_cast<unsigned>(SupplementaryFieldAutoGenerationMode::None) == 0);
    constexpr auto fields = static_cast<SupplementaryFieldAutoGenerationMode>(3);
    auto           mesh   = batch.end(Tessellator::UploadMode::Buffered, label, fields);
    if (mesh.isValid()) {
        mesh.renderMesh(
            screen,
            material,
            whiteTex,
            0,
            static_cast<uint>(vertices.size()),
            OffscreenCaptureDescription{},
            nullptr
        );
    }
}

class DebugHitHandler final : public ll::network::PacketHandlerBase<DebugHitHandler, net::BulletDebugHitPacket> {
public:
    void handlePacket(
        NetworkIdentifier const&,
        NetEventCallback&,
        ll::network::PacketSide          side,
        net::BulletDebugHitPacket const& packet
    ) const {
        if (side != ll::network::PacketSide::Client || !packet.message) return;
        std::lock_guard lock(state.mutex);
        if (!state.enabled || !state.lamiumPresent || !state.overlay.hitboxes) return;
        int64_t const t = nowMs();
        state.pool.add(
            model::hitboxdebug::HitMarker{
                packet.message->dimension,
                packet.message->pos,
                packet.message->entityHit,
                packet.message->headshot,
                t
            },
            t
        );
    }
};

class HeadshotConfigHandler final
: public ll::network::PacketHandlerBase<HeadshotConfigHandler, net::HeadshotConfigPacket> {
public:
    void handlePacket(
        NetworkIdentifier const&,
        NetEventCallback&,
        ll::network::PacketSide          side,
        net::HeadshotConfigPacket const& packet
    ) const {
        if (side != ll::network::PacketSide::Client) return;
        std::lock_guard lock(state.mutex);
        state.customHeadshotBoxes = model::hitboxdebug::parseHeadshotAabbEntries(packet.entries);
    }
};

} // namespace

void enable() {
    std::lock_guard lock(state.mutex);
    state.enabled         = true;
    state.lamiumChecked   = false;
    state.lamiumPresent   = false;
    state.lastPollMs      = 0;
    state.hasMtime        = false;
    state.overlay         = {};
    state.pool.clear();
    releaseWhiteTextureLocked();
    state.resourceKey = {};
}

void disable() {
    std::lock_guard lock(state.mutex);
    state.enabled = false;
    state.overlay = {};
    state.customHeadshotBoxes.clear();
    state.pool.clear();
    releaseWhiteTextureLocked();
    state.resourceKey = {};
}

void clear() {
    std::lock_guard lock(state.mutex);
    state.pool.clear();
    releaseWhiteTextureLocked();
    state.resourceKey = {};
}

void tick() {
    std::lock_guard lock(state.mutex);
    pollLamiumLocked(false);
    state.pool.prune(nowMs());
}

bool lamiumItemDetailsEnabled() {
    std::lock_guard lock(state.mutex);
    if (!state.enabled) return false;
    pollLamiumLocked(!state.lamiumChecked);
    return state.lamiumPresent && state.overlay.itemDetails;
}

void draw(LevelRendererPlayer&, BaseActorRenderContext& context) {
    auto const world  = shooter::worldToken();
    auto&      client = context.mClientInstance;
    if (!world || !context.mImpl || !shooter::ownsClient(&client)) return;

    auto* local = client.getLocalPlayer();
    if (!local) return;

    auto& screen   = context.mScreenContext;
    auto& stack    = screen.camera.worldMatrixStack.get();
    auto  textures = client.getTextureGroup();
    auto  buffers  = screen.tessellator.mBufferResourceService.lock();
    if (!textures || !buffers || stack.stack->empty()) return;

    model::RenderResourceKey const key{
        world,
        reinterpret_cast<uintptr_t>(&client),
        reinterpret_cast<uintptr_t>(textures.get()),
        reinterpret_cast<uintptr_t>(buffers.get()),
        0,
        0
    };

    bool                                       active        = false;
    bool                                       drawHeadshots = false;
    double                                     maxDist       = 64.0;
    std::optional<mce::TexturePtr>             whiteTexCopy;
    model::hitboxdebug::HeadshotBoxMap         customBoxes;
    std::vector<model::hitboxdebug::HitMarker> markersCopy;

    auto* moving = static_cast<MovingBlockActorRenderer*>(
        client.getBlockEntityRenderDispatcher().mRenderers.get()[BlockActorRendererId::MovingBlock].get()
    );
    auto* light = client.getLightTexture();
    if (!moving || !light) return;

    int64_t const t = nowMs();
    {
        std::lock_guard lock(state.mutex);
        if (!state.enabled) return;
        if (!state.lamiumChecked) {
            pollLamiumLocked(true);
        }
        bool const lamiumHitboxes = state.lamiumPresent && state.overlay.hitboxes;
        bool const cfgHitboxes    = config::clientConfig().headShotDebugHitbox;
        drawHeadshots             = state.lamiumPresent ? (lamiumHitboxes && cfgHitboxes) : cfgHitboxes;
        if (!lamiumHitboxes && !drawHeadshots) return;
        active  = true;
        maxDist = lamiumHitboxes ? state.overlay.hitboxDistance : 64.0;
        state.pool.prune(t);
        if (!ensureWhiteTextureLocked(client, key)) return;
        whiteTexCopy = state.whiteTexture;
        if (drawHeadshots) {
            customBoxes = state.customHeadshotBoxes;
        }
        if (lamiumHitboxes) {
            markersCopy.assign(state.pool.markers.begin(), state.pool.markers.end());
        }
    }
    if (!active || !whiteTexCopy) return;
    auto const&          material = moving->mBlockMaterials[static_cast<int>(BlockRenderLayer::RenderlayerBlend)].get();
    TextureVariant const whiteTex = *whiteTexCopy;

    int const        localDim      = local->getDimensionId();
    bool const       isFirstPerson = client.getOptions().getPlayerViewPerspective() == 0;
    Vec3 const       camRaw        = context.mImpl->mCameraPosition.get();
    glm::dvec3 const camPos{camRaw.x, camRaw.y, camRaw.z};
    float const      frameAlpha = context.mFrameAlpha;
    double const     maxDistSq  = maxDist * maxDist;

    // Pass 1: Gold headshot edge beams around living mobs and players.
    std::vector<glm::vec3> headshotBeams;
    if (drawHeadshots) {
        std::unordered_set<Actor*> seenActors;
        std::vector<Actor*>        candidates;

        auto& level      = local->getLevel();
        auto  runtimeVec = level.getRuntimeActorList();
        candidates.reserve(runtimeVec.size() + 8);
        for (Actor* actor : runtimeVec) {
            if (actor && seenActors.insert(actor).second) {
                candidates.push_back(actor);
            }
        }
        level.forEachPlayer([&](Player& p) {
            Actor* actor = &p;
            if (seenActors.insert(actor).second) {
                candidates.push_back(actor);
            }
            return true;
        });

        for (Actor* actor : candidates) {
            if (!actor || actor->mRemoved || actor->getDimensionId() != localDim) continue;
            if (isFirstPerson && actor == local) continue;
            if (!actor->isAlive() || actor->isDead() || actor->isSpectator()) continue;
            bool const isPlayer = actor->isPlayer();
            if (!isPlayer && !actor->hasCategory(ActorCategory::Mob)) continue;

            Vec3 const       rawPos    = actor->getPosition();
            Vec3 const       interpPos = actor->getInterpolatedPosition(frameAlpha);
            glm::dvec3 const interpDelta{
                double(interpPos.x) - double(rawPos.x),
                double(interpPos.y) - double(rawPos.y),
                double(interpPos.z) - double(rawPos.z)
            };
            glm::dvec3 const worldActorPos{interpPos.x, interpPos.y, interpPos.z};
            glm::dvec3 const camDelta = worldActorPos - camPos;
            if (glm::dot(camDelta, camDelta) > maxDistSq) continue;

            AABB const& aabb       = actor->getAABB();
            Vec3 const  eyeInterp  = actor->getAttachPos(SharedTypes::Legacy::ActorLocation::Eyes, frameAlpha);
            bool const  isSneaking = actor->isSneaking();
            bool const  isCrawling = isPlayer && (aabb.max.y - aabb.min.y) < 1.0f;
            glm::dvec3 const relMin = glm::dvec3{aabb.min.x, aabb.min.y, aabb.min.z} + interpDelta - camPos;
            glm::dvec3 const relMax = glm::dvec3{aabb.max.x, aabb.max.y, aabb.max.z} + interpDelta - camPos;
            // Actor::getEyePos() reflects pre-interpolation tick state during vertical motion; getAttachPos(Eyes, frameAlpha)
            // tracks the rendered frame directly.
            double const relEyeY = double(eyeInterp.y) - camPos.y;

            auto const box = model::hitboxdebug::resolveHeadshotBox(
                actor->getTypeName(),
                customBoxes,
                relMin,
                relMax,
                relEyeY,
                isPlayer,
                isCrawling,
                isSneaking
            );
            if (!box) continue;

            glm::vec3 const inflate{0.01f, 0.0f, 0.01f};
            float const     dist       = static_cast<float>(glm::length(camDelta));
            float const     beamRadius = std::clamp(0.003f + dist * 0.0004f, 0.003f, 0.014f);
            auto const      verts =
                model::hitboxdebug::boxEdgeBeamQuadVertices(box->min - inflate, box->max + inflate, beamRadius);
            headshotBeams.insert(headshotBeams.end(), verts.begin(), verts.end());
        }
    }

    // Pass 2: Magenta 0.08-block hit markers (translucent fill + crisp quad edge beams) with fade.
    struct FadingMarker {
        glm::vec3 center;
        float     fade;
        float     beamRadius;
    };
    std::vector<glm::vec3>    fullSolidQuads;
    std::vector<glm::vec3>    fullHitBeams;
    std::vector<FadingMarker> fadingMarkers;

    glm::vec3 const halfFill{model::hitboxdebug::HitMarkerHalfExtent};
    glm::vec3 const halfWire{model::hitboxdebug::HitMarkerWireHalfExtent};

    for (auto const& marker : markersCopy) {
        if (marker.dimension != localDim) continue;
        glm::dvec3 const relCenter = marker.pos - camPos;
        double const     distSq    = glm::dot(relCenter, relCenter);
        if (distSq > maxDistSq) continue;

        float const fade = model::hitboxdebug::alphaFactor(t - marker.createdMs);
        if (fade <= 0.0f) continue;

        float const     hitDist    = static_cast<float>(std::sqrt(distSq));
        float const     beamRadius = std::clamp(0.002f + hitDist * 0.00025f, 0.002f, 0.007f);
        glm::vec3 const center{float(relCenter.x), float(relCenter.y), float(relCenter.z)};
        if (fade >= 0.999f) {
            auto const quads = model::hitboxdebug::boxSolidQuadVertices(center - halfFill, center + halfFill);
            fullSolidQuads.insert(fullSolidQuads.end(), quads.begin(), quads.end());
            auto const wire =
                model::hitboxdebug::boxEdgeBeamQuadVertices(center - halfWire, center + halfWire, beamRadius);
            fullHitBeams.insert(fullHitBeams.end(), wire.begin(), wire.end());
        } else {
            fadingMarkers.push_back({center, fade, beamRadius});
        }
    }

    if (headshotBeams.empty() && fullSolidQuads.empty() && fullHitBeams.empty() && fadingMarkers.empty()) {
        return;
    }

    glm::mat4 const   topMatrix = stack.top()._m.get();
    MatrixScope const matrixScope(stack);
    matrixScope.ref.mat->_m = topMatrix;

    RestoreColor const restoreColor{screen.currentShaderColor, screen.currentShaderColor.color};

    screen.currentShaderColor.color = mce::Color{1.0f, 1.0f, 1.0f, 1.0f};
    screen.currentShaderColor.dirty = true;

    BrightnessPair full;
    full.sky->mValue   = 15;
    full.block->mValue = 15;
    ActorShaderManager::setupShaderParameters(
        screen,
        local->getDimensionBlockSource(),
        full,
        glm::vec4(1.0f),
        1.0f,
        true,
        *light,
        Vec2{1.0f, 1.0f},
        Vec4{0.0f, 0.0f, 0.0f, 0.0f}
    );
    model::hole::SingleBlockScope const flags(screen.isDrawingMovingBlock, screen.isAlphaMaskedTintEnabled);

    if (!fullSolidQuads.empty()) {
        drawColoredBatch(
            screen,
            material,
            whiteTex,
            mce::PrimitiveMode::QuadList,
            fullSolidQuads,
            model::hitboxdebug::HitCubeFillColor,
            "tacz hitbox debug solids"
        );
    }
    std::vector<glm::vec3> scratchQuads;
    scratchQuads.reserve(24);
    for (auto const& fm : fadingMarkers) {
        auto const quads = model::hitboxdebug::boxSolidQuadVertices(fm.center - halfFill, fm.center + halfFill);
        scratchQuads.assign(quads.begin(), quads.end());
        glm::vec4 const fadeFillColor{
            model::hitboxdebug::HitCubeFillColor.r,
            model::hitboxdebug::HitCubeFillColor.g,
            model::hitboxdebug::HitCubeFillColor.b,
            model::hitboxdebug::HitCubeFillColor.a * fm.fade
        };
        drawColoredBatch(
            screen,
            material,
            whiteTex,
            mce::PrimitiveMode::QuadList,
            scratchQuads,
            fadeFillColor,
            "tacz hitbox debug solids fading"
        );
    }

    if (!headshotBeams.empty()) {
        drawColoredBatch(
            screen,
            material,
            whiteTex,
            mce::PrimitiveMode::QuadList,
            headshotBeams,
            model::hitboxdebug::HeadshotWireColor,
            "tacz hitbox debug headshots"
        );
    }

    if (!fullHitBeams.empty()) {
        drawColoredBatch(
            screen,
            material,
            whiteTex,
            mce::PrimitiveMode::QuadList,
            fullHitBeams,
            model::hitboxdebug::HitCubeWireColor,
            "tacz hitbox debug hit lines"
        );
    }

    std::vector<glm::vec3> scratchBeams;
    scratchBeams.reserve(192);
    for (auto const& fm : fadingMarkers) {
        if (fm.fade < 0.2f) continue;
        auto const wire =
            model::hitboxdebug::boxEdgeBeamQuadVertices(fm.center - halfWire, fm.center + halfWire, fm.beamRadius);
        scratchBeams.assign(wire.begin(), wire.end());
        float const     s = 0.35f + 0.65f * fm.fade;
        glm::vec4 const fadeWireColor{
            model::hitboxdebug::HitCubeWireColor.r * s,
            model::hitboxdebug::HitCubeWireColor.g * s,
            model::hitboxdebug::HitCubeWireColor.b * s,
            1.0f
        };
        drawColoredBatch(
            screen,
            material,
            whiteTex,
            mce::PrimitiveMode::QuadList,
            scratchBeams,
            fadeWireColor,
            "tacz hitbox debug hit lines fading"
        );
    }
}

} // namespace tacz::client::hitboxdebug
