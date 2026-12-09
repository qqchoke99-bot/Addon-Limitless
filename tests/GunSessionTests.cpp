// End-to-end tests for the per-tick gun session, with a fake engine.
//
// `GunSession` is what `ClientInstance::update` calls every tick. Everything that needs
// engine data goes through `EnginePort`, so a fake port lets the whole loop — trigger,
// ammunition, projectiles, hits, reload — run on the host against the real default pack.
// What the device still has to supply is exactly what `FakePort` fakes here: the held
// item, eye/look, block clip, nearby entities, and the four effects.

#include <doctest/doctest.h>

#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "android/GunSession.h"
#include "pack/GunPackLoader.h"

#ifdef TACZ_GUNPACK_DIR

namespace {

using tacz::android::EnginePort;
using tacz::android::GunSession;
using tacz::android::SessionInput;
namespace gun = tacz::gun;

struct FakePort final : EnginePort {
    std::optional<tacz::pack::ResourceId> held;
    nlohmann::json                        nbt = nlohmann::json::object();
    std::optional<std::uint64_t>           slot;
    bool                                   attachmentSnapshotsSupported = false;
    std::optional<gun::InstalledAttachments> attachmentSnapshot;
    int                                    reserve = 10000;
    bool                                   rejectReload = false;
    bool                                   mutateOnReject = false;
    bool                                   rejectInventory = false;
    int                                    stores = 0;
    glm::dvec3                            eye { 0, 1.6, 0 };
    glm::dvec3                            look { 0, 0, 1 };
    std::vector<gun::CandidateEntity>     entities;
    std::optional<gun::BlockHit>          block;
    double                                blockDistance = 0;

    int spawned = 0;
    int damaged = 0;
    int blockClips = 0;
    int holes   = 0;
    int sounds  = 0;
    std::string lastSound;
    float lastPitch = 0;
    float lastYaw   = 0;
    std::vector<std::string> messages;
    std::vector<gun::EntityHit> hits;

    std::optional<tacz::pack::ResourceId> heldGun() override { return held; }
    std::optional<std::uint64_t> heldGunSlot() override { return slot; }
    bool supportsAttachmentSnapshots() const override { return attachmentSnapshotsSupported; }
    std::optional<gun::InstalledAttachments> heldGunAttachments() override { return attachmentSnapshot; }
    nlohmann::json heldGunNbt() override { return nbt; }
    void storeHeldGunNbt(nlohmann::json const& value) override { ++stores; nbt = value; }
    std::optional<gun::GunAmmo> commitReloadFeed(gun::ReloadFeedRequest const& request) override {
        if (rejectReload) {
            if (mutateOnReject) nbt["owner"] = "external change";
            return std::nullopt;
        }
        if (!held || request.identity.id != *held) return std::nullopt;
        auto plan = gun::planReloadFeed(request, reserve);
        if (!plan) return std::nullopt;
        reserve -= plan->reserveConsumed;
        nbt["magazine"] = plan->after.magazine;
        nbt["chambered"] = plan->after.barrel;
        return plan->after;
    }

    std::optional<gun::InventoryShotPlan> commitInventoryShot(gun::InventoryShotRequest const& request) override {
        if (rejectInventory) { nbt["owner"] = "external change"; return std::nullopt; }
        if (!held || request.identity.id != *held) return std::nullopt;
        auto plan = gun::planInventoryShot(request, reserve);
        if (plan && plan->check == gun::ShotCheck::Ok) {
            reserve -= plan->reserveConsumed;
            nbt["magazine"] = plan->after.magazine;
            nbt["chambered"] = plan->after.barrel;
            nbt["transaction_metadata"] = "preserved";
        }
        return plan;
    }

    glm::dvec3 eyePosition() override { return eye; }
    glm::dvec3 lookDirection() override { return look; }
    std::uint64_t localPlayerId() override { return 42; }

    std::optional<gun::BlockHit> clipBlocks(glm::dvec3 from, glm::dvec3 to) override {
        ++blockClips;
        if (!block) return std::nullopt;
        if (glm::length(block->point - from) > glm::length(to - from)) return std::nullopt;
        return block;
    }
    std::vector<gun::CandidateEntity> entitiesAlong(glm::dvec3, glm::dvec3) override {
        // The engine does the broad phase; the fake hands every candidate over and lets
        // the bullet resolve the exact nearest hit along its segment.
        return entities;
    }

    void spawnProjectile(gun::ProjectileSpec const&, std::uint64_t) override { ++spawned; }
    void damageEntity(gun::EntityHit const& hit, std::uint64_t) override {
        ++damaged;
        hits.push_back(hit);
    }
    void spawnHole(gun::BlockHit const&) override { ++holes; }
    void playSound(std::string const& id, glm::dvec3) override { ++sounds; lastSound = id; }
    void applyRecoil(float pitch, float yaw) override { lastPitch = pitch; lastYaw = yaw; }
    void showMessage(std::string const& text) override { messages.push_back(text); }
};

struct Fixture {
    tacz::pack::GunPackRegistry                          registry;
    std::vector<std::unique_ptr<tacz::pack::PackSource>> sources;
    FakePort                                            port;

    Fixture() {
        sources.push_back(tacz::pack::openFolderPack(std::filesystem::path{ TACZ_GUNPACK_DIR }));
        registry.load(std::move(sources), [](auto const&) {}, [](auto const&) {});
        port.held = tacz::pack::ResourceId{ "tacz", "ak47" };
    }

    [[nodiscard]] SessionInput idle() const { return {}; }
    [[nodiscard]] SessionInput trigger() const {
        SessionInput input;
        input.triggerHeld = true;
        return input;
    }
};

gun::CandidateEntity wallAt(double z) {
    gun::CandidateEntity entity;
    entity.id       = 7;
    entity.position = { 0, 0, z };
    entity.boxMin   = { -0.4, 0, z - 0.4 };
    entity.boxMax   = { 0.4, 1.8, z + 0.4 };
    entity.height   = 1.8f;
    entity.isPlayer = true;
    return entity;
}

} // namespace

TEST_CASE("A held gun is bound on the first tick") {
    Fixture fixture;
    GunSession session(fixture.port, fixture.registry);
    auto report = session.tick(0, fixture.idle());
    REQUIRE(session.runtime() != nullptr);
    CHECK(session.runtime()->holding());
    CHECK(report.note.find("holding") != std::string::npos);
    CHECK_FALSE(report.fired);
}

TEST_CASE("required attachment snapshots fail closed on every unavailable tick") {
    Fixture fixture;
    fixture.port.attachmentSnapshotsSupported = true;
    GunSession session(fixture.port, fixture.registry);
    auto first = session.tick(0, fixture.trigger());
    CHECK_FALSE(first.fired);
    CHECK(fixture.port.stores == 0);
    CHECK_FALSE(session.runtime());
    auto second = session.tick(100, fixture.trigger());
    CHECK_FALSE(second.fired);
    CHECK(fixture.port.stores == 0);
    fixture.port.attachmentSnapshot = gun::InstalledAttachments{};
    auto third = session.tick(200, fixture.trigger());
    CHECK(third.fired);
    fixture.port.attachmentSnapshot.reset();
    auto unavailable = session.tick(400, fixture.trigger());
    CHECK_FALSE(unavailable.fired);
    CHECK_FALSE(session.runtime());
}

TEST_CASE("Holding the trigger fires at the gun's rate and skips cooldown ticks") {
    Fixture fixture;
    GunSession session(fixture.port, fixture.registry);
    session.tick(0, fixture.idle());
    REQUIRE(session.runtime() != nullptr);
    auto const capacity = session.runtime()->data().ammoAmount;

    int fired = 0;
    int64_t now = 0;
    // A held trigger over the first second: 60000/rpm shots, not one per tick.
    for (int tick = 0; tick < 20; ++tick) {
        auto report = session.tick(now, fixture.trigger());
        if (report.fired) ++fired;
        now += 50; // 20 ticks per second
    }
    auto const& data = session.runtime()->data();
    auto const rpm = gun::roundsPerMinute(data, session.runtime()->fireMode());
    CHECK(fired > 0);
    CHECK(fired <= (rpm / 20) + 1);
    CHECK(fired < 20);
    (void)capacity;
}

TEST_CASE("Firing spawns a projectile and the camera takes the recoil") {
    Fixture fixture;
    GunSession session(fixture.port, fixture.registry);
    session.tick(0, fixture.idle());

    auto report = session.tick(50, fixture.trigger());
    REQUIRE(report.fired);
    CHECK(report.projectilesSpawned == 1);
    CHECK(fixture.port.sounds == 1);
    CHECK(fixture.port.lastSound == "tacz:ak47/ak47_shoot");
    CHECK(session.liveProjectiles() == 1);
    bool recoiled = fixture.port.lastPitch != 0;
    if (!recoiled) recoiled = fixture.port.lastYaw != 0;
    CHECK(recoiled);

    // The state is written back so the gun keeps its rounds.
    REQUIRE(fixture.port.nbt.contains("magazine"));
    CHECK(fixture.port.nbt.at("magazine").get<int>() < session.runtime()->data().ammoAmount);
}

TEST_CASE("invalid projectile definitions are refused before firing") {
    Fixture fixture;
    auto* entry = const_cast<tacz::pack::GunEntry*>(fixture.registry.gun(*fixture.port.held));
    REQUIRE(entry != nullptr);
    auto original = entry->data.bullet;
    GunSession session(fixture.port, fixture.registry);
    entry->data.bullet.bulletAmount = 257;
    auto tooMany = session.tick(0, fixture.trigger());
    CHECK_FALSE(tooMany.fired);
    CHECK(tooMany.note.find("invalid projectile data") != std::string::npos);
    CHECK(session.runtime() == nullptr);
    CHECK(fixture.port.stores == 0);

    entry->data.bullet = original;
    entry->data.bullet.life = std::numeric_limits<float>::quiet_NaN();
    CHECK_FALSE(session.tick(50, fixture.trigger()).fired);
    CHECK(session.runtime() == nullptr);
    entry->data.bullet.life = 1e30f;
    CHECK_FALSE(session.tick(100, fixture.trigger()).fired);
    CHECK(session.runtime() == nullptr);
    entry->data.bullet = original;
    entry->data.bullet.speed = std::numeric_limits<float>::infinity();
    CHECK_FALSE(session.tick(150, fixture.trigger()).fired);
    CHECK(session.runtime() == nullptr);
    CHECK(fixture.port.blockClips == 0);
}

TEST_CASE("projectiles advance on a per-shot 20 Hz clock, not every client callback") {
    Fixture fixture;
    auto* entry = const_cast<tacz::pack::GunEntry*>(fixture.registry.gun(*fixture.port.held));
    REQUIRE(entry != nullptr);
    entry->data.bullet.life = 20;
    entry->data.bullet.bulletAmount = 1;
    GunSession session(fixture.port, fixture.registry);
    REQUIRE(session.tick(0, fixture.trigger()).fired);
    REQUIRE(fixture.port.blockClips == 1); // immediate first segment
    session.tick(10, fixture.idle());
    session.tick(49, fixture.idle());
    CHECK(fixture.port.blockClips == 1);
    session.tick(50, fixture.idle());
    CHECK(fixture.port.blockClips == 2);
    session.tick(75, fixture.idle());
    CHECK(fixture.port.blockClips == 2);
    session.tick(100, fixture.idle());
    CHECK(fixture.port.blockClips == 3);
}

TEST_CASE("projectile catch-up is bounded and a new round is not backdated") {
    Fixture fixture;
    auto* entry = const_cast<tacz::pack::GunEntry*>(fixture.registry.gun(*fixture.port.held));
    REQUIRE(entry != nullptr);
    entry->data.bullet.life = 20;
    entry->data.bullet.bulletAmount = 1;
    GunSession session(fixture.port, fixture.registry);
    REQUIRE(session.tick(0, fixture.trigger()).fired);
    REQUIRE(fixture.port.blockClips == 1);
    session.tick(1, fixture.idle()); // release before the next trigger
    auto late = session.tick(10000, fixture.trigger());
    REQUIRE(late.fired);
    CHECK(fixture.port.blockClips == 6); // old: 4, newly created: 1
    session.tick(10001, fixture.idle());
    CHECK(fixture.port.blockClips == 6); // excess historical time was dropped
    session.tick(10050, fixture.idle());
    CHECK(fixture.port.blockClips == 8); // both advance once
}

TEST_CASE("a backwards projectile clock resets rather than causing runaway catch-up") {
    Fixture fixture;
    auto* entry = const_cast<tacz::pack::GunEntry*>(fixture.registry.gun(*fixture.port.held));
    REQUIRE(entry != nullptr);
    entry->data.bullet.life = 20;
    entry->data.bullet.bulletAmount = 1;
    GunSession session(fixture.port, fixture.registry);
    REQUIRE(session.tick(1000, fixture.trigger()).fired);
    REQUIRE(fixture.port.blockClips == 1);
    session.tick(500, fixture.idle());
    CHECK(fixture.port.blockClips == 1);
    session.tick(549, fixture.idle());
    CHECK(fixture.port.blockClips == 1);
    session.tick(550, fixture.idle());
    CHECK(fixture.port.blockClips == 2);
}

TEST_CASE("A projectile that reaches an entity damages it exactly once") {
    Fixture fixture;
    // A bullet covers 25 blocks in its first tick, so a target inside that range is hit
    // on the same tick the shot is fired. It has to be there *before* the trigger.
    fixture.port.entities.push_back(wallAt(6));
    GunSession session(fixture.port, fixture.registry);
    session.tick(0, fixture.idle());
    auto report = session.tick(50, fixture.trigger());
    REQUIRE(report.fired);

    int64_t now = 100;
    for (int i = 0; i < 200 && session.liveProjectiles() > 0; ++i) {
        session.tick(now, fixture.idle());
        now += 50;
    }
    CHECK(fixture.port.damaged == 1);
    CHECK(session.liveProjectiles() == 0);
    REQUIRE_FALSE(fixture.port.hits.empty());
    CHECK(fixture.port.hits.front().normalDamage > 0);
}

TEST_CASE("A wall in front of the shooter stops the bullet and leaves a hole") {
    Fixture fixture;
    gun::BlockHit wall;
    wall.point = { 0, 1.6, 2 };
    wall.face  = 2;
    fixture.port.block = wall;
    GunSession session(fixture.port, fixture.registry);
    session.tick(0, fixture.idle());
    session.tick(50, fixture.trigger());
    session.tick(100, fixture.idle());

    CHECK(fixture.port.holes == 1);
    CHECK(fixture.port.damaged == 0);
    CHECK(session.liveProjectiles() == 0);
}

TEST_CASE("An empty magazine reloads and refills") {
    Fixture fixture;
    GunSession session(fixture.port, fixture.registry);
    session.tick(0, fixture.idle());
    REQUIRE(session.runtime() != nullptr);
    auto const capacity = session.runtime()->data().ammoAmount;

    // Drain it, including the chambered round a closed-bolt gun keeps ready, until the
    // runtime itself reports the gun as empty.
    int64_t now = 0;
    for (int i = 0; i < 400; ++i) {
        session.tick(now, fixture.trigger());
        now += 100;
        auto const& ammo = session.runtime()->ammo();
        auto const bolt = session.runtime()->data().bolt.value_or(tacz::pack::Bolt::OpenBolt);
        if (ammo.magazine <= 0 && (bolt == tacz::pack::Bolt::OpenBolt || !ammo.barrel)) break;
    }
    CHECK(session.runtime()->ammo().magazine == 0);
    // Auto-reload only runs when enabled and the trigger has been released.
    auto holding = fixture.trigger();
    holding.autoReload = true;
    CHECK_FALSE(session.tick(now, holding).startedReload);
    auto released = fixture.idle();
    released.autoReload = true;
    auto report = session.tick(now + 50, released);
    CHECK(report.startedReload);
    now += 10'000;
    auto after = session.tick(now, fixture.idle());
    CHECK(after.finishedReload);
    CHECK(session.runtime()->ammo().magazine == capacity - 1);
    CHECK(session.runtime()->ammo().barrel);
}

TEST_CASE("Putting the gun away clears the session but keeps the bullets flying") {
    Fixture fixture;
    GunSession session(fixture.port, fixture.registry);
    session.tick(0, fixture.idle());
    session.tick(50, fixture.trigger());
    REQUIRE(session.liveProjectiles() > 0);

    fixture.port.held.reset();
    auto report = session.tick(100, fixture.idle());
    CHECK(session.runtime() == nullptr);
    CHECK(report.note.find("put the gun away") != std::string::npos);
    // The projectile from the previous tick is still alive.
    CHECK(session.liveProjectiles() > 0);
}

TEST_CASE("A held item that is not a loaded gun does nothing") {
    Fixture fixture;
    fixture.port.held = tacz::pack::ResourceId{ "minecraft", "dirt" };
    GunSession session(fixture.port, fixture.registry);
    auto report = session.tick(0, fixture.trigger());
    CHECK(session.runtime() == nullptr);
    CHECK_FALSE(report.fired);
    CHECK(report.note.find("not a loaded gun") != std::string::npos);
}

TEST_CASE("The status line reports ammo, heat and reloading") {
    Fixture fixture;
    GunSession session(fixture.port, fixture.registry);
    session.tick(0, fixture.idle());
    session.tick(50, fixture.trigger());
    auto line = session.statusLine();
    CHECK(line.find("ak47") != std::string::npos);
    CHECK(line.find("mag ") != std::string::npos);
    CHECK(line.find("bullets 1") != std::string::npos);
}

TEST_CASE("semi-auto fires once per successful press, including a quick tap") {
    Fixture fixture;
    fixture.port.nbt["fire_mode"] = static_cast<int>(tacz::pack::FireMode::Semi);
    GunSession session(fixture.port, fixture.registry);
    session.tick(0, fixture.idle());
    REQUIRE(session.tick(50, fixture.trigger()).fired);
    CHECK_FALSE(session.tick(2000, fixture.trigger()).fired);
    auto tap = fixture.idle();
    tap.triggerPressed = true;
    tap.triggerReleased = true;
    CHECK(session.tick(4000, tap).fired);
    CHECK_FALSE(session.tick(4050, fixture.idle()).fired);
}

TEST_CASE("session preserves unrelated item metadata and applies external chamber changes") {
    Fixture fixture;
    fixture.port.nbt["custom"] = {{"owner", "alice"}, {"attachment", "scope"}};
    GunSession session(fixture.port, fixture.registry);
    session.tick(0, fixture.idle());
    CHECK(fixture.port.nbt.at("custom").at("attachment") == "scope");
    fixture.port.nbt["chambered"] = false; // magazine is deliberately unchanged
    session.tick(50, fixture.idle());
    CHECK_FALSE(session.runtime()->ammo().barrel);
    CHECK(fixture.port.nbt.at("custom").at("owner") == "alice");
}

TEST_CASE("switching from a gun to an unknown item clears the previous runtime") {
    Fixture fixture;
    GunSession session(fixture.port, fixture.registry);
    session.tick(0, fixture.idle());
    REQUIRE(session.runtime());
    fixture.port.held = tacz::pack::ResourceId{"minecraft", "dirt"};
    auto report = session.tick(50, fixture.trigger());
    CHECK(session.runtime() == nullptr);
    CHECK_FALSE(report.fired);
}

TEST_CASE("empty gun does not auto-reload when the setting is disabled") {
    Fixture fixture;
    fixture.port.nbt = {{"magazine", 0}, {"chambered", false}};
    GunSession session(fixture.port, fixture.registry);
    auto result = session.tick(0, fixture.idle());
    REQUIRE(session.runtime());
    CHECK_FALSE(result.startedReload);
    CHECK_FALSE(session.tick(1000, fixture.trigger()).startedReload);
    CHECK_FALSE(session.tick(2000, fixture.idle()).startedReload);
}

TEST_CASE("switching slots with the same gun id rebinds state and clears trigger latch") {
    Fixture fixture;
    fixture.port.slot = 0;
    fixture.port.nbt = {{"fire_mode", static_cast<int>(tacz::pack::FireMode::Semi)},
                        {"magazine", 8}, {"chambered", true}};
    GunSession session(fixture.port, fixture.registry);
    REQUIRE(session.tick(0, fixture.trigger()).fired);
    CHECK_FALSE(session.tick(1000, fixture.trigger()).fired);
    fixture.port.slot = 1;
    fixture.port.nbt = {{"fire_mode", static_cast<int>(tacz::pack::FireMode::Semi)},
                        {"magazine", 3}, {"chambered", true}, {"owner", "other stack"}};
    auto result = session.tick(2000, fixture.trigger());
    CHECK(result.fired);
    CHECK(fixture.port.nbt.at("magazine") == 2);
    CHECK(fixture.port.nbt.at("owner") == "other stack");
}

TEST_CASE("losing or acquiring a selected-slot token causes a conservative rebind") {
    Fixture fixture;
    GunSession session(fixture.port, fixture.registry);
    REQUIRE(session.tick(0, fixture.idle()).note.find("holding") != std::string::npos);
    fixture.port.slot = 3;
    CHECK(session.tick(50, fixture.idle()).note.find("holding") != std::string::npos);
    fixture.port.slot.reset();
    CHECK(session.tick(100, fixture.idle()).note.find("holding") != std::string::npos);
}

TEST_CASE("burst gun fires scheduled follow-up rounds after the trigger is released") {
    Fixture fixture;
    fixture.port.held = tacz::pack::ResourceId{"tacz", "b93r"};
    fixture.port.nbt = {{"magazine", 10}, {"chambered", true},
                        {"fire_mode", static_cast<int>(tacz::pack::FireMode::Burst)}};
    GunSession session(fixture.port, fixture.registry);
    auto first = session.tick(0, fixture.trigger());
    REQUIRE(first.fired);
    REQUIRE(session.runtime()->data().burst.count == 3);
    auto period = gun::burstShootIntervalMs(session.runtime()->data());
    REQUIRE(period > 0);
    CHECK_FALSE(session.tick(period, fixture.idle()).fired);
    auto second = session.tick(period + 1, fixture.idle());
    CHECK(second.fired);
    auto third = session.tick(period * 2 + 1, fixture.idle());
    CHECK(third.fired);
    CHECK(fixture.port.nbt["magazine"] == 7);
    CHECK(fixture.port.sounds == 3);
    CHECK_FALSE(session.tick(period * 3 + 1, fixture.idle()).fired);
}

TEST_CASE("a delayed tick catches up burst rounds and stops when ammo runs out") {
    Fixture fixture;
    fixture.port.held = tacz::pack::ResourceId{"tacz", "b93r"};
    fixture.port.nbt = {{"magazine", 1}, {"chambered", true},
                        {"fire_mode", static_cast<int>(tacz::pack::FireMode::Burst)}};
    GunSession session(fixture.port, fixture.registry);
    REQUIRE(session.tick(0, fixture.trigger()).fired);
    auto late = session.tick(1000, fixture.idle());
    CHECK(late.fired);
    CHECK(late.projectilesSpawned == 1);
    CHECK(fixture.port.sounds == 2);
    CHECK(fixture.port.nbt["magazine"] == 0);
    CHECK(fixture.port.nbt["chambered"] == false);
    CHECK_FALSE(session.tick(2000, fixture.idle()).fired);
}

TEST_CASE("late burst catch-up is bounded per tick and preserves pending rounds") {
    Fixture fixture;
    fixture.port.held = tacz::pack::ResourceId{"tacz", "b93r"};
    // The registry owns this non-const entry; change only this test fixture's pack.
    auto* entry = const_cast<tacz::pack::GunEntry*>(fixture.registry.gun(*fixture.port.held));
    REQUIRE(entry != nullptr);
    entry->data.burst.count = 10;
    fixture.port.nbt = {{"magazine", 20}, {"chambered", true},
                        {"fire_mode", static_cast<int>(tacz::pack::FireMode::Burst)}};
    GunSession session(fixture.port, fixture.registry);
    REQUIRE(session.tick(0, fixture.trigger()).fired);
    CHECK(fixture.port.sounds == 1);
    // Counts are rounds, not projectiles (some weapons fire multiple pellets).
    CHECK(session.tick(10000, fixture.idle()).fired);
    CHECK(fixture.port.sounds == 5);
    CHECK(session.tick(10001, fixture.idle()).fired);
    CHECK(fixture.port.sounds == 9);
    CHECK(session.tick(10002, fixture.idle()).fired);
    CHECK(fixture.port.sounds == 10);
    CHECK_FALSE(session.tick(10003, fixture.idle()).fired);
}

TEST_CASE("switching slots cancels a budget-limited burst backlog") {
    Fixture fixture;
    fixture.port.held = tacz::pack::ResourceId{"tacz", "b93r"};
    auto* entry = const_cast<tacz::pack::GunEntry*>(fixture.registry.gun(*fixture.port.held));
    REQUIRE(entry != nullptr);
    entry->data.burst.count = 10;
    fixture.port.slot = 1;
    fixture.port.nbt = {{"magazine", 20}, {"chambered", true},
                        {"fire_mode", static_cast<int>(tacz::pack::FireMode::Burst)}};
    GunSession session(fixture.port, fixture.registry);
    REQUIRE(session.tick(0, fixture.trigger()).fired);
    REQUIRE(session.tick(10000, fixture.idle()).fired);
    REQUIRE(fixture.port.sounds == 5);
    fixture.port.slot = 2;
    fixture.port.nbt = {{"magazine", 8}, {"chambered", true}};
    CHECK_FALSE(session.tick(10001, fixture.idle()).fired);
    CHECK(fixture.port.sounds == 5);
    CHECK(fixture.port.nbt["magazine"] == 8);
}

TEST_CASE("a gun or slot change cancels pending burst rounds") {
    Fixture fixture;
    fixture.port.held = tacz::pack::ResourceId{"tacz", "b93r"};
    fixture.port.slot = 1;
    GunSession session(fixture.port, fixture.registry);
    REQUIRE(session.tick(0, fixture.trigger()).fired);
    fixture.port.slot = 2;
    fixture.port.nbt = {{"magazine", 10}, {"chambered", true}};
    CHECK_FALSE(session.tick(1000, fixture.idle()).fired);
    CHECK(fixture.port.nbt["magazine"] == 10);
    REQUIRE(session.tick(2000, fixture.trigger()).fired);
    fixture.port.held.reset();
    CHECK_FALSE(session.tick(3000, fixture.idle()).fired);
    CHECK(fixture.port.sounds == 2);
}

TEST_CASE("pending burst rejects reload and mode changes until finished") {
    Fixture fixture;
    fixture.port.held = tacz::pack::ResourceId{"tacz", "b93r"};
    fixture.port.nbt = {{"magazine", 10}, {"chambered", true},
                        {"fire_mode", static_cast<int>(tacz::pack::FireMode::Burst)}};
    GunSession session(fixture.port, fixture.registry);
    REQUIRE(session.tick(0, fixture.trigger()).fired);
    auto actions = fixture.idle(); actions.reload = true; actions.fireSelect = true;
    auto result = session.tick(10, actions);
    CHECK_FALSE(result.startedReload);
    CHECK(session.runtime()->fireMode() == tacz::pack::FireMode::Burst);
    auto finish = session.tick(1000, fixture.idle());
    CHECK(finish.projectilesSpawned == 2);
    CHECK(session.tick(1050, actions).startedReload);
}

TEST_CASE("externally changing fire mode cancels pending burst rounds") {
    Fixture fixture;
    fixture.port.held = tacz::pack::ResourceId{"tacz", "b93r"};
    GunSession session(fixture.port, fixture.registry);
    REQUIRE(session.tick(0, fixture.trigger()).fired);
    fixture.port.nbt["fire_mode"] = static_cast<int>(tacz::pack::FireMode::Semi);
    CHECK_FALSE(session.tick(1000, fixture.idle()).fired);
    CHECK(fixture.port.sounds == 1);
}

TEST_CASE("continuous burst restarts after its trigger cooldown while held") {
    Fixture fixture;
    fixture.port.held = tacz::pack::ResourceId{"tacz", "scar_l"};
    fixture.port.nbt = {{"magazine", 20}, {"chambered", true},
                        {"fire_mode", static_cast<int>(tacz::pack::FireMode::Burst)}};
    GunSession session(fixture.port, fixture.registry);
    REQUIRE(session.tick(0, fixture.trigger()).fired);
    REQUIRE(session.runtime()->data().burst.continuousShoot);
    auto finish = session.tick(200, fixture.trigger());
    CHECK(finish.projectilesSpawned == 2);
    CHECK_FALSE(session.tick(400, fixture.trigger()).fired);
    CHECK(session.tick(500, fixture.trigger()).fired);
    CHECK(fixture.port.sounds == 4);
}

TEST_CASE("reload consumes only available reserve and does not fabricate rounds") {
    Fixture fixture;
    fixture.port.nbt = {{"magazine", 0}, {"chambered", false}};
    fixture.port.reserve = 3;
    GunSession session(fixture.port, fixture.registry);
    auto reload = fixture.idle(); reload.reload = true;
    REQUIRE(session.tick(0, reload).startedReload);
    CHECK(session.tick(10000, fixture.idle()).finishedReload);
    CHECK(fixture.port.reserve == 0);
    CHECK(fixture.port.nbt["magazine"] == 2);
    CHECK(fixture.port.nbt["chambered"] == true);
}

TEST_CASE("a rejected reload transaction leaves gun and reserve untouched") {
    Fixture fixture;
    fixture.port.nbt = {{"magazine", 0}, {"chambered", false}, {"owner", "unchanged"}};
    fixture.port.reserve = 10;
    fixture.port.rejectReload = true;
    fixture.port.mutateOnReject = true;
    GunSession session(fixture.port, fixture.registry);
    auto reload = fixture.idle(); reload.reload = true;
    REQUIRE(session.tick(0, reload).startedReload);
    auto const stores = fixture.port.stores;
    auto result = session.tick(10000, fixture.idle());
    CHECK_FALSE(result.finishedReload);
    CHECK(result.note == "reload transaction unavailable or rejected");
    CHECK(fixture.port.stores == stores);
    CHECK(fixture.port.reserve == 10);
    CHECK(fixture.port.nbt["magazine"] == 0);
    CHECK(fixture.port.nbt["chambered"] == false);
    CHECK(fixture.port.nbt["owner"] == "external change");
}

TEST_CASE("inventory-fed session consumes real fake reserve once per shot") {
    Fixture fixture;
    fixture.port.held = tacz::pack::ResourceId{"tacz", "minigun"};
    fixture.port.nbt = {{"magazine", 500}, {"chambered", true}, {"owner", "test"}};
    fixture.port.reserve = 1;
    GunSession session(fixture.port, fixture.registry);
    auto shot = session.tick(0, fixture.trigger());
    REQUIRE(shot.fired);
    CHECK(fixture.port.reserve == 0);
    CHECK(fixture.port.nbt["magazine"] == 500);
    CHECK(fixture.port.nbt["transaction_metadata"] == "preserved");
    shot = session.tick(1000, fixture.trigger());
    CHECK_FALSE(shot.fired);
    CHECK(fixture.port.reserve == 0);
}

TEST_CASE("rejected inventory transaction cannot fire or overwrite a replaced stack") {
    Fixture fixture;
    fixture.port.held = tacz::pack::ResourceId{"tacz", "minigun"};
    fixture.port.nbt = {{"magazine", 500}, {"chambered", true}, {"owner", "old"}};
    fixture.port.rejectInventory = true;
    GunSession session(fixture.port, fixture.registry);
    auto shot = session.tick(0, fixture.trigger());
    CHECK_FALSE(shot.fired);
    CHECK(shot.projectilesSpawned == 0);
    CHECK(fixture.port.stores == 0);
    CHECK(fixture.port.nbt["owner"] == "external change");
    CHECK(shot.note == "inventory shot transaction unavailable or rejected");
}

TEST_CASE("inventory-fed burst consumes each round and stops when reserve runs out") {
    Fixture fixture;
    fixture.port.held = tacz::pack::ResourceId{"tacz", "minigun"};
    fixture.port.nbt = {{"magazine", 500}, {"chambered", true},
                        {"fire_mode", static_cast<int>(tacz::pack::FireMode::Burst)}};
    fixture.port.reserve = 3;
    GunSession session(fixture.port, fixture.registry);
    REQUIRE(session.tick(0, fixture.trigger()).fired);
    auto result = session.tick(1000, fixture.idle());
    CHECK(result.fired);
    CHECK(result.projectilesSpawned == 2);
    CHECK(fixture.port.reserve == 0);
    CHECK(fixture.port.nbt["magazine"] == 500);
    CHECK(fixture.port.sounds == 3);
    CHECK_FALSE(session.tick(2000, fixture.idle()).fired);
}

TEST_CASE("stale inventory burst follow-up does not overwrite replacement") {
    Fixture fixture;
    fixture.port.held = tacz::pack::ResourceId{"tacz", "minigun"};
    fixture.port.nbt = {{"magazine", 500}, {"chambered", true}, {"owner", "old"},
                        {"fire_mode", static_cast<int>(tacz::pack::FireMode::Burst)}};
    fixture.port.reserve = 4;
    GunSession session(fixture.port, fixture.registry);
    REQUIRE(session.tick(0, fixture.trigger()).fired);
    auto stores = fixture.port.stores;
    fixture.port.rejectInventory = true;
    auto result = session.tick(1000, fixture.idle());
    CHECK_FALSE(result.fired);
    CHECK(result.projectilesSpawned == 0);
    CHECK(fixture.port.reserve == 3);
    CHECK(fixture.port.stores == stores);
    CHECK(fixture.port.nbt["owner"] == "external change");
    CHECK(result.note == "inventory shot transaction unavailable or rejected");
}

#endif // TACZ_GUNPACK_DIR
