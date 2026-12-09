#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>

#include <glm/vec3.hpp>

#include "model/TaczBlocks.h"

class Actor;
class Block;
class BlockPos;
class BlockSource;
class Level;
class Player;

namespace tacz::server::blocks {

void enable();
void disable();
void tick(Level& level);
bool shouldSuppressUseItem(Player const& player);

void onTargetBulletHit(
    Level&            level,
    BlockSource&      region,
    BlockPos const&   hitBlockPos,
    Block const&      struckBlock,
    uint8_t           hitFace,
    glm::dvec3 const& hitPos,
    float             totalDamage,
    Actor*            shooter
);

void broadcastTargetHitSound(Level& level, int dimId, BlockPos const& pos);
void trackTargetMinecartHurt(Actor& target, int initialIntegrity);

bool placeDebugPegboardWithGuns(
    BlockSource&                                                           region,
    BlockPos const&                                                        pos,
    std::string_view                                                       cardinal,
    std::array<std::optional<model::blocks::StoredDisplaySlot>, 32> const& slots
);

} // namespace tacz::server::blocks
