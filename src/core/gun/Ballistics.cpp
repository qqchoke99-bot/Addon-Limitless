#include "gun/Ballistics.h"

#include <algorithm>
#include <limits>

#include "gun/BulletHit.h"

namespace tacz::gun {
namespace {

HitboxTarget targetFor(CandidateEntity const& entity) {
    HitboxTarget target;
    target.box         = Box{ entity.boxMin, entity.boxMax };
    target.velocity    = entity.velocityLastTick;
    target.isPlayer    = entity.isPlayer;
    target.isCrouching = entity.sneaking;
    return target;
}

} // namespace

BallisticProjectile BallisticProjectile::spawn(BulletData const& bullet, BulletDamage const& damage,
    glm::dvec3 position, glm::dvec3 velocity, std::uint64_t shooterId) {
    BallisticProjectile projectile;
    projectile.bullet_    = bullet;
    projectile.damage_    = damage;
    projectile.motion_    = BulletMotion::launchWithVelocity(bullet, position, velocity);
    projectile.shooterId_ = shooterId;
    // TACZ "pierce" is how many entities the bullet can punch through. 1 (the default)
    // therefore means the first entity stops it; 2 passes through one and hits a second.
    projectile.pierce_    = std::max(bullet.pierce, 1);
    projectile.explodes_  = bullet.explosion && bullet.explosion->explode;
    projectile.travelled_ = 0;
    return projectile;
}

bool BallisticProjectile::headshotFor(CandidateEntity const& entity, glm::dvec3 point) const {
    // TACZ's default rule is geometric: within 0.25 of the target's eye height.
    double eye = entity.position.y + static_cast<double>(entity.height) * 0.85;
    return isHeadshot(point.y, eye);
}

BallisticResult BallisticProjectile::step(WorldSample const& world, bool inWater) {
    BallisticResult result;
    if (!alive_) {
        result.kind = BallisticResult::Kind::Despawned;
        return result;
    }

    auto const from = motion_.pos;
    auto const to   = motion_.next();

    // --- entities, nearest first -------------------------------------------------
    struct Candidate {
        std::uint64_t                        id;
        glm::dvec3                           point;
        double                               distance;
        CandidateEntity const*               entity;
    };
    std::optional<Candidate> nearest;
    for (auto const& entity : world.entities) {
        if (!entity.alive || entity.immune) continue;
        if (std::find(alreadyHit_.begin(), alreadyHit_.end(), entity.id) != alreadyHit_.end()) continue;
        auto box  = fixedHitbox(targetFor(entity));
        auto crossing = clip(box, from, to);
        if (!crossing) continue;
        double distance = glm::length(*crossing - from);
        if (!nearest || distance < nearest->distance) {
            nearest = Candidate{ entity.id, *crossing, distance, &entity };
        }
    }

    // A block in front of the entity shadows it.
    bool blockFirst = false;
    double blockDistance = std::numeric_limits<double>::infinity();
    if (world.block) {
        blockDistance = glm::length(world.block->point - from);
        blockFirst    = !nearest || blockDistance <= nearest->distance;
    }

    if (nearest && !blockFirst) {
        auto const& entity    = *nearest->entity;
        auto const  travelled = travelled_ + nearest->distance;
        bool        headshot  = headshotFor(entity, nearest->point);
        auto        split     = damage_.onHit(travelled, headshot);

        EntityHit hit;
        hit.id             = entity.id;
        hit.point          = nearest->point;
        hit.distance       = static_cast<float>(travelled);
        hit.headshot       = headshot;
        hit.normalDamage   = split.normal;
        hit.armourPiercing = split.armorPiercing;
        hit.knockback      = bullet_.knockback;

        alreadyHit_.push_back(entity.id);
        ++hits_;
        --pierce_;
        result.kind     = BallisticResult::Kind::HitEntity;
        result.entity   = hit;
        result.pierced  = pierce_ > 0;
        result.explode  = explodes_ && pierce_ <= 0;

        if (pierce_ <= 0) {
            alive_ = false;
            result.remainingLife = motion_.life - motion_.age;
        } else {
            // Continue from the hit point along the same direction.
            motion_.pos    = nearest->point;
            travelled_     = static_cast<float>(travelled);
            motion_.vel    = motion_.vel * (1.0 - static_cast<double>(std::clamp(motion_.friction, 0.f, 1.f)));
            result.remainingLife = motion_.life - motion_.age;
        }
        return result;
    }

    // --- blocks ------------------------------------------------------------------
    if (world.block && blockFirst) {
        travelled_ += static_cast<float>(blockDistance);
        result.kind  = BallisticResult::Kind::HitBlock;
        result.block = world.block;
        result.explode = explodes_;
        // A bullet hole only if the block survived and was not air.
        result.spawnHole = !world.block->isAir;
        alive_ = false;
        return result;
    }

    // --- free flight --------------------------------------------------------------
    travelled_ += static_cast<float>(glm::length(motion_.vel));
    if (!motion_.step(inWater)) {
        result.kind = BallisticResult::Kind::Expired;
        alive_ = false;
        return result;
    }
    result.kind          = BallisticResult::Kind::Flying;
    result.remainingLife = motion_.life - motion_.age;
    result.spawnTracer   = tracer_;
    return result;
}

} // namespace tacz::gun
