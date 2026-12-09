#include "server/BulletKnockback.h"
#include "gun/RecoilMotionPacket.h"
#include "mod/TaczMod.h"
#include "ll/api/io/Logger.h"
#include "mc/deps/core/math/Vec3.h"
#include "mc/deps/ecs/gamerefs_entity/EntityContext.h"
#include "mc/entity/components/PlayerChangeDimensionRequestComponent.h"
#include "mc/entity/components/ReplayStateComponent.h"
#include "mc/network/MinecraftPackets.h"
#include "mc/network/packet/SetActorMotionPacket.h"
#include "mc/server/ServerPlayer.h"
#include "mc/world/actor/Actor.h"
#include "mc/world/actor/player/Player.h"

namespace tacz::server {
void sendBulletMotion(Actor& target, glm::dvec3 velocity) {
    if (target.isClientSide() || target.mRemoved) return;
    Vec3 total{static_cast<float>(velocity.x),static_cast<float>(velocity.y),static_cast<float>(velocity.z)};
    auto dimension=target.getDimensionId();
    if (!target.isPlayer()) { target.lerpMotion(total); target.sendMotionPacketIfNeeded(); return; }
    auto& player=static_cast<ServerPlayer&>(target);
    auto ready=[&] { return !player.mRemoved && !player.mIsPendingDisconnect
        && player.isAlive() && !player.isDead() && player.getDimensionId()==dimension
        && !player.getEntityContext().tryGetComponent<PlayerChangeDimensionRequestComponent>(); };
    if (!ready()) return;
    target.lerpMotion(total);
    auto packet=MinecraftPackets::createPacket(MinecraftPacketIds::SetActorMotion);
    if (!packet || packet->getId()!=MinecraftPacketIds::SetActorMotion) {
        TaczMod::getInstance().getSelf().getLogger().error("[bullet-knockback] motion packet factory failed");
        return;
    }
    auto const& entity=player.getEntityContext();
    PlayerInputTick native{entity};
    auto replay=entity.tryGetComponent<ReplayStateComponent>();
    auto tick=gun::recoilmotion::selectTick(native.mValue,replay ? std::optional<uint64_t>{replay->mCurrentTick} : std::nullopt);
    auto& motion=static_cast<SetActorMotionPacket&>(*packet);
    motion.mRuntimeId=player.getRuntimeID();
    motion.mMotion=total;
    motion.mTick->mValue=tick.value;
    auto readback=player.getPosDelta();
    if (!gun::recoilmotion::readbackMatches(velocity,{readback.x,readback.y,readback.z}))
        TaczMod::getInstance().getSelf().getLogger().warn("[bullet-knockback] player motion readback mismatch runtime={}",player.getRuntimeID().rawID);
    if (ready()) player.sendNetworkPacket(*packet);
}
} // namespace tacz::server
