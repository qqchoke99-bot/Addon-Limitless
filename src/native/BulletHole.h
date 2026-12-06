#pragma once
#include <cstring>
#include "model/BulletHole.h"
#include "mc/world/level/BlockSource.h"
#include "mc/world/level/block/Block.h"
#include "mc/world/level/block/TargetBlock.h"
#include "mc/world/phys/AABB.h"

namespace tacz::native {
inline bool holeTarget(Block const& block) {
#ifdef TACZ_SERVER
    // Keep TargetBlock::$vftable() client-only; server matches the block type name while
    // TargetBlock's full class definition stays available on both Client and Server builds.
    return block.getTypeName()=="minecraft:target" || block.getTypeName()=="tacz:target";
#else
    if (block.getTypeName()=="tacz:target") return true;
    // Typed native class identity; no block-name/namespace special case or RVA.
    void** table=nullptr;
    auto const& type=block.getBlockType();
    std::memcpy(&table,static_cast<void const*>(&type),sizeof(table));
    return table==TargetBlock::$vftable();
#endif
}
inline model::hole::Removal holeAttachment(BlockSource& region,model::hole::Message const& m) {
    BlockPos pos{m.block.x,m.block.y,m.block.z};
    auto const& block=region.getBlock(pos);
    if (block.isAir()) return model::hole::Removal::Air;
    // Native getCollisionShape already returns enclosing WORLD bounds, including
    // the block-position translation. Verified against approved Education native
    // body 0x10a476060; do NOT add pos twice. Java checks bounds, not stair cavities.
    auto bounds=block.getBlockType().getCollisionShape(block,region,pos,{});
    return model::hole::removal(false,{bounds.min.x,bounds.min.y,bounds.min.z},
        {bounds.max.x,bounds.max.y,bounds.max.z},m.hit);
}
}
