#pragma once

#include <array>
#include "model/GeoModel.h"
#include "model/RigidGunModel.h"

class IClientInstance;
class LocalPlayer;
class ScreenContext;
class ItemInHandRenderer;
class BaseActorRenderContext;

namespace tacz::client::render {

using ArmPaths = std::array<std::vector<int>, 2>; // left, right

// Called under GunRenderer's cache lock, only after its world/resource-key checks. The
// current world matrix already contains the gun's first-person positioning transform.
size_t drawPlayerArms(ScreenContext& screen, IClientInstance& client, LocalPlayer& player,
    ItemInHandRenderer& renderer, BaseActorRenderContext& context,
    model::GeoModel const& geo, ArmPaths const& paths, model::BoneFrame const& frame,
    uint64_t world, uint64_t resourceSerial, int lighting);
void releasePlayerArms(char const* reason); // existing owners only; never queries globals

} // namespace tacz::client::render
