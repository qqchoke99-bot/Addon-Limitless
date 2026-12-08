#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <new>
#include <optional>
#include <span>
#include <utility>
#include <variant>
#include <vector>

#include <glm/glm.hpp>

#include "ll/api/io/Logger.h"

#include "mc/client/gui/screens/ScreenContext.h"
#include "mc/client/model/models/SkinnedMesh.h"
#include "mc/client/renderer/RenderMaterialGroup.h"
#include "mc/client/renderer/SupplementaryFieldAutoGenerationMode.h"
#include "mc/client/renderer/Tessellator.h"
#include "mc/deps/core/renderer/RenderMaterialInfo.h"
#include "mc/deps/core/string/HashedString.h"
#include "mc/deps/core_graphics/enums/PrimitiveMode.h"
#include "mc/deps/minecraft_renderer/framebuilder/dragon/RenderMetadata.h"
#include "mc/deps/minecraft_renderer/game/ShadowContext.h"
#include "mc/deps/minecraft_renderer/renderer/BedrockTextureData.h"
#include "mc/deps/minecraft_renderer/renderer/MaterialPtr.h"
#include "mc/deps/minecraft_renderer/renderer/MaterialVariants.h"
#include "mc/deps/minecraft_renderer/renderer/Mesh.h"
#include "mc/deps/minecraft_renderer/renderer/TexturePtr.h"
#include "mc/deps/minecraft_renderer/resources/ClientPBRTextureData.h"
#include "mc/deps/minecraft_renderer/resources/ClientTexture.h"
#include "mc/deps/minecraft_renderer/resources/MERSUniformData.h"
#include "mc/deps/minecraft_renderer/resources/MERSTextureMode.h"
#include "mc/deps/minecraft_renderer/resources/NormalTextureMode.h"
#include "mc/deps/minecraft_renderer/resources/ServerTexture.h"

#include "mod/TaczMod.h"
#include "model/GeoModel.h"
#include "model/PackedUV.h"

namespace tacz::client::pbr {

using TextureVariant = std::variant<std::monostate, mce::TexturePtr, mce::ClientTexture, mce::ServerTexture>;

struct ClientPbrTextureDataPod {
    mce::ClientTexture const* color = nullptr;
    mce::ClientTexture const* mers = nullptr;
    MERSTextureMode           mersMode = MERSTextureMode::Mers;
    uint8_t                   pad0[7]{};
    mce::ClientTexture const* normal = nullptr;
    NormalTextureMode         normalMode = NormalTextureMode::NormalMap;
    uint8_t                   pad1[7]{};
    mce::ClientTexture const* matTexture1 = nullptr;
    mce::ClientTexture const* matTexture2 = nullptr;
};
static_assert(sizeof(ClientPbrTextureDataPod) == sizeof(ClientPBRTextureData));
static_assert(alignof(ClientPbrTextureDataPod) == alignof(ClientPBRTextureData));
static_assert(offsetof(ClientPbrTextureDataPod, color) == 0x00);
static_assert(offsetof(ClientPbrTextureDataPod, mers) == 0x08);
static_assert(offsetof(ClientPbrTextureDataPod, mersMode) == 0x10);
static_assert(offsetof(ClientPbrTextureDataPod, normal) == 0x18);
static_assert(offsetof(ClientPbrTextureDataPod, normalMode) == 0x20);
static_assert(offsetof(ClientPbrTextureDataPod, matTexture1) == 0x28);
static_assert(offsetof(ClientPbrTextureDataPod, matTexture2) == 0x30);

inline mce::ClientTexture const* extractClientTexture(TextureVariant const& var) {
    if (auto const* ptr = std::get_if<mce::TexturePtr>(&var)) {
        auto const& data = ptr->mClientTexture;
        if (!data || !data->mClientTexture.get()) return nullptr;
        return &data->mClientTexture.get();
    }
    if (auto const* ct = std::get_if<mce::ClientTexture>(&var)) {
        return *ct ? ct : nullptr;
    }
    return nullptr;
}

inline mce::ClientTexture const* extractClientTexture(std::shared_ptr<BedrockTextureData> const& data) {
    if (!data || !data->mClientTexture.get()) return nullptr;
    return &data->mClientTexture.get();
}

struct SkinnedMeshBox {
    alignas(SkinnedMesh) std::byte storage[sizeof(SkinnedMesh)]{};
    bool initialized = false;
    uint vertexCount = 0;

    SkinnedMeshBox() = default;
    SkinnedMeshBox(SkinnedMeshBox const&) = delete;
    SkinnedMeshBox& operator=(SkinnedMeshBox const&) = delete;
    ~SkinnedMeshBox() { reset(); }

    SkinnedMesh& skinnedMesh() { return *reinterpret_cast<SkinnedMesh*>(storage); }
    SkinnedMesh const& skinnedMesh() const { return *reinterpret_cast<SkinnedMesh const*>(storage); }

    bool isValid() const {
        return initialized && vertexCount > 0 && skinnedMesh().mSkinnedMeshQuads->isValid();
    }

    void reset() {
        if (!initialized) return;
        auto& sm = skinnedMesh();
        std::destroy_at(&sm.mSkinnedParts.get());
        std::destroy_at(&sm.mSkinnedMeshQuads.get());
        std::destroy_at(&sm.mSkinnedMeshTris.get());
        std::destroy_at(&sm.mBoneMatrices.get());
        std::destroy_at(&sm.mPreviousBoneMatrices.get());
        initialized = false;
        vertexCount = 0;
    }

    bool build(ScreenContext& screen, std::span<model::Vertex const> vertices, bool twoSided, char const* label) {
        reset();
        auto const safeVertices = model::packedRepeatUVQuads(vertices);
        size_t const quadVertCount = (safeVertices.size() / 4) * 4 * (twoSided ? 2 : 1);
        if (quadVertCount == 0) return false;

        glm::vec3 minP{std::numeric_limits<float>::max()};
        glm::vec3 maxP{std::numeric_limits<float>::lowest()};

        Tessellator quadBatch(screen.tessellator.mBufferResourceService);
        quadBatch.begin({}, mce::PrimitiveMode::QuadList, static_cast<int>(quadVertCount), false);
        quadBatch.color(1.f, 1.f, 1.f, 1.f);
        auto emit = [&](model::Vertex const& v, float normalSign) {
            minP = glm::min(minP, v.pos);
            maxP = glm::max(maxP, v.pos);
            quadBatch.mNextUV[0]   = v.uv;
            quadBatch.mNextNormal  = glm::vec4(v.normal * normalSign, 0.f);
            quadBatch.mNextBoneId  = ushort{0};
            quadBatch.vertex(v.pos.x, v.pos.y, v.pos.z);
        };
        for (size_t q = 0; q + 4 <= safeVertices.size(); q += 4) {
            for (size_t k = 0; k < 4; ++k) emit(safeVertices[q + k], 1.f);
            if (twoSided) {
                for (size_t k = 4; k-- > 0;) emit(safeVertices[q + k], -1.f);
            }
        }
        mce::Mesh quadMesh = quadBatch.end(
            Tessellator::UploadMode::Buffered,
            label,
            SupplementaryFieldAutoGenerationMode::NormalsAndTangents
        );
        if (!quadMesh.isValid()) return false;

        Tessellator triBatch(screen.tessellator.mBufferResourceService);
        triBatch.begin({}, mce::PrimitiveMode::TriangleList, 0, false);
        mce::Mesh emptyTrisMesh = triBatch.end(
            Tessellator::UploadMode::Buffered,
            "tacz pbr empty tris",
            SupplementaryFieldAutoGenerationMode::None
        );

        auto& sm = skinnedMesh();
        sm.mShouldDrawThisFrame = true;
        std::construct_at(&sm.mSkinnedParts.get());
        std::construct_at(&sm.mSkinnedMeshQuads.get(), std::move(quadMesh));
        std::construct_at(&sm.mSkinnedMeshTris.get(), std::move(emptyTrisMesh));
        std::construct_at(&sm.mBoneMatrices.get(), std::initializer_list<glm::mat4x4>{glm::mat4x4(1.0f)});
        std::construct_at(&sm.mPreviousBoneMatrices.get(), std::initializer_list<glm::mat4x4>{glm::mat4x4(1.0f)});
        std::construct_at(&sm.mBounds.get(), minP - glm::vec3(0.05f), maxP + glm::vec3(0.05f));
        sm.mVertexCount   = 0;
        sm.mTotalVertices = static_cast<int>(quadVertCount);
        sm.mUseBones      = true;
        initialized = true;
        vertexCount = static_cast<uint>(quadVertCount);
        return true;
    }
};

struct State {
    std::optional<dragon::RenderMetadata> cachedWorldMeta;
    std::optional<dragon::RenderMetadata> cachedItemMeta;
    std::optional<MaterialVariants>       cutoutVariants;
    std::optional<MaterialVariants>       blendVariants;
    bool                                  loggedFirstDraw = false;
};

inline State& state() {
    static auto* s = new State;
    return *s;
}

inline void captureRenderMetadata(dragon::RenderMetadata const& meta) {
    auto& s = state();
    if (meta.mIsItem) {
        if (!s.cachedItemMeta) s.cachedItemMeta.emplace(meta);
    } else {
        if (!s.cachedWorldMeta) s.cachedWorldMeta.emplace(meta);
    }
}

inline void resetSession() {
    auto& s = state();
    s.cachedWorldMeta.reset();
    s.cachedItemMeta.reset();
    s.cutoutVariants.reset();
    s.blendVariants.reset();
    s.loggedFirstDraw = false;
}

inline MaterialVariants const* ensureMaterialVariants(bool blended) {
    auto& s    = state();
    auto& slot = blended ? s.blendVariants : s.cutoutVariants;
    if (!slot) {
        mce::MaterialPtr mat(
            mce::RenderMaterialGroup::switchable(),
            HashedString{blended ? "entity_alphablend" : "entity_alphatest"}
        );
        auto const* info = mat.mRenderMaterialInfoPtr.get();
        if (!info || info->mPtr.get() == nullptr) return nullptr;
        slot.emplace();
        slot->mSkinningMaterialPtr.get()      = mat;
        slot->mSkinningColorMaterialPtr.get() = mat;
    }
    return &*slot;
}

inline bool draw(
    ScreenContext&                             screen,
    SkinnedMeshBox&                            box,
    TextureVariant const&                      colorTex,
    std::shared_ptr<BedrockTextureData> const& mersData,
    std::shared_ptr<BedrockTextureData> const& normalData,
    bool                                       blended,
    dragon::RenderMetadata const*              explicitMeta   = nullptr,
    bool                                       preferItemMeta = false
) {
    auto&                         s    = state();
    dragon::RenderMetadata const* meta = explicitMeta;
    if (!meta) {
        auto const& primary   = preferItemMeta ? s.cachedItemMeta : s.cachedWorldMeta;
        auto const& secondary = preferItemMeta ? s.cachedWorldMeta : s.cachedItemMeta;
        meta                  = primary ? &*primary : (secondary ? &*secondary : nullptr);
    }
    if (!meta || !box.isValid()) return false;

    mce::ClientTexture const* color  = extractClientTexture(colorTex);
    mce::ClientTexture const* mers   = extractClientTexture(mersData);
    mce::ClientTexture const* normal = extractClientTexture(normalData);
    if (!color || (!mers && !normal)) return false;

    MaterialVariants const* variants = ensureMaterialVariants(blended);
    if (!variants) return false;

    ClientPbrTextureDataPod pod{};
    pod.color      = color;
    pod.mers       = mers;
    pod.mersMode   = MERSTextureMode::Mers;
    pod.normal     = normal;
    pod.normalMode = NormalTextureMode::NormalMap;

    MERSUniformData uniforms{};
    uniforms.mMetalness  = 0.0f;
    uniforms.mEmissive   = 0.0f;
    uniforms.mRoughness  = 0.85f;
    uniforms.mSubsurface = 0.0f;

    try {
        box.skinnedMesh().draw(
            screen,
            *meta,
            nullptr,
            0u,
            *variants,
            *reinterpret_cast<ClientPBRTextureData const*>(&pod),
            nullptr,
            std::nullopt,
            std::optional<MERSUniformData>{uniforms},
            ShadowContext::FullDraw,
            false
        );
        if (!s.loggedFirstDraw) {
            s.loggedFirstDraw = true;
            TaczMod::getInstance().getSelf().getLogger().info(
                "[pbr-skinned] first Deferred ActorPrepass PBR draw mers={} normal={} blended={}",
                mers != nullptr,
                normal != nullptr,
                blended
            );
        }
        return true;
    } catch (...) {
        return false;
    }
}

} // namespace tacz::client::pbr
