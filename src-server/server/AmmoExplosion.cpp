#include "server/AmmoExplosion.h"
#include "config/RuntimeConfig.h"

#include <algorithm>
#include <limits>
#include <type_traits>
#include <vector>

#include "gun/ConfigListMatcher.h"
#include "gun/Explosion.h"
#include "gun/HitCandidates.h"
#include "mc/deps/core/string/HashedString.h"
#include "mc/deps/shared_types/legacy/actor/ActorDamageCause.h"
#include "mc/deps/shared_types/legacy/actor/ArmorSlot.h"
#include "mc/entity/components_json_legacy/ExplodeComponent.h"
#include "mc/world/actor/Actor.h"
#include "mc/world/actor/ActorCategory.h"
#include "mc/world/actor/ActorDamageByChildActorSource.h"
#include "mc/world/actor/ActorDamageSource.h"
#include "mc/world/actor/ActorHurtResult.h"
#include "mc/world/actor/ActorType.h"
#include "mc/world/actor/HurtParameters.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/item/enchanting/EnchantUtils.h"
#include "mc/world/level/BlockSource.h"
#include "mc/world/level/Level.h"
#include "mc/world/level/ShapeType.h"
#include "mc/world/level/block/Block.h"
#include "mc/world/phys/AABB.h"
#include "mc/world/phys/HitResult.h"
#include "mc/world/phys/HitResultType.h"

namespace tacz::server {
namespace {
using Cause = SharedTypes::Legacy::ActorDamageCause;
Vec3 vec(glm::dvec3 p) { return {static_cast<float>(p.x),static_cast<float>(p.y),static_cast<float>(p.z)}; }
glm::dvec3 point(Vec3 const& p) { return {p.x,p.y,p.z}; }
bool passesThrough(Block const& block, model::config::ServerGameplayConfig const& cfg) {
    if (!cfg.passThroughBlocks.empty()
        && gun::configlist::matchesBlockList(
            block.getTypeName(),
            [&](std::string_view tag) { return block.hasTag(HashedString{tag}); },
            cfg.passThroughBlocks
        )) {
        return true;
    }
    std::string_view name = block.getTypeName();
    if (auto colon=name.find(':');colon!=std::string_view::npos) name.remove_prefix(colon+1);
    return name=="iron_bars" || name.ends_with("fence") || name.ends_with("fence_gate")
        || name.find("leaves")!=std::string_view::npos;
}
bool isExplosionDamageIgnored(Actor const& actor, model::config::ServerGameplayConfig const& cfg) {
    if (!cfg.enableBulletDamageIgnoreList) return false;
    return gun::configlist::matchesEntityList(
        actor.getTypeName(),
        [&](std::string_view tag) {
            return actor.hasFamily(HashedString{tag}) || actor.hasTag(std::string(tag));
        },
        cfg.bulletDamageIgnoreList
    );
}
int blastProtection(Actor const& actor) {
    int highest=0;
    using Slot=SharedTypes::Legacy::ArmorSlot;
    for (auto slot:{Slot::Head,Slot::Torso,Slot::Legs,Slot::Feet})
        highest=std::max(highest,EnchantUtils::getEnchantLevel(Enchant::Type::BlastProtection,actor.getArmor(slot)));
    return highest;
}
}

void explodeAmmo(Level& level,AmmoExplosion const& request,gun::DisplacementHistory const& history) {
    auto* bullet=level.fetchEntity(request.bullet,false);
    if (!bullet || bullet->getDimensionId()!=request.dimension) return;
    auto& region=bullet->getDimensionBlockSource();
    auto const& data=request.data;
    auto const  serverCfg = config::serverConfig();
    auto center=request.position;
    // Malformed packs must not feed NaNs/infinities into native chunk/ray queries.
    if (!std::isfinite(center.x) || !std::isfinite(center.y) || !std::isfinite(center.z)
        || !std::isfinite(data.radius) || !std::isfinite(data.damage)) {
        bullet->remove(); return;
    }
    float radius=std::max(data.radius,0.0f), power=std::max(data.damage,0.0f);
    if (radius>0) {
        auto scan=gun::explosion::scanBox(center,radius);
        AABB bounds{vec(scan.min),vec(scan.max)};
        std::vector<Actor*> candidates;
        for (auto* candidate:region.getEntities(bounds,1.0f)) gun::appendHitCandidate(candidates,candidate);
        level.forEachPlayer([&](Player& player) {
            if (player.getDimensionId()==request.dimension && bounds.intersects(player.getAABB()))
                gun::appendHitCandidate<Actor>(candidates,&player);
            return true;
        });
        // Snapshot IDs before hurt/explode can remove entities or invoke plugin callbacks.
        std::vector<ActorUniqueID> targets;
        for (auto* candidate:candidates) if (candidate && candidate!=bullet)
            targets.push_back(candidate->getOrCreateUniqueID());
        for (auto id:targets) {
            bullet=level.fetchEntity(request.bullet,false);
            if (!bullet || bullet->getDimensionId()!=request.dimension) return;
            auto* shooter=level.fetchEntity(request.shooter,false);
            auto* target=level.fetchEntity(id,false);
            if (!target || target->getDimensionId()!=request.dimension || target->isSpectator()
                || !target->isAlive() || target->isDead() || target->getTypeName()=="tacz:bullet"
                || target->getTypeName()=="tacz:target_minecart"
                || isExplosionDamageIgnored(*target, serverCfg)) continue;
            // Shooter and teammates deliberately remain candidates, as in Java.
            bool living=target->hasCategory(ActorCategory::Mob);
            auto const& aabb=target->getAABB();
            gun::Box box{point(aabb.min),point(aabb.max)};
            glm::dvec3 direction;
            double distance;
            if (living) {
                box=gun::fixedHitbox({box,history.velocity(id.rawID,point(target->getPosition()),request.dimension),
                    target->isPlayer(),target->isSneaking(),target->getVehicle()!=nullptr},
                    serverCfg.serverHitboxOffset);
                direction=(box.min+box.max)/2.0-center;
                distance=gun::explosion::nearestVisibleDistance(center,box,radius,[&](glm::dvec3 p) {
                    auto hit=region.clip(vec(center),vec(p),false,ShapeType::Collision,
                        (static_cast<int>(glm::length(p-center))+1)*2,false,false,nullptr,
                        [&serverCfg](BlockSource const&,Block const& block,bool) { return !passesThrough(block, serverCfg); },false);
                    return hit.mType!=HitResultType::Tile;
                });
            } else {
                distance=glm::length(point(target->getFeetPos())-center);
                auto p=target->getTypeName()=="minecraft:tnt" ? target->getFeetPos() : target->getEyePos();
                direction=point(p)-center;
            }
            float amount=gun::explosion::damage(power,distance,radius);
            if (amount<=0) continue;
            // Only the directly hit entity has its cooldown cleared by Java.
            if (id==request.directTarget) { target->mInvulnerableTime=0; target->mLastHurt=0; }
            HurtParameters params(false,false);
            if (shooter) {
                ActorDamageByChildActorSource source(*bullet,*shooter,Cause::EntityExplosion);
                target->hurt(source,amount,params);
            } else {
                ActorDamageSource source(Cause::EntityExplosion,{});
                target->hurt(source,amount,params);
            }
            // Java adds the impulse separately from hurt; retain that ordering and
            // armour-independent magnitude even when hurt was refused (e.g. PvP).
            target=level.fetchEntity(id,false);
            if (target && target->getDimensionId()==request.dimension && data.knockback && serverCfg.explosiveAmmoKnockBack && !target->isSpectator()) {
                auto impulse=gun::explosion::impulse(direction,power,radius,distance,living ? blastProtection(*target) : 0);
                target->lerpMotion(vec(point(target->getPosDelta())+impulse));
                target->sendMotionPacketIfNeeded();
            }
        }
    }
    // Full SDK aggregate, no placeholder/constructed vtable. Explosion itself has
    // no exported constructor; this MCAPI entry builds it with both scalings zero.
    static_assert(std::is_aggregate_v<ExplodeComponent>);
    ExplodeComponent effect{};
    effect.mExplosionPower=radius;
    effect.mMaxResistance=std::numeric_limits<float>::max();
    effect.mDamageScaling=0;
    effect.mKnockbackScaling=0;
    effect.mBreaksBlocks=data.destroyBlock && serverCfg.explosiveAmmoDestroysBlock;
    effect.mCausesFire=serverCfg.explosiveAmmoFire;
    effect.mDestroyAffectedByGriefing=false; // Java explicit DESTROY ignores mobGriefing.
    effect.mFireAffectedByGriefing=false;
    effect.mRequiresTntExplodeGameRuleEnabled=false; // This is projectile ammo, not TNT.
    effect.mAllowUnderwater=true;
    effect.mTogglesBlocks=false;
    effect.mParticleType=SharedTypes::Legacy::LevelEvent::ParticlesExplosion;
    effect.mSoundEffect=SharedTypes::Legacy::LevelSoundEvent::Explode;
    if (auto* source=level.fetchEntity(request.bullet,false);source && source->getDimensionId()==request.dimension)
        effect.explode(*source,vec(center));
    // Native callbacks have completed; fetch again rather than retain a stale pointer.
    if (auto* remaining=level.fetchEntity(request.bullet,false)) remaining->remove();
}
} // namespace tacz::server
