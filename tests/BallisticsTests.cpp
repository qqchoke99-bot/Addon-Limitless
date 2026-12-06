// M6 — ballistics tests.
//
// The engine normally moves TaCZ's `EntityKineticBullet`. On Android the bridge has no
// entity registration, so `BallisticProjectile` steps the shot in our own code using the
// already-ported hitbox, damage-table, pierce and drag rules. These tests pin the flight
// behaviour end to end against the real default pack: straight-line travel, damage falloff
// with distance, headshots, piercing, block occlusion, water drag and expiry.

#include <doctest/doctest.h>

#include <cmath>
#include <memory>
#include <string>

#include "gun/Ballistics.h"
#include "gun/ShootRules.h"
#include "pack/GunPackLoader.h"

#ifdef TACZ_GUNPACK_DIR

namespace {

using namespace tacz::gun;

struct Fixture {
    tacz::pack::GunPackRegistry                          registry;
    std::vector<std::unique_ptr<tacz::pack::PackSource>> sources;

    Fixture() {
        sources.push_back(tacz::pack::openFolderPack(std::filesystem::path{ TACZ_GUNPACK_DIR }));
        registry.load(std::move(sources), [](auto const&) {}, [](auto const&) {});
    }

    [[nodiscard]] tacz::pack::GunData const& data(std::string const& path) {
        auto it = registry.gun(tacz::pack::ResourceId{ "tacz", path });
        REQUIRE(it != nullptr);
        return it->data;
    }

    [[nodiscard]] BallisticProjectile fire(std::string const& path, glm::dvec3 from,
        glm::dvec3 direction, std::uint64_t shooter = 1) {
        auto const& gun = data(path);
        auto speed = bulletSpeedPerTick(gun, {});
        auto length = glm::length(direction);
        auto unit = length > 0 ? direction / length : glm::dvec3{ 0, 0, 1 };
        return BallisticProjectile::spawn(gun.bullet, BulletDamage::from(gun, {}), from,
            unit * speed, shooter);
    }
};

CandidateEntity target(std::uint64_t id, glm::dvec3 feet, double distance, bool player = true) {
    CandidateEntity entity;
    entity.id       = id;
    entity.position = feet;
    entity.boxMin   = feet + glm::dvec3{ -0.3, 0, -0.3 };
    entity.boxMax   = feet + glm::dvec3{ 0.3, 1.8, 0.3 };
    entity.height   = 1.8f;
    entity.width    = 0.6f;
    entity.isPlayer = player;
    (void)distance;
    return entity;
}

} // namespace

TEST_CASE("A bullet in clear air flies straight and expires with its life") {
    Fixture fixture;
    auto projectile = fixture.fire("ak47", { 0, 0, 0 }, { 0, 0, 1 });
    REQUIRE(projectile.alive());

    WorldSample empty;
    int ticks = 0;
    while (projectile.alive() && ticks < 1000) {
        auto result = projectile.step(empty);
        ++ticks;
        if (result.kind == BallisticResult::Kind::Expired) break;
        CHECK(result.kind == BallisticResult::Kind::Flying);
    }
    CHECK_FALSE(projectile.alive());
    // life is seconds * 20 ticks, and the bullet is discarded at age >= life - 1.
    auto const& gun = fixture.data("ak47");
    CHECK(ticks == static_cast<int>(gun.bullet.life * 20) - 1);
    // A straight shot with no gravity keeps its direction.
    CHECK(projectile.motion().vel.z > 0);
    CHECK(projectile.position().z > 0);
}

TEST_CASE("A bullet damages the nearest entity in its path") {
    Fixture fixture;
    auto const& gun = fixture.data("ak47");
    auto projectile = fixture.fire("ak47", { 0, 1.6, 0 }, { 0, 0, 1 });

    WorldSample world;
    world.entities.push_back(target(2, { 0, 0, 20 }, 20));
    world.entities.push_back(target(3, { 0, 0, 5 }, 5));

    BallisticResult hit;
    for (int i = 0; i < 200 && projectile.alive(); ++i) {
        hit = projectile.step(world);
        if (hit.kind == BallisticResult::Kind::HitEntity) break;
    }
    REQUIRE(hit.kind == BallisticResult::Kind::HitEntity);
    REQUIRE(hit.entity.has_value());
    CHECK(hit.entity->id == 3);
    CHECK(hit.entity->distance > 4);
    CHECK(hit.entity->distance < 6);
    bool dealsDamage = hit.entity->normalDamage > 0;
    if (!dealsDamage) dealsDamage = hit.entity->armourPiercing > 0;
    CHECK(dealsDamage);
    CHECK_FALSE(projectile.alive()); // one pierce, one hit
}

TEST_CASE("Damage falls off with distance according to the gun's table") {
    Fixture fixture;
    auto const& gun = fixture.data("ak47");
    auto const table = BulletDamage::from(gun, {});
    REQUIRE(table.table.size() >= 2);

    // First entry uses the effective range, later entries their own distance.
    auto const near = table.atDistance(std::max(0.0, static_cast<double>(table.effectiveRange) - 1));
    auto const far  = table.atDistance(static_cast<double>(table.table.back().distance) + 1);
    CHECK(near > far);

    auto projectileNear = fixture.fire("ak47", { 0, 1.6, 0 }, { 0, 0, 1 });
    auto projectileFar  = fixture.fire("ak47", { 0, 1.6, 0 }, { 0, 0, 1 });

    WorldSample nearWorld;
    nearWorld.entities.push_back(target(10, { 0, 0, 3 }, 3));
    WorldSample farWorld;
    farWorld.entities.push_back(target(11, { 0, 0, 40 }, 40));

    BallisticResult nearHit, farHit;
    for (int i = 0; i < 400 && projectileNear.alive(); ++i) {
        nearHit = projectileNear.step(nearWorld);
        if (nearHit.kind == BallisticResult::Kind::HitEntity) break;
    }
    for (int i = 0; i < 400 && projectileFar.alive(); ++i) {
        farHit = projectileFar.step(farWorld);
        if (farHit.kind == BallisticResult::Kind::HitEntity) break;
    }
    REQUIRE(nearHit.kind == BallisticResult::Kind::HitEntity);
    REQUIRE(farHit.kind == BallisticResult::Kind::HitEntity);
    CHECK(nearHit.entity->normalDamage > farHit.entity->normalDamage);
}

TEST_CASE("A hit near eye height is a headshot and multiplies the damage") {
    Fixture fixture;
    auto const& gun = fixture.data("ak47");

    auto const headDamage = BulletDamage::from(gun, {}).onHit(1.0, true).normal;
    auto const bodyDamage = BulletDamage::from(gun, {}).onHit(1.0, false).normal;
    if (std::abs(headDamage - bodyDamage) < 1e-6) return; // this gun has no headshot bonus

    auto projectile = fixture.fire("ak47", { 0, 1.65, 0 }, { 0, 0, 1 });
    WorldSample world;
    world.entities.push_back(target(1, { 0, 0, 4 }, 4));
    BallisticResult hit;
    for (int i = 0; i < 400 && projectile.alive(); ++i) {
        hit = projectile.step(world);
        if (hit.kind == BallisticResult::Kind::HitEntity) break;
    }
    REQUIRE(hit.kind == BallisticResult::Kind::HitEntity);
    CHECK(hit.entity->headshot);
    CHECK(std::abs(hit.entity->normalDamage - headDamage) < 1e-3);
}

TEST_CASE("A block in front of an entity takes the hit and stops the bullet") {
    Fixture fixture;
    auto projectile = fixture.fire("ak47", { 0, 1.6, 0 }, { 0, 0, 1 });

    WorldSample world;
    world.entities.push_back(target(5, { 0, 0, 8 }, 8));
    BlockHit wall;
    wall.point    = { 0, 1.6, 3 };
    wall.normal   = { 0, 0, -1 };
    wall.face     = 2;
    wall.distance = 3;
    world.block   = wall;

    auto result = projectile.step(world);
    CHECK(result.kind == BallisticResult::Kind::HitBlock);
    REQUIRE(result.block.has_value());
    CHECK(result.spawnHole);
    CHECK_FALSE(projectile.alive());
}

TEST_CASE("Pierce lets one bullet hit several entities") {
    Fixture fixture;
    auto const& gun = fixture.data("ak47");
    if (gun.bullet.pierce < 1) return;

    auto projectile = fixture.fire("ak47", { 0, 1.6, 0 }, { 0, 0, 1 });
    WorldSample world;
    world.entities.push_back(target(20, { 0, 0, 4 }, 4));
    world.entities.push_back(target(21, { 0, 0, 9 }, 9));

    std::vector<std::uint64_t> hitIds;
    for (int i = 0; i < 400; ++i) {
        auto result = projectile.step(world);
        if (result.kind == BallisticResult::Kind::HitEntity) {
            hitIds.push_back(result.entity->id);
            if (!projectile.alive()) break;
            continue;
        }
        if (!projectile.alive()) break;
    }
    // At least the first entity is hit; a pierce value above 1 also reaches the second.
    REQUIRE(!hitIds.empty());
    CHECK(hitIds.front() == 20);
    if (gun.bullet.pierce > 1) {
        CHECK(hitIds.size() == 2);
        CHECK(hitIds.back() == 21);
    }
}

TEST_CASE("Water drags the bullet and halves its acceleration") {
    auto bullet = tacz::pack::BulletData{};
    bullet.speed    = 10;
    bullet.friction = 0.01f;
    bullet.gravity  = 0.05f;

    auto dry = BallisticProjectile::spawn(bullet, {}, { 0, 0, 0 }, { 0, 0, 1 }, 1);
    auto wet = BallisticProjectile::spawn(bullet, {}, { 0, 0, 0 }, { 0, 0, 1 }, 1);

    WorldSample empty;
    for (int i = 0; i < 5; ++i) {
        dry.step(empty, false);
        wet.step(empty, true);
    }
    CHECK(glm::length(wet.velocity()) < glm::length(dry.velocity()));
    CHECK(wet.velocity().y > dry.velocity().y); // less gravity in water
}

TEST_CASE("An immune or already-hit entity is not hit twice") {
    Fixture fixture;
    auto projectile = fixture.fire("ak47", { 0, 1.6, 0 }, { 0, 0, 1 });

    WorldSample world;
    auto entity = target(30, { 0, 0, 4 }, 4);
    entity.immune = true;
    world.entities.push_back(entity);

    for (int i = 0; i < 400 && projectile.alive(); ++i) {
        auto result = projectile.step(world);
        CHECK(result.kind != BallisticResult::Kind::HitEntity);
        if (result.kind == BallisticResult::Kind::Expired) break;
    }
    CHECK_FALSE(projectile.alive());
}

#endif // TACZ_GUNPACK_DIR
