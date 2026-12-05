#pragma once

#include <glm/vec2.hpp>

class BaseActorRenderContext;
class BlockActor;
class BlockSource;
class ItemStackBase;
class MinecraftUIRenderContext;

namespace mce {
class MaterialPtr;
struct ClientTexture;
} // namespace mce

namespace dragon {
struct RenderMetadata;
}

namespace tacz::pack {
struct ResourceId;
}

namespace tacz::client::workbenchrender {

struct CrackOverlayParam {
    mce::MaterialPtr const*   forcedMat      = nullptr;
    mce::ClientTexture const* forceTex       = nullptr;
    int                       breakingAmount = -1;
};

enum class ItemPose {
    FirstPersonRight,
    FirstPersonLeft,
    ThirdPersonRight,
    ThirdPersonLeft,
    Ground,
    Fixed,
};

bool isWorkbenchItem(ItemStackBase const& item);

bool renderWorldBlockActor(
    BaseActorRenderContext&       context,
    BlockActor&                   actor,
    BlockSource&                  region,
    CrackOverlayParam const&      crack          = {},
    dragon::RenderMetadata const* renderMetadata = nullptr
);

bool renderItem(
    BaseActorRenderContext& context,
    ItemStackBase const&    item,
    ItemPose                pose,
    bool                    useWorldPosLighting = true
);

bool drawGuiIcon(
    MinecraftUIRenderContext& context,
    ItemStackBase const&      item,
    glm::vec2                 pos,
    glm::vec2                 size,
    float                     alpha
);

bool drawGuiIcon(
    MinecraftUIRenderContext& context,
    pack::ResourceId const&   blockId,
    glm::vec2                 pos,
    glm::vec2                 size,
    float                     alpha
);

bool drawGuiQuad(
    BaseActorRenderContext& context,
    ItemStackBase const&    item,
    float                   x,
    float                   y,
    float                   scale,
    float                   alpha,
    float                   light
);

void onPackReload();
void releaseWorld();

} // namespace tacz::client::workbenchrender
