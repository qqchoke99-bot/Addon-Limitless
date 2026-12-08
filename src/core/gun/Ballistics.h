#pragma once

// M6 — ballistics: the per-tick flight of a shot projectile and what it does when it
// arrives somewhere.
//
// TaCZ spawns a real entity per bullet (`EntityKineticBullet`) and lets the engine move
// it. On Android the bridge has no entity registration, so the flight is simulated here
// on top of the already-ported parity pieces:
//
//   * `BulletPhysics.h`   — motion, drag, gravity, life (EntityKineticBullet.tick)
//   * `BulletHit.h`       — entity hitbox geometry (HitboxHelper.getFixedBoundingBox)
//   * `BulletKnockback.h` — knockback/impulse split
//   * `GunStats.h`        — the distance/damage table (BulletDamage)
//   * `TracerCounter.h`   — every Nth shot gets a tracer
//   * `Explosion.h`, `BulletBlockHit.h`, `model/BulletHole.h` — block-side effects
//
// A `BallisticProjectile` is stepped once per game tick with the world's candidate
// entities and blocks; it returns what the caller must apply (damage, knockback,
// tracer, hole, explosion). Nothing here touches the engine, so the whole flight is
// covered by host tests.

#include <cstdint>
#include <optional>
#include <vector>

#include <glm/glm.hpp>

#include "gun/BulletPhysics.h"
#include "gun/GunStats.h"
#include "pack/GunData.h"

namespace tacz::gun {

using pack::BulletData;

// One entity the bullet may hit this tick.
struct CandidateEntity {
    std::uint64_t id = 0;
    glm::dvec3    boxMin {0};
    glm::dvec3    boxMax {0};
    glm::dvec3    position {0};      // feet position, for the headshot test
    glm::dvec3    velocityLastTick {0};
    float         height = 1.8f;
    float         width  = 0.6f;
    bool          isPlayer = false;
    bool          sneaking = false;
    bool          alive    = true;
    bool          immune   = false;  // creative, spectator, invulnerable
};

struct EntityHit {
    std::uint64_t id = 0;
    glm::dvec3    point {0};
    float         distance = 0;
    bool          headshot = false;
    float         normalDamage  = 0;  // reduced by armour
    float         armourPiercing = 0; // ignores armour
    float         knockback = 0;
};

struct BlockHit {
    glm::dvec3 point {0};
    glm::dvec3 normal {0};
    std::uint8_t face = 0;   // 0..5, -1/6 means unknown
    float      distance = 0;
    bool       isAir = false;
};

struct BallisticResult {
    enum class Kind : std::uint8_t { Flying, HitEntity, HitBlock, Expired, Despawned };
    Kind                  kind = Kind::Flying;
    std::optional<EntityHit> entity;
    std::optional<BlockHit>  block;
    bool                  pierced = false;   // the bullet continues past this entity
    bool                  spawnTracer = false;
    bool                  spawnHole = false;
    bool                  explode = false;
    int                   remainingLife = 0;
};

// The world as far as one bullet is concerned for one tick.
struct WorldSample {
    // Entities whose (already velocity-expanded) scan boxes overlap the bullet's
    // travel segment. The caller does the broad phase; the bullet resolves the first hit.
    std::vector<CandidateEntity> entities;
    // Result of the caller's block ray trace along pos -> next(), if it hit.
    std::optional<BlockHit>      block;
};

class BallisticProjectile {
public:
    BallisticProjectile() = default;

    static BallisticProjectile spawn(BulletData const& bullet, BulletDamage const& damage,
        glm::dvec3 position, glm::dvec3 velocity, std::uint64_t shooterId = 0);

    [[nodiscard]] bool alive() const { return alive_; }
    [[nodiscard]] glm::dvec3 position() const { return motion_.pos; }
    [[nodiscard]] glm::dvec3 velocity() const { return motion_.vel; }
    [[nodiscard]] BulletMotion const& motion() const { return motion_; }
    [[nodiscard]] int remainingPieces() const { return pierce_; }
    [[nodiscard]] bool explodeOnNextHit() const { return explodes_; }
    [[nodiscard]] bool tracerWanted() const { return tracer_; }
    [[nodiscard]] std::uint64_t shooter() const { return shooterId_; }
    [[nodiscard]] BulletData const& bullet() const { return bullet_; }
    [[nodiscard]] BulletDamage const& damage() const { return damage_; }
    [[nodiscard]] float travelled() const { return travelled_; }

    // Advances one tick. The world is sampled by the caller; this picks the first
    // entity/block along the segment, applies the damage table and pierce rules, and
    // reports what the caller must do.
    BallisticResult step(WorldSample const& world, bool inWater = false);

    // Set by the spawning code: every Nth projectile draws a tracer (TracerCounter).
    void setTracer(bool tracer) { tracer_ = tracer; }

private:
    [[nodiscard]] float damageAt(double distance) const { return damage_.atDistance(distance); }
    [[nodiscard]] bool  headshotFor(CandidateEntity const& entity, glm::dvec3 point) const;

    BulletData      bullet_ {};
    BulletDamage    damage_ {};
    BulletMotion    motion_ {};
    std::uint64_t   shooterId_ = 0;
    int             pierce_     = 1;      // entity hits left, from bullet.pierce
    int             hits_       = 0;
    float           travelled_  = 0;
    bool            alive_      = true;
    bool            explodes_   = false;
    bool            tracer_     = false;
    std::vector<std::uint64_t> alreadyHit_;  // no double-hitting the same entity
};

} // namespace tacz::gun
