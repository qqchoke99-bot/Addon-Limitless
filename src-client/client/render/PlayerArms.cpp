#include "client/render/PlayerArms.h"
#include "client/render/SkinTextureSource.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <variant>

#include <Windows.h>
#include <stb_image.h>
#include <fmt/format.h>

#include "ll/api/io/Logger.h"
#include "mc/client/game/IClientInstance.h"
#include "mc/client/player/LocalPlayer.h"
#include "mc/client/gui/screens/ScreenContext.h"
#include "mc/client/renderer/ActorShaderManager.h"
#include "mc/client/renderer/BaseActorRenderContext.h"
#include "mc/client/renderer/game/ItemInHandRenderer.h"
#include "mc/client/renderer/SupplementaryFieldAutoGenerationMode.h"
#include "mc/client/renderer/Tessellator.h"
#include "mc/client/renderer/TextureGroup.h"
#include "mc/client/renderer/blockactor/BlockActorRenderDispatcher.h"
#include "mc/client/renderer/blockactor/MovingBlockActorRenderer.h"
#include "mc/client/renderer/ptexture/LightTexture.h"
#include "mc/deps/core/file/PathView.h"
#include "mc/deps/core/image/Image.h"
#include "mc/deps/core/math/Matrix.h"
#include "mc/deps/core/math/Vec2.h"
#include "mc/deps/core/math/Vec4.h"
#include "mc/deps/core/resource/ResourceFileSystem.h"
#include "mc/deps/core/resource/ResourceLocation.h"
#include "mc/deps/core_graphics/ImageBuffer.h"
#include "mc/deps/core_graphics/TextureSetLayerType.h"
#include "mc/deps/core_graphics/enums/PrimitiveMode.h"
#include "mc/deps/minecraft_renderer/renderer/BedrockTexture.h"
#include "mc/deps/minecraft_renderer/renderer/MaterialPtr.h"
#include "mc/deps/minecraft_renderer/renderer/Mesh.h"
#include "mc/deps/minecraft_renderer/renderer/TexturePtr.h"
#include "mc/deps/minecraft_renderer/resources/ClientTexture.h"
#include "mc/deps/minecraft_renderer/resources/ServerTexture.h"
#include "mc/deps/minecraft_renderer/resources/OffscreenCaptureDescription.h"
#include "mc/deps/renderer/Camera.h"
#include "mc/deps/renderer/MatrixStack.h"
#include "mc/world/level/block/BlockRenderLayer.h"
#include "mc/world/level/block/BrightnessPair.h"
#include "mc/world/level/block/actor/BlockActorRendererId.h"

#include "model/PlayerArms.h"
#include "model/HeldLighting.h"
#include "client/gameplay/ClientShooter.h"
#include "mod/TaczMod.h"

namespace tacz::client::render {
namespace {
using Clock = std::chrono::steady_clock;
using Texture = std::variant<std::monostate, mce::TexturePtr, mce::ClientTexture, mce::ServerTexture>;
ll::io::Logger& logger() { return TaczMod::getInstance().getSelf().getLogger(); }
double msSince(Clock::time_point start) { return std::chrono::duration<double, std::milli>(Clock::now() - start).count(); }

struct SkinPixels {
    std::vector<uint8_t> rgba;
    uint32_t width = 0, height = 0;
    bool slim = false, fallback = false;
    char const* reason = "classic";
};

// Read the installed game's own default texture; no Mojang image is redistributed and no
// working-directory/launcher-profile path is assumed. Only used to create/replace our cached
// fallback, never when revalidating an unchanged ready native skin.
bool readDefault(SkinPixels& out) {
    std::wstring exe(32768, L'\0');
    auto length = GetModuleFileNameW(nullptr, exe.data(), static_cast<DWORD>(exe.size()));
    if (!length || length >= exe.size()) return false;
    exe.resize(length);
    auto path = std::filesystem::path(exe).parent_path() / "data" / "skin_packs" / "vanilla"
        / (out.slim ? "alex.png" : "steve.png");
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) return false;
    auto size = file.tellg();
    if (size <= 0 || size > 4 * 1024 * 1024) return false;
    std::vector<unsigned char> png(static_cast<size_t>(size));
    file.seekg(0);
    if (!file.read(reinterpret_cast<char*>(png.data()), static_cast<std::streamsize>(png.size()))) return false;
    int w = 0, h = 0, channels = 0;
    auto* decoded = stbi_load_from_memory(png.data(), static_cast<int>(png.size()), &w, &h, &channels, 4);
    if (!decoded) return false;
    if ((w != 64 && w != 128) || h != w) { stbi_image_free(decoded); return false; }
    out.width = static_cast<uint32_t>(w);
    out.height = static_cast<uint32_t>(h);
    out.rgba.assign(decoded, decoded + size_t(w) * h * 4);
    stbi_image_free(decoded);
    out.fallback = true;
    return true;
}

struct ArmCache {
    std::array<std::optional<mce::Mesh>, 4> meshes; // left base/sleeve, right base/sleeve
    std::array<std::optional<mce::MaterialPtr>, 2> materials; // opaque base / blended sleeve
    Texture texture;
    std::unique_ptr<ResourceLocation> location;
    std::weak_ptr<mce::TextureGroup> owner;
    bool textureReady = false;
    std::optional<int> dimension;
    std::optional<bool> meshSlim;
    glm::uvec2 meshTextureSize{0, 0};
    uint64_t hash = 0;
    model::SkinPixelUploadState upload;
    std::array<model::SkinPixelUploadKey, 2> attemptedUpload;
    std::array<Clock::time_point, 2> nextUpload;
    bool slim = false, fallback = false, defaultSlim = false;
    uint32_t width = 0;
    bool missingLogged = false;
    bool materialLogged = false;
    size_t frames = 0, builds = 0, draws = 0;
    double totalMs = 0, probeMs = 0, buildMs = 0, drawMs = 0, maxMs = 0;
};
// Same deliberate process-exit leak as GunRenderer; release is explicit BEFORE teardown.
auto& cache = *new std::unique_ptr<ArmCache>;
uint64_t skinSerial = 0;

void dropTexture(ArmCache& a) {
    a.texture = {};
    a.textureReady = false;
    if (a.location) {
        bool unloaded = false;
        if (auto owner = a.owner.lock()) { owner->unloadTexture(*a.location, false); unloaded = true; }
        a.location.reset();
        if (a.upload.release()) recordSkinPixelTextureEvent(false, unloaded);
    }
    a.owner.reset();
}

void ensureArmMeshes(ScreenContext& screen, ArmCache& a, glm::uvec2 textureSize) {
    bool valid = std::all_of(a.meshes.begin(), a.meshes.end(), [](auto const& mesh) { return mesh && mesh->isValid(); });
    if (a.meshSlim == a.slim && a.meshTextureSize == textureSize && valid) return;
    auto start = Clock::now();
    for (int side = 0; side < 2; ++side) for (int layer = 0; layer < 2; ++layer) {
        auto vertices = model::playerArmVertices(side == 0 ? model::Arm::Left : model::Arm::Right,
            a.slim, layer != 0, textureSize);
        Tessellator batch(screen.tessellator.mBufferResourceService);
        batch.begin({}, mce::PrimitiveMode::QuadList, 24, false);
        batch.color(1, 1, 1, 1);
        for (auto const& vertex : vertices) {
            batch.mNextUV[0] = vertex.uv;
            batch.mNextUV[1] = glm::vec2{1, 1};
            batch.mNextNormal = glm::vec4(vertex.normal, 0);
            batch.vertex(vertex.pos.x, vertex.pos.y, vertex.pos.z);
        }
        a.meshes[side * 2 + layer].emplace(batch.end(Tessellator::UploadMode::Buffered,
            "tacz player arm", SupplementaryFieldAutoGenerationMode{}));
        ++a.builds;
    }
    a.meshSlim = a.slim;
    a.meshTextureSize = textureSize;
    a.buildMs += msSince(start);
}

// The same upload path serves copied user pixels and the vanilla fallback. Hash
// and identity are checked before any vector copy, image construction or upload.
bool preparePixels(ScreenContext& screen, IClientInstance& client, std::span<uint8_t const> rgba,
    model::SkinPixelUploadKey key) {
    auto& a = *cache;
    a.slim = key.slim;
    if (!a.upload.needsUpload(key)) {
        ensureArmMeshes(screen, a, {key.width, key.height});
        return true;
    }
    auto now = Clock::now();
    auto slot = key.fallback ? 1 : 0;
    if (a.attemptedUpload[slot] == key && now < a.nextUpload[slot]) return false;
    a.attemptedUpload[slot] = key; a.nextUpload[slot] = now + std::chrono::milliseconds(500);
    auto group = client.getTextureGroup();
    if (!group) { setSkinPixelUploadReason("texture-group-pending"); return false; }
    auto start = Clock::now();
    auto location = std::make_unique<ResourceLocation>(Core::PathView(fmt::format(
        "tacz/runtime/{}/{}/arms/{}", key.world, key.resource, ++skinSerial)), ResourceFileSystem::Raw);
    std::vector<uint8_t> uploadPixels(rgba.begin(), rgba.end());
    model::makeArmSkinBaseOpaque(uploadPixels, key.width, key.height);
    mce::Image image(key.width, key.height, mce::ImageFormat::RGBA8Unorm, mce::ImageUsage::SRGB);
    image.mAlphaUsage = mce::AlphaUsage::Transparent;
    image.setRawImage(mce::Blob(uploadPixels.data(), uploadPixels.size()));
    // If upload/TexturePtr construction throws, unload the reserved location and
    // balance its ownership counters; no partially published cache entry escapes.
    struct PendingUpload {
        mce::TextureGroup& group;
        ResourceLocation const& location;
        bool committed = false;
        ~PendingUpload() {
            if (!committed) { group.unloadTexture(location, false); recordSkinPixelTextureEvent(false); }
        }
    } pending{*group, *location};
    recordSkinPixelTextureEvent(true);
    auto& texture = group->uploadTexture(*location, cg::ImageBuffer(std::move(image)));
    Texture replacement = mce::TexturePtr(texture, *location, cg::TextureSetLayerType::Color);
    if (skinTextureRevision() != key.revision || shooter::worldToken() != key.world) {
        setSkinPixelUploadReason("pixels-invalidated-during-upload"); return false;
    }
    dropTexture(a);
    a.texture = std::move(replacement);
    a.location = std::move(location);
    a.owner = group;
    a.hash = key.hash; a.width = key.width; a.slim = key.slim;
    a.defaultSlim = key.slim; a.fallback = key.fallback;
    a.upload.publish(key);
    a.textureReady = true; a.missingLogged = false;
    pending.committed = true;
    a.buildMs += msSince(start);
    setSkinPixelUploadReason(key.fallback ? "default-uploaded" : "pixels-uploaded");
    ensureArmMeshes(screen, a, {key.width, key.height});
    return true;
}

void prepareDefault(ScreenContext& screen, IClientInstance& client, bool slim,
    uint64_t world, uint64_t resourceSerial) {
    auto& a = *cache;
    a.slim = slim;
    if (a.textureReady && a.location && a.fallback && a.defaultSlim == slim) {
        ensureArmMeshes(screen, a, {a.width, a.width}); return;
    }
    auto now = Clock::now();
    if (now < a.nextUpload[1] && a.attemptedUpload[1].slim == slim
        && a.attemptedUpload[1].revision == skinTextureRevision()) return;
    SkinPixels skin; skin.slim = slim;
    if (!readDefault(skin)) {
        a.attemptedUpload[1] = {world, skinTextureRevision(), resourceSerial, 0, 0, 0, 0, 0, slim, true};
        a.nextUpload[1] = now + std::chrono::milliseconds(500);
        if (!a.missingLogged) logger().warn("[arm-gpu] default pixel read unavailable");
        a.missingLogged = true; setSkinPixelUploadReason("default-pixels-unavailable"); return;
    }
    model::SkinPixelUploadKey key{world, skinTextureRevision(), resourceSerial, model::skinPixelHash(skin.rgba),
        0, 0, skin.width, skin.height, slim, true};
    preparePixels(screen, client, skin.rgba, key);
}

void pop(MatrixStack::MatrixStackRef& ref) {
    ref.stack->_isDirty = true;
    if (ref.stack->sortOrigin->has_value() && ref.stack->stack->size() - 1 <= ref.stack->sortOrigin->value())
        ref.stack->sortOrigin->reset();
    ref.stack->stack->pop_back();
    ref.mat = nullptr;
    ref.stack = nullptr;
}
} // namespace

void releasePlayerArms(char const* reason) {
    clearSkinTextureSource();
    discardRenderSkinPixels();
    if (!cache) return;
    for (auto& mesh : cache->meshes) mesh.reset();
    dropTexture(*cache);
    logger().info("[arm-gpu] release reason={} uploads={} releases={} live={}", reason,
        cache->upload.uploads, cache->upload.releases, cache->upload.ready ? 1 : 0);
    cache.reset();
}

size_t drawPlayerArms(ScreenContext& screen, IClientInstance& client, LocalPlayer& player,
    ItemInHandRenderer& renderer, BaseActorRenderContext& context,
    model::GeoModel const& geo, ArmPaths const& paths, model::BoneFrame const& frame,
    uint64_t world, uint64_t resourceSerial, int lighting) {
    if (!world || world != shooter::worldToken() || !shooter::ownsClient(&client)
        || client.getLocalPlayer() != &player) return 0;
    if (paths[0].empty() && paths[1].empty()) return 0;
    auto start = Clock::now();
    if (!cache) cache = std::make_unique<ArmCache>();
    auto dimension = static_cast<int>(player.getDimensionId());
    if (cache->dimension && *cache->dimension != dimension) {
        releasePlayerArms("dimension change");
        cache = std::make_unique<ArmCache>();
    }
    cache->dimension = dimension;
    auto probeStart = Clock::now();
    RenderSkinTexture const* selectedSource;
    {
        auto evaluationStart = Clock::now();
        struct EvaluationTimer {
            Clock::time_point start;
            ~EvaluationTimer() { recordSkinEvaluationCallSite(msSince(start)); }
        } timer{evaluationStart};
        selectedSource = &findRenderSkinTexture(client, player);
    }
    auto const& source = *selectedSource;
    auto& a = *cache;
    model::SkinPixelUploadKey key{world, source.revision, resourceSerial, source.pixelHash,
        source.pixelOwner.object, source.pixelOwner.control, source.width, source.height, source.slim, false};
    // A stale upload is dropped before fallback or replacement, including same
    // pixel bytes under a new lifecycle ticket. Never render a previous user.
    if (a.textureReady && ((!a.fallback && (!source.pixelCopyOk || a.upload.needsUpload(key)))
        || (a.fallback && a.defaultSlim != source.slim)
        || a.upload.key.revision != skinTextureRevision())) dropTexture(a);
    bool uploaded = false;
    if (source.pixelCopyOk && source.revision == skinTextureRevision()) {
        try { uploaded = preparePixels(screen, client, source.rgba, key); }
        catch (std::exception const& error) {
            setSkinPixelUploadReason("pixels-upload-failed");
            logger().warn("[arm-gpu] pixel upload failed; retry in 500ms: {}", error.what());
        }
    }
    if (!uploaded) prepareDefault(screen, client, source.slim, world, resourceSerial);
    {
        auto diagnosticStart = Clock::now();
        diagnoseArmSkin(source, world);
        recordSkinEvaluationCallSite(msSince(diagnosticStart));
    }
    auto const& selectedTexture = a.texture;
    if (a.frames < 120) a.probeMs += msSince(probeStart);
    if (!a.textureReady || a.upload.key.revision != skinTextureRevision()) {
        if (a.textureReady) dropTexture(a);
        return 0;
    }
    auto* light = client.getLightTexture();
    if (!light) return 0;
    for (int layer=0;layer<2;++layer) if (!a.materials[layer]) {
        bool const useBlend = (lighting == 1) ? false : (layer != 0);
        auto* selected=model::heldMaterial(renderer,lighting,useBlend,[&](bool blend) -> mce::MaterialPtr const* {
            auto& dispatch=client.getBlockEntityRenderDispatcher();
            auto* moving=static_cast<MovingBlockActorRenderer*>(dispatch.mRenderers.get()[BlockActorRendererId::MovingBlock].get());
            if (!moving) return nullptr;
            auto renderLayer=blend ? BlockRenderLayer::RenderlayerBlend : BlockRenderLayer::RenderlayerAlphatest;
            return &moving->mBlockMaterials[static_cast<int>(renderLayer)].get();
        });
        if (!selected) return 0;
        a.materials[layer].emplace(*selected);
    }
    if (!a.materialLogged) {
        logger().info("[arm-gpu] materials baseValid={} sleeveValid={} (alphatest base / blended sleeve)",
            static_cast<bool>(a.materials[0]->mRenderMaterialInfoPtr),
            static_cast<bool>(a.materials[1]->mRenderMaterialInfoPtr));
        a.materialLogged = true;
    }
    // Muzzle effects deliberately set fullbright constants before this draw.
    // Re-sample the player, even when the skin/pose meshes were cached.
    model::setupHeldLighting(renderer,screen,context,player);
    auto drawStart = Clock::now();
    size_t drawCalls=0;
    for (int side = 0; side < 2; ++side) {
        auto transform = model::playerArmTransformFromFrame(geo, paths[side], frame);
        if (!transform) continue;
        auto worldMatrix = screen.camera.worldMatrixStack->push(false);
        worldMatrix.stack->_isDirty = true;
        worldMatrix.mat->_m = worldMatrix.mat->_m.get() * *transform;
        try {
            for (int layer = 0; layer < 2; ++layer) {
                auto const& mat = a.materials[layer];
                auto const& mesh = a.meshes[side * 2 + layer];
                if (!mat || !mat->mRenderMaterialInfoPtr || !mesh || !mesh->isValid()) continue;
                mesh->renderMesh(screen, *mat, selectedTexture, 0, 24, OffscreenCaptureDescription{}, nullptr);
                ++a.draws;
                ++drawCalls;
            }
        } catch (...) { pop(worldMatrix); throw; } // stack ownership, not exception suppression
        pop(worldMatrix);
    }
    if (a.frames < 120) {
        a.drawMs += msSince(drawStart);
        double elapsed = msSince(start);
        a.totalMs += elapsed;
        a.maxMs = std::max(a.maxMs, elapsed);
        if (++a.frames == 120) logger().info(
            "[arm-perf] rtx={} 120 frames: CPU totalMean={:.3f} max={:.3f} probeMean={:.3f} buildUploadTotal={:.3f} matrixDrawMean={:.3f} ms builds={} draws={} gpu-not-timed",
            lighting==1, a.totalMs / 120, a.maxMs, a.probeMs / 120, a.buildMs, a.drawMs / 120, a.builds, a.draws);
    }
    return drawCalls;
}

} // namespace tacz::client::render
