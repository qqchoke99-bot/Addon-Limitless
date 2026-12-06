#include "client/render/WorkbenchRenderer.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <variant>
#include <vector>

#include <fmt/format.h>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <stb_image.h>

#include "ll/api/io/Logger.h"

#include "mc/client/game/IClientInstance.h"
#include "mc/client/gui/screens/ScreenContext.h"
#include "mc/client/player/LocalPlayer.h"
#include "mc/client/renderer/ActorShaderManager.h"
#include "mc/client/renderer/BaseActorRenderContext.h"
#include "mc/client/renderer/RenderMaterialGroup.h"
#include "mc/client/renderer/SupplementaryFieldAutoGenerationMode.h"
#include "mc/client/renderer/Tessellator.h"
#include "mc/client/renderer/TextureGroup.h"
#include "mc/client/renderer/blockactor/BlockActorRenderDispatcher.h"
#include "mc/client/renderer/blockactor/MovingBlockActorRenderer.h"
#include "mc/client/renderer/game/BlockDestructInfo.h"
#include "mc/client/renderer/game/ItemInHandRenderer.h"
#include "mc/client/renderer/game/LevelRenderer.h"
#include "mc/client/renderer/game/LevelRendererPlayer.h"
#include "mc/client/renderer/helpers/shaderpacking/BlockLightingFlags.h"
#include "mc/client/renderer/ptexture/LightTexture.h"
#include "mc/client/renderer/screen/MinecraftUIRenderContext.h"
#include "mc/common/Globals.h"
#include "mc/deps/core/container/Blob.h"
#include "mc/deps/core/file/PathView.h"
#include "mc/deps/core/image/Image.h"
#include "mc/deps/core/image/ImageFormat.h"
#include "mc/deps/core/image/ImageUsage.h"
#include "mc/deps/core/math/AlphaUsage.h"
#include "mc/deps/core/math/Color.h"
#include "mc/deps/core/math/Matrix.h"
#include "mc/deps/core/math/Vec2.h"
#include "mc/deps/core/math/Vec4.h"
#include "mc/deps/core/renderer/RenderMaterialInfo.h"
#include "mc/deps/core/resource/ResourceFileSystem.h"
#include "mc/deps/core/resource/ResourceLocation.h"
#include "mc/deps/core/string/HashedString.h"
#include "mc/deps/core_graphics/ImageBuffer.h"
#include "mc/deps/core_graphics/TextureSetLayerType.h"
#include "mc/deps/core_graphics/enums/PrimitiveMode.h"
#include "mc/deps/minecraft_renderer/framebuilder/FrameBuilder.h"
#include "mc/deps/minecraft_renderer/renderer/BedrockTexture.h"
#include "mc/deps/minecraft_renderer/renderer/BedrockTextureData.h"
#include "mc/deps/minecraft_renderer/renderer/IsMissingTexture.h"
#include "mc/deps/minecraft_renderer/renderer/MaterialPtr.h"
#include "mc/deps/minecraft_renderer/renderer/Mesh.h"
#include "mc/deps/minecraft_renderer/renderer/TextureContainer.h"
#include "mc/deps/minecraft_renderer/renderer/TexturePtr.h"
#include "mc/deps/minecraft_renderer/resources/ClientTexture.h"
#include "mc/deps/minecraft_renderer/resources/OffscreenCaptureDescription.h"
#include "mc/deps/minecraft_renderer/resources/ServerTexture.h"
#include "mc/deps/nbt/CompoundTag.h"
#include "mc/deps/nbt/CompoundTagVariant.h"
#include "mc/deps/renderer/Camera.h"
#include "mc/deps/renderer/MatrixStack.h"
#include "mc/deps/renderer/ShaderColor.h"
#include "mc/world/gamemode/GameMode.h"
#include "mc/world/item/ItemStackBase.h"
#include "mc/world/level/BlockPos.h"
#include "mc/world/level/BlockSource.h"
#include "mc/world/level/Tick.h"
#include "mc/world/level/block/Block.h"
#include "mc/world/level/block/BlockRenderLayer.h"
#include "mc/world/level/block/BrightnessPair.h"
#include "mc/world/level/block/actor/BlockActor.h"
#include "mc/world/level/block/actor/BlockActorRendererId.h"
#include "mc/world/level/block/actor/VanillaBlockActor.h"

#include "block/WorkbenchBlock.h"
#include "client/gameplay/ClientShooter.h"
#include "client/render/SkinnedPbrDraw.h"
#include "debug/RenderDebug.h"
#include "gun/WorkbenchCraft.h"
#include "mod/TaczMod.h"
#include "model/GeoModel.h"
#include "model/GunAlpha.h"
#include "model/HeldLighting.h"
#include "model/LabPbrConverter.h"
#include "model/PackedUV.h"
#include "model/RenderResourceKey.h"
#include "model/ThirdPersonTransform.h"
#include "model/WorkbenchRender.h"
#include "pack/GunDisplay.h"
#include "pack/GunPackLoader.h"
#include "pack/GunPackParser.h"
#include "pack/ResourceId.h"

namespace tacz::client::workbenchrender {
namespace {

using TextureVariant = std::variant<std::monostate, mce::TexturePtr, mce::ClientTexture, mce::ServerTexture>;

static_assert(std::is_same_v<
              decltype(static_cast<void (mce::Mesh::*)(
                           mce::MeshContext&,
                           mce::MaterialPtr const&,
                           TextureVariant const&,
                           uint,
                           uint,
                           OffscreenCaptureDescription const&,
                           mce::IndexBufferContainer const*
                       ) const>(&mce::Mesh::renderMesh)),
              void (mce::Mesh::*)(
                  mce::MeshContext&,
                  mce::MaterialPtr const&,
                  TextureVariant const&,
                  uint,
                  uint,
                  OffscreenCaptureDescription const&,
                  mce::IndexBufferContainer const*
              ) const>);
static_assert(std::is_same_v<
              decltype(static_cast<void (ActorShaderManager::*)(
                           ScreenContext&,
                           BaseActorRenderContext&,
                           Actor&,
                           float
                       ) const>(&ActorShaderManager::setupShaderParameters)),
              void (ActorShaderManager::*)(ScreenContext&, BaseActorRenderContext&, Actor&, float) const>);
static_assert(std::is_same_v<
              decltype(static_cast<void (*)(
                           ScreenContext&,
                           BlockSource&,
                           BrightnessPair const&,
                           glm::vec4 const&,
                           float,
                           bool,
                           LightTexture&,
                           Vec2 const&,
                           Vec4 const&
                       )>(&ActorShaderManager::setupShaderParameters)),
              void (*)(
                  ScreenContext&,
                  BlockSource&,
                  BrightnessPair const&,
                  glm::vec4 const&,
                  float,
                  bool,
                  LightTexture&,
                  Vec2 const&,
                  Vec4 const&
              )>);
static_assert(std::is_same_v<
              decltype(&MinecraftUIRenderContext::drawImage),
              void (MinecraftUIRenderContext::*)(
                  mce::ClientTexture const&,
                  glm::vec2 const&,
                  glm::vec2 const&,
                  glm::vec2 const&,
                  glm::vec2 const&,
                  bool
              )>);
static_assert(std::is_same_v<
              decltype(&MinecraftUIRenderContext::flushImages),
              void (MinecraftUIRenderContext::*)(mce::Color const&, float, HashedString const&)>);

struct WorkbenchVisual {
    bool                                        failed = false;
    pack::BlockDisplay                          display;
    std::vector<model::Vertex>                  cpuVertices;
    model::workbench::IconBitmap                cpuIcon;
    std::optional<mce::Mesh>                    mesh;
    uint                                        vertexCount = 0;
    std::optional<mce::Mesh>                    crackMesh;
    uint                                        crackVertexCount = 0;
    std::weak_ptr<mce::TextureGroup>            textureOwner;
    std::unique_ptr<ResourceLocation>           textureLocation;
    std::unique_ptr<ResourceLocation>           cutoutLocation;
    std::unique_ptr<ResourceLocation>           guiLocation;
    std::vector<std::unique_ptr<ResourceLocation>> pbrLocations;
    std::shared_ptr<BedrockTextureData>            normalData;
    std::shared_ptr<BedrockTextureData>            mersData;
    std::unique_ptr<pbr::SkinnedMeshBox>           pbrMesh;
    bool                                           pbrAttempted = false;
    TextureVariant                                 texture;
    TextureVariant                              cutoutTexture;
    std::optional<mce::TexturePtr>              guiTexture;
};

std::mutex                                  cacheMutex;
std::optional<model::RenderResourceKey>     resourceKey;
uint64_t                                    boundPackGeneration = 0;
int                                         boundSampler        = 0;
uint64_t                                    resourceSerial      = 0;
uint64_t                                    textureSerial       = 0;
std::map<pack::ResourceId, WorkbenchVisual> cache;
std::optional<mce::MaterialPtr>             cachedWorldMaterial;
std::optional<mce::MaterialPtr>             cachedRtxCrackMaterial;

struct CrackFrameKey {
    uint64_t world     = 0;
    uint64_t tick      = 0;
    uint32_t alphaBits = 0;
    uint32_t frameBits = 0;
    bool     operator==(CrackFrameKey const&) const = default;
};

CrackFrameKey                        lastCrackFrameKey;
std::set<std::tuple<int, int, int, int>> drawnCrackRootsThisFrame;

struct RestoreShaderColor {
    ShaderColor& shader;
    mce::Color   previous;
    ~RestoreShaderColor() {
        shader.color = previous;
        shader.dirty = true;
    }
};

ll::io::Logger& logger() { return TaczMod::getInstance().getSelf().getLogger(); }

void popMatrix(MatrixStack::MatrixStackRef& ref) {
    ref.stack->_isDirty = true;
    if (ref.stack->sortOrigin->has_value() && (ref.stack->stack->size() - 1) <= ref.stack->sortOrigin->value()) {
        ref.stack->sortOrigin->reset();
    }
    ref.stack->stack->pop_back();
    ref.mat   = nullptr;
    ref.stack = nullptr;
}

void releaseVisual(WorkbenchVisual& v) {
    v.mesh.reset();
    v.vertexCount = 0;
    v.pbrMesh.reset();
    v.pbrAttempted = false;
    v.normalData.reset();
    v.mersData.reset();
    v.crackMesh.reset();
    v.crackVertexCount = 0;
    v.texture     = {};
    v.cutoutTexture = {};
    v.guiTexture.reset();
    if (auto owner = v.textureOwner.lock()) {
        if (v.textureLocation) owner->unloadTexture(*v.textureLocation, false);
        if (v.cutoutLocation) owner->unloadTexture(*v.cutoutLocation, false);
        if (v.guiLocation) owner->unloadTexture(*v.guiLocation, false);
        for (auto const& loc : v.pbrLocations) {
            if (loc) owner->unloadTexture(*loc, false);
        }
    }
    v.textureOwner.reset();
    v.textureLocation.reset();
    v.cutoutLocation.reset();
    v.guiLocation.reset();
    v.pbrLocations.clear();
}

void releaseAllLocked(char const* reason) {
    for (auto& [id, v] : cache) {
        releaseVisual(v);
        logger().info("[wb-render] release {} world={} reason={}", id.toString(), resourceKey ? resourceKey->world : 0, reason);
    }
    cache.clear();
    cachedWorldMaterial.reset();
    cachedRtxCrackMaterial.reset();
    drawnCrackRootsThisFrame.clear();
    lastCrackFrameKey = {};
    resourceKey.reset();
}

model::RenderResourceKey makeKey(IClientInstance& client, uint64_t world, void const* textures, void const* buffers) {
    auto* frameBuilder = renderDragonFrameBuilder();
    int const lighting = frameBuilder && frameBuilder->isRayTracingEnabled()
                           ? 1
                           : (frameBuilder && frameBuilder->isDeferredEnabled() ? 2 : 0);
    return {
        world,
        reinterpret_cast<uintptr_t>(&client),
        reinterpret_cast<uintptr_t>(textures),
        reinterpret_cast<uintptr_t>(buffers),
        reinterpret_cast<uintptr_t>(frameBuilder),
        lighting,
    };
}

bool ensureScopeLocked(model::RenderResourceKey const& key, pack::GunPackRegistry const& packs) {
    if (!key.ready()) {
        releaseAllLocked("resource scope unready");
        return false;
    }
    int const      sampler        = debug::gunSampler.load(std::memory_order_relaxed);
    uint64_t const packGeneration = packs.generation();
    if (resourceKey && *resourceKey == key && boundSampler == sampler && boundPackGeneration == packGeneration) {
        return true;
    }
    releaseAllLocked("world/pipeline/pack change");
    resourceKey         = key;
    boundSampler        = sampler;
    boundPackGeneration = packGeneration;
    ++resourceSerial;
    return true;
}

BedrockTexture& uploadImage(mce::TextureGroup& group, ResourceLocation const& location, mce::Image&& image) {
    cg::ImageBuffer buffer(std::move(image));
    if (boundSampler == 0) return group.uploadTexture(location, std::move(buffer));
    mce::TextureContainer container(std::move(buffer), static_cast<mce::AllowDroppingMips>(0));
    container.mDescription->mMipCount = 1;
    return group.uploadTexture(location, std::move(container), "tacz single-mip workbench");
}

using PbrConverter = std::vector<uint8_t> (*)(std::span<uint8_t const>, int, int);

std::shared_ptr<BedrockTextureData> uploadPbrCompanion(
    mce::TextureGroup&           group,
    pack::GunPackRegistry const& packs,
    WorkbenchVisual&             visual,
    pack::ResourceId const&      sourceId,
    std::string const&           runtimeName,
    std::string_view             labSuffix,
    std::string_view             bedrockSuffix,
    PbrConverter                 convert
) {
    try {
        auto png = packs.readFile(model::pbrCompanionAssetPath(sourceId, labSuffix), pack::ResourceLookup::Direct);
        if (!png || png->empty() || png->size() > static_cast<size_t>(std::numeric_limits<int>::max())) return {};
        int width = 0, height = 0;
        std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> decoded(
            stbi_load_from_memory(
                reinterpret_cast<stbi_uc const*>(png->data()),
                static_cast<int>(png->size()),
                &width,
                &height,
                nullptr,
                4
            ),
            stbi_image_free
        );
        if (!decoded) return {};
        std::span<uint8_t const> rgba(decoded.get(), static_cast<size_t>(width) * static_cast<size_t>(height) * 4);
        auto converted = convert(rgba, width, height);
        if (converted.empty()) return {};

        mce::Image image(
            static_cast<uint32>(width),
            static_cast<uint32>(height),
            mce::ImageFormat::RGBA8Unorm,
            mce::ImageUsage::Data
        );
        image.mAlphaUsage = mce::AlphaUsage::Data;
        image.setRawImage(mce::Blob(converted.data(), converted.size()));
        auto locName = runtimeName;
        locName.append(bedrockSuffix);
        visual.pbrLocations.push_back(
            std::make_unique<ResourceLocation>(Core::PathView(locName), ResourceFileSystem::Raw)
        );
        return uploadImage(group, *visual.pbrLocations.back(), std::move(image)).mBedrockTextureData;
    } catch (std::exception const& e) {
        logger().warn("[wb-render] PBR companion id={} suffix={} failed: {}", sourceId.toString(), labSuffix, e.what());
    }
    return {};
}

std::optional<pack::ResourceId> resolveWorkbenchBlockId(ItemStackBase const& item) {
    if (item.isNull()) return std::nullopt;
    auto const& typeName = item.getTypeName();
    if (!gun::workbench::isWorkbenchBlockName(typeName)) return std::nullopt;
    if (item.mUserData && item.mUserData->contains("BlockId", Tag::String)) {
        if (auto id = pack::ResourceId::parse(static_cast<std::string const&>((*item.mUserData)["BlockId"]))) {
            return id;
        }
    }
    return gun::workbench::defaultPackBlockIdForBlockName(typeName);
}

pack::ResourceId resolveWorldWorkbenchBlockId(
    BlockActor const&            actor,
    Block const&                 block,
    pack::GunPackRegistry const& packs
) {
    auto const fallback = gun::workbench::defaultPackBlockIdForBlockName(block.getTypeName());
    if (auto parsed = block::workbench::readPackIdFromWorkbenchActor(actor)) {
        if (packs.block(*parsed)) return *parsed;
    }
    if (auto pending = block::workbench::lookupPendingWorkbenchActorPackId(actor.getPosition(), block.getTypeName())) {
        if (packs.block(*pending)) return *pending;
    }
    return fallback;
}

WorkbenchVisual* ensureVisualLocked(
    IClientInstance&             client,
    ScreenContext&               screen,
    mce::TextureGroup&           group,
    pack::GunPackRegistry const& packs,
    pack::ResourceId const&      blockId,
    bool                         needGpuMesh
) {
    auto& visual = cache[blockId];
    if (visual.failed) return nullptr;

    if (visual.cpuVertices.empty()) {
        try {
            pack::ResourceId displayId = blockId;
            if (auto const* blockEntry = packs.block(blockId); blockEntry && blockEntry->index.display) {
                displayId = *blockEntry->index.display;
            }
            auto const* display = packs.blockDisplay(displayId);
            if (!display) display = packs.blockDisplay(pack::ResourceId{"tacz", "gun_smith_table"});
            if (!display) {
                visual.failed = true;
                logger().warn("[wb-render] missing block display for {}", blockId.toString());
                return nullptr;
            }
            visual.display = *display;

            auto geoBytes = packs.readFile(
                pack::assetPath(display->model, "geo_models", ".json"),
                pack::ResourceLookup::Direct
            );
            if (!geoBytes) {
                visual.failed = true;
                logger().warn("[wb-render] missing geo model {}", display->model.toString());
                return nullptr;
            }
            auto geo = model::parseGeoModel(pack::parseJsonText(*geoBytes));
            visual.cpuVertices = model::bake(geo, [](auto const&, auto const*) { return model::Visit::Draw; });
            if (visual.cpuVertices.empty()) {
                visual.failed = true;
                logger().warn("[wb-render] empty geo model {}", display->model.toString());
                return nullptr;
            }

            auto pngBytes = packs.readFile(
                pack::assetPath(display->texture, "textures", ".png"),
                pack::ResourceLookup::Direct
            );
            if (!pngBytes || pngBytes->size() > static_cast<size_t>(std::numeric_limits<int>::max())) {
                visual.failed = true;
                logger().warn("[wb-render] missing texture {}", display->texture.toString());
                return nullptr;
            }
            int w = 0, h = 0, ch = 0;
            std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> pixels(
                stbi_load_from_memory(
                    reinterpret_cast<stbi_uc const*>(pngBytes->data()),
                    static_cast<int>(pngBytes->size()),
                    &w,
                    &h,
                    &ch,
                    4
                ),
                stbi_image_free
            );
            if (!pixels || w <= 0 || h <= 0) {
                visual.failed = true;
                logger().warn("[wb-render] invalid PNG {}: {}", display->texture.toString(), stbi_failure_reason());
                return nullptr;
            }

            std::span<uint8_t const> rgba(pixels.get(), static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
            auto const guiTr = model::workbench::resolveDisplayTransform(*display, "gui");
            visual.cpuIcon   = model::workbench::rasterizeGuiIcon(visual.cpuVertices, guiTr, rgba, w, h, 128);

            mce::Image image(
                static_cast<uint32>(w),
                static_cast<uint32>(h),
                mce::ImageFormat::RGBA8Unorm,
                mce::ImageUsage::SRGB
            );
            image.mAlphaUsage = mce::AlphaUsage::Transparent;
            image.setRawImage(mce::Blob(pixels.get(), rgba.size()));

            auto ownerWeak      = client.getTextureGroup();
            visual.textureOwner = ownerWeak;
            auto runtimeName = fmt::format(
                "tacz/workbench/{}/{}/{}/{}",
                resourceKey->world,
                resourceSerial,
                ++textureSerial,
                blockId.toString()
            );
            visual.textureLocation = std::make_unique<ResourceLocation>(
                Core::PathView(runtimeName),
                ResourceFileSystem::Raw
            );
            auto& colorTex = uploadImage(group, *visual.textureLocation, std::move(image));

            BedrockTexture* masked = nullptr;
            if (model::groupAlpha(visual.cpuVertices, rgba, w, h) == model::AlphaClass::Fractional) {
                std::vector<uint8_t> mask(rgba.begin(), rgba.end());
                model::javaCutoutMask(mask);
                mce::Image cutout(
                    static_cast<uint32>(w),
                    static_cast<uint32>(h),
                    mce::ImageFormat::RGBA8Unorm,
                    mce::ImageUsage::SRGB
                );
                cutout.mAlphaUsage = mce::AlphaUsage::Transparent;
                cutout.setRawImage(mce::Blob(mask.data(), mask.size()));
                auto cutoutName       = runtimeName + "/java-cutout";
                visual.cutoutLocation = std::make_unique<ResourceLocation>(
                    Core::PathView(cutoutName),
                    ResourceFileSystem::Raw
                );
                masked = &uploadImage(group, *visual.cutoutLocation, std::move(cutout));
            }

            auto normal = uploadPbrCompanion(
                group, packs, visual, display->texture, runtimeName, "_n", "_normal", model::convertLabPbrNormalToBedrock
            );
            auto mers = uploadPbrCompanion(
                group, packs, visual, display->texture, runtimeName, "_s", "_mer", model::convertLabPbrSpecularToMers
            );
            if (normal) {
                visual.normalData = normal;
                colorTex.mBedrockNormalTextureData = normal;
                if (masked) masked->mBedrockNormalTextureData = normal;
            }
            if (mers) {
                visual.mersData = mers;
                colorTex.mBedrockMERSTextureData = mers;
                if (masked) masked->mBedrockMERSTextureData = mers;
            }

            visual.texture       = mce::TexturePtr(colorTex, *visual.textureLocation, cg::TextureSetLayerType::Color);
            visual.cutoutTexture = masked
                                     ? mce::TexturePtr(*masked, *visual.cutoutLocation, cg::TextureSetLayerType::Color)
                                     : visual.texture;

            logger().info(
                "[wb-render] loaded {} model={} texture={} vertices={} icon={}x{} normal={} mers={}",
                blockId.toString(),
                display->model.toString(),
                display->texture.toString(),
                visual.cpuVertices.size(),
                visual.cpuIcon.width,
                visual.cpuIcon.height,
                bool(normal),
                bool(mers)
            );
        } catch (std::exception const& e) {
            visual.failed = true;
            logger().warn("[wb-render] failed loading {}: {}", blockId.toString(), e.what());
            return nullptr;
        }
    }

    if (needGpuMesh && !visual.mesh) {
        auto safeVertices  = model::packedRepeatUVQuads(visual.cpuVertices);
        visual.vertexCount = static_cast<uint>(safeVertices.size());
        Tessellator batch(screen.tessellator.mBufferResourceService);
        batch.begin({}, mce::PrimitiveMode::QuadList, static_cast<int>(safeVertices.size()), false);
        batch.color(1.f, 1.f, 1.f, 1.f);
        for (auto const& v : safeVertices) {
            batch.mNextUV[0]  = v.uv;
            batch.mNextNormal = glm::vec4(v.normal, 0.f);
            batch.vertex(v.pos.x, v.pos.y, v.pos.z);
        }
        visual.mesh.emplace(batch.end(Tessellator::UploadMode::Buffered, "tacz workbench", SupplementaryFieldAutoGenerationMode{}));
    }

    return &visual;
}

bool isMaterialResolved(mce::MaterialPtr const& mat) {
    auto const* info = mat.mRenderMaterialInfoPtr.get();
    return info && info->mPtr.get() != nullptr;
}

mce::MaterialPtr const* workbenchMaterialLocked(ItemInHandRenderer& renderer, IClientInstance& client) {
    if (!cachedWorldMaterial) {
        int const lighting = resourceKey ? resourceKey->lighting : 0;
        if (lighting == 1 || lighting == 2) {
            cachedWorldMaterial.emplace(mce::RenderMaterialGroup::switchable(), HashedString{"entity_alphatest"});
        }
        if (!cachedWorldMaterial || !isMaterialResolved(*cachedWorldMaterial)) {
            auto* selected = model::heldMaterial(
                renderer,
                lighting,
                false,
                [&](bool blend) -> mce::MaterialPtr const* {
                    auto& dispatcher = client.getBlockEntityRenderDispatcher();
                    auto* moving = static_cast<MovingBlockActorRenderer*>(
                        dispatcher.mRenderers.get()[BlockActorRendererId::MovingBlock].get()
                    );
                    if (!moving) return nullptr;
                    auto layer = blend ? BlockRenderLayer::RenderlayerBlend : BlockRenderLayer::RenderlayerAlphatest;
                    return &moving->mBlockMaterials[static_cast<int>(layer)].get();
                }
            );
            if (selected && isMaterialResolved(*selected)) {
                cachedWorldMaterial.emplace(*selected);
            } else if (!cachedWorldMaterial || !isMaterialResolved(*cachedWorldMaterial)) {
                cachedWorldMaterial.emplace(mce::RenderMaterialGroup::common(), HashedString{"entity_alphatest"});
            }
        }
    }
    return isMaterialResolved(*cachedWorldMaterial) ? &*cachedWorldMaterial : nullptr;
}

struct TableBlockState {
    std::string cardinal = "north";
    int         part     = 0;
};

TableBlockState readTableState(Block const& block) {
    TableBlockState out;
    auto const& ser = block.mSerializationId.get();
    if (!ser.contains("states", Tag::Compound)) return out;
    auto const& states = ser["states"].get<CompoundTag>();
    if (states.contains("minecraft:cardinal_direction", Tag::String)) {
        out.cardinal = static_cast<std::string const&>(states["minecraft:cardinal_direction"]);
    }
    if (states.contains("tacz:part", Tag::Int)) {
        out.part = static_cast<int>(states["tacz:part"]);
    } else if (states.contains("tacz:part", Tag::Byte)) {
        out.part = static_cast<int>(states["tacz:part"]);
    }
    return out;
}

char const* poseTransformKey(ItemPose pose) {
    switch (pose) {
    case ItemPose::FirstPersonRight: return "firstperson_righthand";
    case ItemPose::FirstPersonLeft:  return "firstperson_lefthand";
    case ItemPose::ThirdPersonRight: return "thirdperson_righthand";
    case ItemPose::ThirdPersonLeft:  return "thirdperson_lefthand";
    case ItemPose::Ground:           return "ground";
    case ItemPose::Fixed:            return "fixed";
    }
    return "thirdperson_righthand";
}

std::vector<model::Vertex> buildCrackVertices(std::span<model::Vertex const> src) {
    std::vector<model::Vertex> out;
    out.reserve(src.size());
    for (size_t i = 0; i + 3 < src.size(); i += 4) {
        model::Vertex q[4] = {src[i], src[i + 1], src[i + 2], src[i + 3]};
        float const lenU = std::clamp(glm::length(q[1].pos - q[0].pos), 1e-4f, 64.f);
        float const lenV = std::clamp(glm::length(q[3].pos - q[0].pos), 1e-4f, 64.f);
        q[0].uv = {0.f,  0.f};
        q[1].uv = {lenU, 0.f};
        q[2].uv = {lenU, lenV};
        q[3].uv = {0.f,  lenV};
        for (int k = 0; k < 4; ++k) {
            float const lenSq = glm::dot(q[k].normal, q[k].normal);
            if (lenSq > 1e-12f) {
                q[k].pos += (q[k].normal / std::sqrt(lenSq)) * 0.002f;
            }
            out.push_back(q[k]);
        }
    }
    return model::packedRepeatUVQuads(out);
}

void ensureCrackMeshUploadedLocked(ScreenContext& screen, WorkbenchVisual& visual) {
    if (visual.crackMesh || visual.cpuVertices.empty()) return;
    auto crackVertices = buildCrackVertices(visual.cpuVertices);
    if (crackVertices.empty()) return;
    visual.crackVertexCount = static_cast<uint>(crackVertices.size());
    Tessellator batch(screen.tessellator.mBufferResourceService);
    batch.begin({}, mce::PrimitiveMode::QuadList, static_cast<int>(crackVertices.size()), false);
    if (resourceKey && resourceKey->lighting == 1) {
        batch.color(0.18f, 0.18f, 0.18f, 0.85f);
    } else {
        batch.color(1.f, 1.f, 1.f, 1.f);
    }
    for (auto const& v : crackVertices) {
        batch.mNextUV[0]  = v.uv;
        batch.mNextNormal = glm::vec4(v.normal, 0.f);
        batch.vertex(v.pos.x, v.pos.y, v.pos.z);
    }
    visual.crackMesh.emplace(
        batch.end(Tessellator::UploadMode::Buffered, "tacz workbench crack", SupplementaryFieldAutoGenerationMode{})
    );
}

float queryDestroyProgressForPos(IClientInstance& client, BlockPos const& targetPos) {
    float progress = 0.f;
    if (auto* player = client.getLocalPlayer(); player && player->mGameMode) {
        auto const& gm = *player->mGameMode;
        if (gm.getDestroyBlockPos() == targetPos && gm.mDestroyProgress > 0.f) {
            progress = std::max(progress, gm.mDestroyProgress);
        }
    }
    if (auto* lr = client.getLevelRenderer()) {
        if (auto* lrp = lr->mLevelRendererPlayer.get()) {
            for (auto const& kv : lrp->mDestroyingBlockList.get()) {
                if (kv.first == targetPos) {
                    // Verified against Minecraft.Windows.exe 0x539944c / 0x539dd8c: +0x20 is float progress.
                    float const p =
                        *reinterpret_cast<float const*>(reinterpret_cast<std::byte const*>(&kv.second) + 4);
                    if (p > 0.f && p <= 1.0f) {
                        progress = std::max(progress, p);
                    }
                    break;
                }
            }
        }
    }
    return progress;
}

bool tryClaimCrackFrameDrawLocked(
    IClientInstance&        client,
    BaseActorRenderContext& context,
    uint64_t                world,
    int                     dimId,
    BlockPos const&         rootPos
) {
    auto*         lr       = client.getLevelRenderer();
    uint64_t const tickVal = lr ? lr->mTicks.get().tickID : 0;
    CrackFrameKey const frameKey{
        world,
        tickVal,
        std::bit_cast<uint32_t>(context.mFrameAlpha),
        std::bit_cast<uint32_t>(context.mLastFrameTime),
    };
    if (frameKey != lastCrackFrameKey) {
        drawnCrackRootsThisFrame.clear();
        lastCrackFrameKey = frameKey;
    }
    return drawnCrackRootsThisFrame.emplace(dimId, rootPos.x, rootPos.y, rootPos.z).second;
}

bool resolveCrackMaterialAndTex(
    IClientInstance&         client,
    CrackOverlayParam const& crack,
    int                      stage,
    mce::MaterialPtr const*& outMat,
    TextureVariant&          outTex
) {
    auto* lr  = client.getLevelRenderer();
    auto* lrp = lr ? lr->mLevelRendererPlayer.get() : nullptr;

    int const lighting = resourceKey ? resourceKey->lighting : 0;
    outMat             = nullptr;
    if (lighting == 1) {
        if (!cachedRtxCrackMaterial) {
            cachedRtxCrackMaterial.emplace(mce::RenderMaterialGroup::switchable(), HashedString{"entity_alphablend"});
            if (!isMaterialResolved(*cachedRtxCrackMaterial)) {
                auto& dispatch = client.getBlockEntityRenderDispatcher();
                if (auto* moving = static_cast<MovingBlockActorRenderer*>(
                        dispatch.mRenderers.get()[BlockActorRendererId::MovingBlock].get()
                    )) {
                    auto const& mb = moving->mBlockMaterials[static_cast<int>(BlockRenderLayer::RenderlayerBlend)].get();
                    if (isMaterialResolved(mb)) cachedRtxCrackMaterial.emplace(mb);
                }
            }
        }
        if (isMaterialResolved(*cachedRtxCrackMaterial)) outMat = &*cachedRtxCrackMaterial;
    } else {
        if (lrp) {
            auto const& alphaTestMat = lrp->cracksOverlayAlphaTestMaterial.get();
            if (isMaterialResolved(alphaTestMat)) outMat = &alphaTestMat;
        }
        if (!outMat && crack.forcedMat && isMaterialResolved(*crack.forcedMat)) {
            outMat = crack.forcedMat;
        }
        if (!outMat && lrp) {
            auto const& fallbackMat = lrp->cracksOverlayBlockEntityMaterial.get();
            if (isMaterialResolved(fallbackMat)) outMat = &fallbackMat;
        }
    }
    if (!outMat) return false;

    if (crack.forceTex && static_cast<bool>(*crack.forceTex)) {
        outTex = *crack.forceTex;
        return true;
    }
    if (!lr) return false;
    auto const& frames = lr->mCrackFrames.get();
    if (stage < 0 || static_cast<size_t>(stage) >= frames.size()) return false;
    auto const& ptr  = frames[static_cast<size_t>(stage)];
    auto const* data = ptr.mClientTexture.get();
    if (!data || !data->mClientTexture.get() || data->mIsMissingTexture == IsMissingTexture::Yes) return false;
    outTex = ptr;
    return true;
}

} // namespace

bool isWorkbenchItem(ItemStackBase const& item) {
    return resolveWorkbenchBlockId(item).has_value();
}

bool renderWorldBlockActor(
    BaseActorRenderContext&       context,
    BlockActor&                   actor,
    BlockSource&                  region,
    CrackOverlayParam const&      crack,
    dragon::RenderMetadata const* renderMetadata
) {
    auto const world  = shooter::worldToken();
    auto&      client = context.mClientInstance;
    if (!world || !context.mImpl || !shooter::ownsClient(&client)) return false;

    BlockPos const pos   = actor.getPosition();
    Block const&   block = region.getBlock(pos);
    if (!gun::workbench::isWorkbenchBlockName(block.getTypeName())) return false;

    auto const       state       = readTableState(block);
    bool const       isCrackPass = (crack.forceTex != nullptr);
    if (state.part != 0 && !isCrackPass) {
        return true; // Head/upper part is covered by the root part's GeoModel.
    }

    auto const headOff = gun::workbench::footToHeadOffset(state.cardinal);
    BlockPos const rootPos =
        (state.part != 0) ? BlockPos{pos.x - headOff.dx, pos.y, pos.z - headOff.dz} : pos;
    BlockPos const headPos = {rootPos.x + headOff.dx, rootPos.y, rootPos.z + headOff.dz};

    Block const*      rootBlockPtr = &block;
    BlockActor const* rootActorPtr = &actor;
    if (state.part != 0) {
        Block const& candidateRoot = region.getBlock(rootPos);
        if (!gun::workbench::isWorkbenchBlockName(candidateRoot.getTypeName())) return true;
        if (readTableState(candidateRoot).part != 0) return true;
        rootBlockPtr = &candidateRoot;
        if (auto const* ent = region.getBlockEntity(rootPos)) {
            rootActorPtr = ent;
        }
    }

    int crackStage = -1;
    if (isCrackPass) {
        crackStage = std::clamp(crack.breakingAmount, 0, 9);
    } else {
        float const progress = std::max(
            queryDestroyProgressForPos(client, rootPos),
            queryDestroyProgressForPos(client, headPos)
        );
        if (progress > 0.f) {
            crackStage = std::clamp(static_cast<int>(progress * 10.0f), 0, 9);
        }
    }

    auto& screen   = context.mScreenContext;
    auto& stack    = screen.camera.worldMatrixStack.get();
    auto  textures = client.getTextureGroup();
    auto  buffers  = screen.tessellator.mBufferResourceService.lock();
    auto* light    = client.getLightTexture();
    if (!textures || !buffers || !light || stack.stack->empty()) return false;

    auto const key = makeKey(client, world, textures.get(), buffers.get());

    std::lock_guard lock(cacheMutex);
    auto const      packs = TaczMod::getInstance().gunPacksSnapshot();
    if (!ensureScopeLocked(key, *packs)) return false;

    auto const blockId = resolveWorldWorkbenchBlockId(*rootActorPtr, *rootBlockPtr, *packs);
    auto*      visual  = ensureVisualLocked(client, screen, *textures, *packs, blockId, true);
    if (!visual || !visual->mesh || visual->vertexCount == 0) return false;

    mce::MaterialPtr const* crackMat = nullptr;
    TextureVariant          crackTex;
    bool                    drawCrack = false;
    if (crackStage >= 0) {
        ensureCrackMeshUploadedLocked(screen, *visual);
        if (visual->crackMesh && visual->crackVertexCount > 0
            && resolveCrackMaterialAndTex(client, crack, crackStage, crackMat, crackTex)
            && tryClaimCrackFrameDrawLocked(client, context, world, static_cast<int>(region.getDimensionId()), rootPos)) {
            drawCrack = true;
        }
    }

    if (isCrackPass && !drawCrack) return true;

    auto const* material = isCrackPass ? crackMat : workbenchMaterialLocked(context.mItemInHandRenderer, client);
    if (!material) return false;

    ActorShaderManager::setupShaderParameters(
        screen,
        region,
        rootPos,
        context.mFrameAlpha,
        context.mIgnoresLighting && !context.mForceLightingOn,
        *light,
        context.mLightVolumeManager,
        Vec2{1.f, 1.f},
        Vec4{0.f, 0.f, 0.f, 0.f},
        shaderpacking::BlockLightingFlags{}
    );

    auto const      camera = context.mImpl->mCameraPosition.get();
    glm::vec3 const relative{
        static_cast<float>(rootPos.x) - camera.x,
        static_cast<float>(rootPos.y) - camera.y,
        static_cast<float>(rootPos.z) - camera.z
    };
    glm::mat4 const worldMatrix = glm::translate(stack.top()._m.get(), relative)
                                * model::workbench::blockModelTransform(state.cardinal);

    auto matrix            = stack.push(false);
    matrix.stack->_isDirty = true;
    matrix.mat->_m         = worldMatrix;
    try {
        if (!isCrackPass) {
            bool pbrDrawn = false;
            if (resourceKey && resourceKey->lighting == 2 && (visual->mersData || visual->normalData)
                && !visual->cpuVertices.empty()) {
                if (!visual->pbrAttempted) {
                    visual->pbrAttempted = true;
                    auto box = std::make_unique<pbr::SkinnedMeshBox>();
                    if (box->build(screen, visual->cpuVertices, false, "tacz workbench pbr")) {
                        visual->pbrMesh = std::move(box);
                    }
                }
                if (visual->pbrMesh) {
                    pbrDrawn = pbr::draw(
                        screen,
                        *visual->pbrMesh,
                        visual->cutoutTexture,
                        visual->mersData,
                        visual->normalData,
                        false,
                        renderMetadata
                    );
                }
            }
            if (!pbrDrawn) {
                visual->mesh->renderMesh(
                    screen,
                    *material,
                    visual->cutoutTexture,
                    0,
                    visual->vertexCount,
                    OffscreenCaptureDescription{},
                    nullptr
                );
            }
        }
        if (drawCrack && crackMat) {
            RestoreShaderColor const restoreColor{screen.currentShaderColor, screen.currentShaderColor.color};
            screen.currentShaderColor.color = mce::Color{1.f, 1.f, 1.f, 1.f};
            screen.currentShaderColor.dirty = true;
            visual->crackMesh->renderMesh(
                screen,
                *crackMat,
                crackTex,
                0,
                visual->crackVertexCount,
                OffscreenCaptureDescription{},
                nullptr
            );
        }
    } catch (...) {
        popMatrix(matrix);
        throw;
    }
    popMatrix(matrix);

    if (!isCrackPass) {
        static std::atomic<bool> loggedOnce{false};
        if (!loggedOnce.exchange(true)) {
            logger().info(
                "[wb-render] first world block actor draw pos=({},{},{}) dir={}",
                rootPos.x,
                rootPos.y,
                rootPos.z,
                state.cardinal
            );
        }
    }
    return true;
}

bool renderItem(
    BaseActorRenderContext& context,
    ItemStackBase const&    item,
    ItemPose                pose,
    bool                    useWorldPosLighting
) {
    auto const blockId = resolveWorkbenchBlockId(item);
    if (!blockId) return false;

    auto const world  = shooter::worldToken();
    auto&      client = context.mClientInstance;
    if (!world || !context.mImpl || !shooter::ownsClient(&client)) return false;

    auto& screen   = context.mScreenContext;
    auto& stack    = screen.camera.worldMatrixStack.get();
    auto  textures = client.getTextureGroup();
    auto  buffers  = screen.tessellator.mBufferResourceService.lock();
    if (!textures || !buffers || stack.stack->empty()) return false;

    auto const key = makeKey(client, world, textures.get(), buffers.get());

    std::lock_guard lock(cacheMutex);
    auto const      packs = TaczMod::getInstance().gunPacksSnapshot();
    if (!ensureScopeLocked(key, *packs)) return false;

    auto* visual = ensureVisualLocked(client, screen, *textures, *packs, *blockId, true);
    if (!visual || !visual->mesh || visual->vertexCount == 0) return false;

    auto&       renderer = context.mItemInHandRenderer;
    bool const  uiPass   = screen.isDrawingUI;
    auto const* material = uiPass
                             ? (renderer.mMatAlphaBlock.get().mRenderMaterialInfoPtr ? &renderer.mMatAlphaBlock.get() : nullptr)
                             : workbenchMaterialLocked(renderer, client);
    if (!material) return false;

    if (useWorldPosLighting) {
        if (auto* player = client.getLocalPlayer()) {
            model::setupHeldLighting(renderer, screen, context, *player);
        }
    }

    glm::mat4 base = stack.top()._m.get();
    if (pose == ItemPose::FirstPersonRight || pose == ItemPose::FirstPersonLeft) {
        base = glm::translate(base, model::workbench::firstPersonHandAnchor(pose == ItemPose::FirstPersonRight));
    } else if (pose == ItemPose::ThirdPersonRight || pose == ItemPose::ThirdPersonLeft) {
        base = model::thirdPersonJavaHandMatrix(base);
    }

    auto const      tr          = model::workbench::resolveDisplayTransform(visual->display, poseTransformKey(pose));
    glm::mat4 const worldMatrix = base * model::workbench::itemDisplayTransform(tr);

    auto matrix            = stack.push(false);
    matrix.stack->_isDirty = true;
    matrix.mat->_m         = worldMatrix;
    try {
        visual->mesh->renderMesh(
            screen,
            *material,
            visual->cutoutTexture,
            0,
            visual->vertexCount,
            OffscreenCaptureDescription{},
            nullptr
        );
    } catch (...) {
        popMatrix(matrix);
        throw;
    }
    popMatrix(matrix);
    return true;
}

bool ensureGuiTextureLocked(mce::TextureGroup& group, pack::ResourceId const& blockId, WorkbenchVisual& visual) {
    if (!visual.guiTexture) {
        mce::Image image(
            static_cast<uint32>(visual.cpuIcon.width),
            static_cast<uint32>(visual.cpuIcon.height),
            mce::ImageFormat::RGBA8Unorm,
            mce::ImageUsage::SRGB
        );
        image.mAlphaUsage = mce::AlphaUsage::Transparent;
        image.setRawImage(mce::Blob(visual.cpuIcon.rgba.data(), visual.cpuIcon.rgba.size()));
        auto guiName = fmt::format(
            "tacz/workbench-gui/{}/{}/{}/{}",
            resourceKey->world,
            resourceSerial,
            ++textureSerial,
            blockId.toString()
        );
        visual.guiLocation = std::make_unique<ResourceLocation>(Core::PathView(guiName), ResourceFileSystem::Raw);
        auto& uploaded      = group.uploadTexture(*visual.guiLocation, cg::ImageBuffer(std::move(image)));
        visual.guiTexture.emplace(uploaded, *visual.guiLocation, cg::TextureSetLayerType::Color);
    }
    auto const* data = visual.guiTexture->mClientTexture.get();
    return data && data->mClientTexture.get() && data->mIsMissingTexture != IsMissingTexture::Yes;
}

bool drawGuiIcon(
    MinecraftUIRenderContext& context,
    pack::ResourceId const&   blockId,
    glm::vec2                 pos,
    glm::vec2                 size,
    float                     alpha
) {
    auto const world  = shooter::worldToken();
    auto&      client = context.mClient;
    if (!world || !shooter::ownsClient(&client) || !context.mTextureGroup) return false;

    auto&      screen  = context.mScreenContext;
    auto       buffers = screen.tessellator.mBufferResourceService.lock();
    auto const key     = makeKey(client, world, context.mTextureGroup.get(), buffers.get());

    std::lock_guard lock(cacheMutex);
    auto const      packs = TaczMod::getInstance().gunPacksSnapshot();
    if (!ensureScopeLocked(key, *packs)) return false;

    auto* visual = ensureVisualLocked(client, screen, *context.mTextureGroup, *packs, blockId, false);
    if (!visual || visual->cpuIcon.rgba.empty() || visual->cpuIcon.width <= 0 || visual->cpuIcon.height <= 0) {
        return false;
    }

    if (!ensureGuiTextureLocked(*context.mTextureGroup, blockId, *visual)) return false;
    auto const* data = visual->guiTexture->mClientTexture.get();

    context.drawImage(*data->mClientTexture, pos, size, {0.f, 0.f}, {1.f, 1.f}, false);
    context.flushImages(mce::Color{1.f, 1.f, 1.f, 1.f}, alpha, HashedString{"ui_textured_and_glcolor"});
    return true;
}

bool drawGuiIcon(
    MinecraftUIRenderContext& context,
    ItemStackBase const&      item,
    glm::vec2                 pos,
    glm::vec2                 size,
    float                     alpha
) {
    auto const blockId = resolveWorkbenchBlockId(item);
    return blockId && drawGuiIcon(context, *blockId, pos, size, alpha);
}

bool drawGuiQuad(
    BaseActorRenderContext& context,
    ItemStackBase const&    item,
    float                   x,
    float                   y,
    float                   scale,
    float                   alpha,
    float                   light
) {
    auto const blockId = resolveWorkbenchBlockId(item);
    if (!blockId) return false;

    float const iconSize = 16.f * scale;
    if (!(iconSize > 0.f) || !std::isfinite(iconSize) || !std::isfinite(x) || !std::isfinite(y)) return false;

    auto const world    = shooter::worldToken();
    auto&      client   = context.mClientInstance;
    auto       textures = client.getTextureGroup();
    if (!world || !shooter::ownsClient(&client) || !textures) return false;

    auto&      screen  = context.mScreenContext;
    auto       buffers = screen.tessellator.mBufferResourceService.lock();
    auto const key     = makeKey(client, world, textures.get(), buffers.get());

    std::lock_guard lock(cacheMutex);
    auto const      packs = TaczMod::getInstance().gunPacksSnapshot();
    if (!ensureScopeLocked(key, *packs)) return false;

    auto* visual = ensureVisualLocked(client, screen, *textures, *packs, *blockId, false);
    if (!visual || visual->cpuIcon.rgba.empty() || visual->cpuIcon.width <= 0 || visual->cpuIcon.height <= 0) {
        return false;
    }

    if (!ensureGuiTextureLocked(*textures, *blockId, *visual)) return false;
    mce::MaterialPtr const material(mce::RenderMaterialGroup::common(), HashedString{"ui_textured_and_glcolor"});
    if (!material.mRenderMaterialInfoPtr) return false;

    Tessellator quad(screen.tessellator.mBufferResourceService);
    quad.begin({}, mce::PrimitiveMode::QuadList, 4, false);
    quad.color(1.f, 1.f, 1.f, 1.f);
    quad.mNextUV[0] = glm::vec2{0.f, 1.f}; quad.vertex(x, y + iconSize, 0.f);
    quad.mNextUV[0] = glm::vec2{1.f, 1.f}; quad.vertex(x + iconSize, y + iconSize, 0.f);
    quad.mNextUV[0] = glm::vec2{1.f, 0.f}; quad.vertex(x + iconSize, y, 0.f);
    quad.mNextUV[0] = glm::vec2{0.f, 0.f}; quad.vertex(x, y, 0.f);
    auto mesh = quad.end(Tessellator::UploadMode::Buffered, "tacz workbench gui", SupplementaryFieldAutoGenerationMode::None);
    if (!mesh.isValid()) return false;

    ShaderColor& shader = screen.currentShaderColor;
    struct RestoreColor {
        ShaderColor& shader;
        mce::Color   previous;
        ~RestoreColor() {
            shader.color = previous;
            shader.dirty = true;
        }
    } const restore{shader, shader.color};
    shader.color = mce::Color{light, light, light, alpha};
    shader.dirty = true;
    mesh.renderMesh(screen, material, *visual->guiTexture, 0, 4, OffscreenCaptureDescription{}, nullptr);
    return true;
}

void onPackReload() {
    std::lock_guard lock(cacheMutex);
    boundPackGeneration = 0;
    releaseAllLocked("pack reload");
}

void releaseWorld() {
    std::lock_guard lock(cacheMutex);
    releaseAllLocked("world exit");
}

} // namespace tacz::client::workbenchrender
