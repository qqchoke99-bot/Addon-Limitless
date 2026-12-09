#pragma once

#include <string_view>

#include <glm/vec2.hpp>

#include "client/render/WorkbenchRenderer.h"

class BaseActorRenderContext;
class BlockActor;
class BlockSource;
class ClientLevel;
class ItemStackBase;
class LevelRendererPlayer;
class MinecraftUIRenderContext;
class Vec3;

namespace dragon {
struct RenderMetadata;
}

namespace tacz::client::blockrender {

bool isTaczDecorationItem(ItemStackBase const& item);
bool isCustomBlockGuiItem(ItemStackBase const& item);

void enable();
void disable();
void tick(ClientLevel& level);

bool renderWorldBlockActor(
    BaseActorRenderContext&                   context,
    BlockActor&                               actor,
    BlockSource&                              region,
    Vec3 const&                               renderPos,
    workbenchrender::CrackOverlayParam const& crack          = {},
    dragon::RenderMetadata const*             renderMetadata = nullptr
);

bool renderItem(
    BaseActorRenderContext&    context,
    ItemStackBase const&       item,
    workbenchrender::ItemPose  pose,
    bool                       useWorldPosLighting = true
);

void drawDisplaySlotPreview(LevelRendererPlayer const& renderer, BaseActorRenderContext& context);

bool drawGuiIcon(
    MinecraftUIRenderContext& context,
    ItemStackBase const&      item,
    glm::vec2                 pos,
    glm::vec2                 size,
    float                     alpha
);

bool drawGuiIcon(
    MinecraftUIRenderContext& context,
    std::string_view          blockName,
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

} // namespace tacz::client::blockrender
