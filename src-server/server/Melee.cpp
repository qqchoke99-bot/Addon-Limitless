#include "server/Melee.h"
#include "server/BulletKnockback.h"
#include "debug/RenderDebug.h"
#include "gun/BulletKnockback.h"
#include "gun/HitInput.h"
#include "net/HitFeedbackPacket.h"
#include "mod/TaczMod.h"
#include "ll/api/io/Logger.h"
#include "mc/legacy/ActorUniqueID.h"
#include "mc/world/actor/Actor.h"
#include "mc/world/actor/ActorCategory.h"
#include "mc/world/actor/ActorDamageByActorSource.h"
#include "mc/world/actor/ActorHurtResult.h"
#include "mc/world/actor/HurtParameters.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/attribute/AttributeInstance.h"
#include "mc/world/attribute/AttributeInstanceConstRef.h"
#include "mc/world/attribute/SharedAttributes.h"
#include "mc/world/effect/EffectDuration.h"
#include "mc/world/effect/MobEffect.h"
#include "mc/world/effect/MobEffectInstance.h"
#include "mc/world/level/Level.h"
#include "mc/world/level/BlockSource.h"
#include "mc/world/level/ShapeType.h"
#include "mc/world/phys/AABB.h"
#include "mc/world/phys/HitResult.h"
#include "mc/world/phys/HitResultType.h"
#include <unordered_set>
#include <numbers>

namespace tacz::server::melee {
namespace {
glm::dvec3 point(Vec3 const& p) { return {p.x,p.y,p.z}; }
Vec3 vec(glm::dvec3 p) { return {static_cast<float>(p.x),static_cast<float>(p.y),static_cast<float>(p.z)}; }
gun::melee::Box box(Actor const& a) { auto const& b=a.getAABB(); return {point(b.min),point(b.max)}; }
bool eligible(Actor const& a,Strike const& s) {
    return a.getOrCreateUniqueID().rawID!=s.attacker && static_cast<int>(a.getDimensionId())==s.scope.dimension
        && (a.isPlayer() || a.hasCategory(ActorCategory::Mob)) && a.getTypeName()!="tacz:bullet"
        && a.isAlive() && !a.isDead() && !a.isSpectator() && !a.mRemoved;
}
}
void resolve(Level& level,Strike const& s,std::function<bool()> const& current) {
    bool const diagnostic=gun::melee::diagnostic.load(std::memory_order_relaxed);
    gun::melee::DiagnosticBudget trace{s.diagnosticLines};
    if (!current()) return;
    auto* attacker=level.fetchEntity(ActorUniqueID{s.attacker},false);
    if (!attacker || !attacker->isPlayer()) return;
    auto attackerBox=box(*attacker);
    auto eye=point(attacker->getFeetPos())+glm::dvec3{0,gun::javaEyeHeight(attacker->isSneaking(),attacker->isSwimming(),attacker->isGliding(),attacker->isCrawling()),0};
    auto rotation=attacker->getRotation(); // same server Actor rotation adapter as bullet fallback
    float pitch=rotation.x, yaw=rotation.z;
    if (!gun::melee::valid(attackerBox) || !gun::melee::finite(eye) || !std::isfinite(pitch) || !std::isfinite(yaw)) return;
    auto length=double(s.action.distance);
    AABB scan{vec(attackerBox.min-length),vec(attackerBox.max+length)};
    auto& region=attacker->getDimensionBlockSource();
    std::unordered_set<int64_t> targets;
    constexpr size_t MaxTargets=256;
    bool overflow=false;
    auto append=[&](Actor* a) {
        if (!a || !eligible(*a,s)) return;
        if (targets.size()>=MaxTargets && !targets.contains(a->getOrCreateUniqueID().rawID)) { overflow=true; return; }
        targets.insert(a->getOrCreateUniqueID().rawID);
    };
    for (auto* a:region.getEntities(scan,1.f)) append(a);
    level.forEachPlayer([&](Player& p) { if (p.getDimensionId()==attacker->getDimensionId() && scan.intersects(p.getAABB())) append(&p); return true; });
    unsigned hits=0, damaged=0;
    // Refuse the entire dense scan rather than select arbitrary victims.
    if (!overflow) for (auto id:targets) {
        if (!current()) break;
        attacker=level.fetchEntity(ActorUniqueID{s.attacker},false);
        auto* target=level.fetchEntity(ActorUniqueID{id},false);
        if (!attacker || !target || !eligible(*target,s)) continue;
        auto targetEye=point(target->getEyePos());
        auto targetBox=box(*target);
        auto targetTrace=diagnostic ? trace.nextTarget() : gun::melee::TargetTrace::Silent;
        auto evaluation=gun::melee::evaluate(s.action,attackerBox,eye,pitch,yaw,targetBox,targetEye,[&] {
            // Independent LOS: every collision shape blocks; no bullet whitelist,
            // fluids ignored. One bounded eye-to-eye clip per qualifying target.
            if (glm::length(targetEye-eye)>128) return false;
            auto result=attacker->getDimensionBlockSource().clip(vec(eye),vec(targetEye),false,ShapeType::Collision,
                256,false,false,nullptr,[](BlockSource const&,Block const&,bool) { return true; },false);
            return result.mType!=HitResultType::Tile;
        },targetTrace==gun::melee::TargetTrace::Target);
        if (targetTrace==gun::melee::TargetTrace::Target) {
            TaczMod::getInstance().getSelf().getLogger().info(
                "[meleediag] target sequence={} tick={} player={} gun={} target={} type={} stage={} "
                "L={:.3f} rangeAngle={:.3f} halfAngle={:.3f} r={:.3f} degrees={:.3f} "
                "attackerEye=({:.3f},{:.3f},{:.3f}) targetEye=({:.3f},{:.3f},{:.3f}) pitch={:.3f} yaw={:.3f} "
                "forward=({:.3f},{:.3f},{:.3f}) dist={:.3f} "
                "attackerBoxMin=({:.3f},{:.3f},{:.3f}) attackerBoxMax=({:.3f},{:.3f},{:.3f}) "
                "targetBoxMin=({:.3f},{:.3f},{:.3f}) targetBoxMax=({:.3f},{:.3f},{:.3f}) los={}",
                s.sequence,s.tick,s.attacker,s.scope.gunId,id,target->getTypeName(),gun::melee::stageName(evaluation.stage),
                length,s.action.values.rangeAngle,s.action.values.rangeAngle/2.f,evaluation.r,evaluation.degrees,
                eye.x,eye.y,eye.z,targetEye.x,targetEye.y,targetEye.z,pitch,yaw,
                evaluation.forward.x,evaluation.forward.y,evaluation.forward.z,glm::length(targetEye-eye),
                attackerBox.min.x,attackerBox.min.y,attackerBox.min.z,attackerBox.max.x,attackerBox.max.y,attackerBox.max.z,
                targetBox.min.x,targetBox.min.y,targetBox.min.z,targetBox.max.x,targetBox.max.y,targetBox.max.z,
                evaluation.losCalled ? (evaluation.losResult ? "true" : "false") : "skipped");
        } else if (targetTrace==gun::melee::TargetTrace::Budget) {
            TaczMod::getInstance().getSelf().getLogger().info(
                "[meleediag] target budget sequence={} tick={} player={} gun={} limit={}",
                s.sequence,s.tick,s.attacker,s.scope.gunId,gun::melee::DiagnosticTargets);
        }
        if (!evaluation.hit()) continue;
        ++hits;
        bool applied=gun::melee::impact(s.action.values.damage,[&] {
            bool creativeFlying=target->isPlayer() && static_cast<Player*>(target)->isCreative() && static_cast<Player*>(target)->isFlying();
            if (!gun::melee::pushes(target->isSpectator(),creativeFlying)) return;
            double resistance=0;
            auto attribute=target->getAttribute(SharedAttributes::KNOCKBACK_RESISTANCE());
            if (auto* value=attribute.mPtr) resistance=value->mCurrentValue;
            double radians=yaw*std::numbers::pi/180.;
            if (auto velocity=gun::bulletknockback::velocity(point(target->getPosDelta()),s.action.values.knockback,resistance,
                {std::sin(radians),-std::cos(radians)},target->isOnGround())) sendBulletMotion(*target,*velocity);
        },[&](float damage) {
            if (!current()) return false;
            attacker=level.fetchEntity(ActorUniqueID{s.attacker},false);
            target=level.fetchEntity(ActorUniqueID{id},false);
            if (!attacker || !target || !eligible(*target,s)) return false;
            ActorDamageByActorSource source(*attacker,SharedTypes::Legacy::ActorDamageCause::EntityAttack);
            return static_cast<bool>(target->hurt(source,damage,HurtParameters(false,false)));
        });
        if (!applied) continue;
        ++damaged;
        // Only IDs/values survive hurt/plugin callbacks.
        attacker=level.fetchEntity(ActorUniqueID{s.attacker},false);
        target=level.fetchEntity(ActorUniqueID{id},false);
        if (target && target->isAlive() && !target->isDead() && !s.action.effects.empty()) {
            for (auto const& effect : s.action.effects) {
                if (!effect.id) continue;
                MobEffect const* mobEffect = effect.id->ns == "minecraft"
                    ? MobEffect::getByName(effect.id->path)
                    : MobEffect::getByName(effect.id->toString());
                if (!mobEffect) {
                    mobEffect = effect.id->ns == "minecraft"
                        ? MobEffect::getByName(effect.id->toString())
                        : MobEffect::getByName(effect.id->path);
                }
                if (!mobEffect) continue;
                int ticks = static_cast<int>(std::min<int64_t>(
                    std::max<int64_t>(0, effect.time) * 20, std::numeric_limits<int>::max()));
                MobEffectInstance instance(mobEffect->mId, EffectDuration{ticks});
                instance.mAmplifier = std::max(0, effect.amplifier);
                instance.mAmbient = false;
                instance.mEffectVisible = !effect.hideParticles;
                target->addEffect(instance);
            }
            target=level.fetchEntity(ActorUniqueID{id},false);
            attacker=level.fetchEntity(ActorUniqueID{s.attacker},false);
        }
        (void)target;
    }
    if (diagnostic && trace.summary()) TaczMod::getInstance().getSelf().getLogger().info(
        "[meleediag] resolve sequence={} tick={} player={} gun={} targets={} hit={} damaged={} overflow={} "
        "attackerPitchRaw_x={:.3f} attackerYawRaw_y={:.3f} attackerYawRaw_z={:.3f}",
        s.sequence,s.tick,s.attacker,s.scope.gunId,targets.size(),hits,damaged,overflow,rotation.x,rotation.y,rotation.z);
    if (debug::debugMode.load(std::memory_order_relaxed) && current()) {
        attacker = level.fetchEntity(ActorUniqueID{s.attacker}, false);
        if (attacker && attacker->isAlive() && !attacker->isDead()) {
            Dimension& dim = attacker->getDimension();
            auto const pts = gun::melee::debugRangePoints(eye, pitch, yaw, s.action.distance, s.action.values.rangeAngle);
            for (auto const& pt : pts) {
                level.spawnParticleEffect("minecraft:basic_flame_particle", vec(pt), &dim);
            }
        }
    }
}
} // namespace tacz::server::melee
