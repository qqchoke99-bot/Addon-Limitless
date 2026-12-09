// M5 — gun runtime tests.
//
// `GunRuntime` is the thin driver over the ported TaCZ rules: it owns the magazine,
// heat, reload timers and the trigger cooldown, and emits a `ShotEvent` for the
// engine layer to act on. These tests pin the behaviours a player notices first
// (click rate, burst count, reload timing, running dry, spread, recoil) against the
// real default gun pack, so a regression in any of the parity helpers shows up here
// rather than on the device.

#include <doctest/doctest.h>

#include <cmath>
#include <memory>
#include <optional>
#include <string>
#include <limits>
#include <vector>

#include "gun/GunRuntime.h"
#include "gun/ShootRules.h"
#include "pack/GunPackLoader.h"

#ifdef TACZ_GUNPACK_DIR

namespace {

using tacz::gun::GunRuntime;
using tacz::gun::PlayerGunContext;
using tacz::gun::ShotCheck;

struct Fixture {
    tacz::pack::GunPackRegistry                          registry;
    std::vector<std::unique_ptr<tacz::pack::PackSource>> sources;

    Fixture() {
        sources.push_back(tacz::pack::openFolderPack(std::filesystem::path{ TACZ_GUNPACK_DIR }));
        registry.load(std::move(sources), [](auto const&) {}, [](auto const&) {});
    }

    [[nodiscard]] tacz::pack::GunEntry const& gun(std::string const& path) {
        auto id = tacz::pack::ResourceId{ "tacz", path };
        auto it = registry.gun(id);
        REQUIRE(it != nullptr);
        return *it;
    }

    [[nodiscard]] GunRuntime make(std::string const& path, std::uint64_t seed = 7) {
        auto const& entry = gun(path);
        GunRuntime runtime(entry.data, tacz::gun::identityFor(entry.id));
        runtime.seedRng(seed);
        return runtime;
    }
};

std::optional<tacz::gun::GunAmmo> fullSupply(tacz::gun::ReloadFeedRequest const& request) {
    auto plan = tacz::gun::planReloadFeed(request, std::numeric_limits<int>::max());
    return plan ? std::optional{plan->after} : std::nullopt;
}

PlayerGunContext triggerAt(int64_t nowMs) {
    PlayerGunContext context;
    context.nowMs = nowMs;
    return context;
}

} // namespace

TEST_CASE("heat spread follows original shooter multiplier even below one") {
    tacz::pack::GunData data;
    data.fireModes = {tacz::pack::FireMode::Semi};
    data.inaccuracy = std::map<tacz::pack::InaccuracyType, float>{{tacz::pack::InaccuracyType::Stand, 4.f}};
    data.heat = tacz::pack::GunHeatData{};
    data.heat->minInaccuracy = 0.5f;
    data.heat->maxInaccuracy = 1.f;
    GunRuntime runtime(data, tacz::gun::identityFor({"tacz", "test"}));
    auto event = runtime.tryShoot({0, 0, 0}, {0, 0, 1}, triggerAt(0));
    REQUIRE(event.fired);
    CHECK(event.inaccuracy == doctest::Approx(2.f));
}

TEST_CASE("A magazine gun fires until the magazine is empty") {
    Fixture fixture;
    auto runtime = fixture.make("ak47");
    auto const capacity = fixture.gun("ak47").data.ammoAmount;
    REQUIRE(capacity > 0);

    int shots = 0;
    int64_t now = 0;
    while (shots < capacity + 10) {
        auto event = runtime.tryShoot({ 0, 0, 0 }, { 0, 0, 1 }, triggerAt(now));
        if (!event.fired) break;
        ++shots;
        // Step past the cooldown.
        now += event.cooldownMs + 1;
    }
    // A closed-bolt gun chambers the round that was already in the barrel, so a full
    // magazine yields one extra shot (TACZ prepareShot).
    auto const bolt = fixture.gun("ak47").data.bolt.value_or(tacz::pack::Bolt::OpenBolt);
    auto const chambered = bolt != tacz::pack::Bolt::OpenBolt ? 1 : 0;
    CHECK(shots == capacity + chambered);
    CHECK(runtime.ammo().magazine == 0);
    CHECK(runtime.tryShoot({ 0, 0, 0 }, { 0, 0, 1 }, triggerAt(now)).check == ShotCheck::NoAmmo);
}

TEST_CASE("The trigger cannot be pulled faster than the gun's rpm") {
    Fixture fixture;
    auto runtime = fixture.make("ak47");
    auto const& data = fixture.gun("ak47").data;

    auto first = runtime.tryShoot({ 0, 0, 0 }, { 0, 0, 1 }, triggerAt(0));
    REQUIRE(first.fired);
    REQUIRE(first.cooldownMs > 0);

    auto early = runtime.tryShoot({ 0, 0, 0 }, { 0, 0, 1 }, triggerAt(first.cooldownMs - 1));
    CHECK_FALSE(early.fired);
    CHECK(early.cooldownMs > 0);

    auto onTime = runtime.tryShoot({ 0, 0, 0 }, { 0, 0, 1 }, triggerAt(first.cooldownMs));
    CHECK(onTime.fired);

    // 60_000 / rpm, as gun::triggerIntervalMs computes it.
    auto const expected = tacz::gun::triggerIntervalMs(data, runtime.fireMode());
    CHECK(first.cooldownMs == expected);
}

TEST_CASE("Fire mode cycling walks the gun's own mode list and wraps") {
    Fixture fixture;
    auto runtime = fixture.make("ak47");
    auto const& modes = fixture.gun("ak47").data.fireModes;
    REQUIRE(modes.size() >= 2);

    // The list may hold unset entries (TACZ FireMode.UNKNOWN); cycling walks it and
    // wraps, so compare against the same walk done with the parity helper.
    auto current = modes.front();
    std::vector<tacz::pack::FireMode> expected;
    for (size_t i = 0; i < modes.size(); ++i) {
        current = tacz::gun::nextFireMode(modes, current);
        expected.push_back(current.value_or(tacz::pack::FireMode::Semi));
    }
    std::vector<tacz::pack::FireMode> seen;
    for (size_t i = 0; i < modes.size(); ++i) {
        seen.push_back(runtime.cycleFireMode());
    }
    CHECK(seen == expected);
    CHECK(runtime.fireMode() == current);
}

TEST_CASE("Reloading refills the magazine after the pack's reload time") {
    Fixture fixture;
    auto runtime = fixture.make("ak47");
    auto const& data = fixture.gun("ak47").data;

    // Spend the whole magazine.
    int64_t now = 0;
    for (int i = 0; i < data.ammoAmount + 2; ++i) {
        auto event = runtime.tryShoot({ 0, 0, 0 }, { 0, 0, 1 }, triggerAt(now));
        if (!event.fired) break;
        now += event.cooldownMs + 1;
    }
    REQUIRE(runtime.ammo().magazine == 0);

    REQUIRE(runtime.startReload(now));
    CHECK(tacz::gun::isReloadingEmpty(runtime.reload().type));

    auto const feedMs = static_cast<int64_t>(data.reload.feed.empty * 1000.f);
    auto const emptyMs = static_cast<int64_t>(data.reload.cooldown.empty * 1000.f);
    REQUIRE(feedMs < emptyMs);
    CHECK_FALSE(runtime.tick(now + feedMs - 1));
    CHECK(runtime.ammo().magazine == 0);
    CHECK_FALSE(runtime.tick(now + feedMs, false, fullSupply));
    CHECK(runtime.ammo().magazine == data.ammoAmount - 1);
    CHECK(runtime.ammo().barrel);
    CHECK_FALSE(runtime.tick(now + emptyMs - 1));
    CHECK(runtime.tick(now + emptyMs));
    CHECK(runtime.ammo().magazine == data.ammoAmount - 1);
    CHECK_FALSE(tacz::gun::isReloading(runtime.reload().type));
}

TEST_CASE("Shooting is blocked while reloading") {
    Fixture fixture;
    auto runtime = fixture.make("ak47");
    // A reload only starts when the magazine is not already full.
    auto first = runtime.tryShoot({ 0, 0, 0 }, { 0, 0, 1 }, triggerAt(0));
    REQUIRE(first.fired);
    REQUIRE(runtime.startReload(first.cooldownMs + 1));
    auto event = runtime.tryShoot({ 0, 0, 0 }, { 0, 0, 1 }, triggerAt(10));
    CHECK_FALSE(event.fired);
    CHECK(event.check == ShotCheck::NoAmmo);
}

TEST_CASE("Recoil and spread are produced for every shot") {
    Fixture fixture;
    auto runtime = fixture.make("ak47");
    auto event = runtime.tryShoot({ 0, 0, 0 }, { 0, 0, 1 }, triggerAt(0));
    REQUIRE(event.fired);
    REQUIRE(event.projectiles.size() == 1);
    CHECK(event.inaccuracy > 0);

    // The velocity is the look direction scaled by speed/20, jittered by the spread.
    auto const& data = fixture.gun("ak47").data;
    auto const speed = tacz::gun::bulletSpeedPerTick(data, runtime.fireMode());
    auto const len = glm::length(event.projectiles.front().velocity);
    CHECK(len > 0);
    CHECK(len <= speed * (1.0 + 0.0172275 * event.inaccuracy * 2));
    bool recoils = event.recoilPitch != 0;
    if (!recoils) recoils = event.recoilYaw != 0;
    CHECK(recoils);
}

TEST_CASE("A shotgun fires one projectile per pellet") {
    Fixture fixture;
    // The default pack's pump shotgun is the densest pellet gun.
    auto runtime = fixture.make("m870");
    auto const& data = fixture.gun("m870").data;
    auto event = runtime.tryShoot({ 0, 0, 0 }, { 0, 0, 1 }, triggerAt(0));
    REQUIRE(event.fired);
    CHECK(event.projectiles.size() == static_cast<size_t>(std::max(data.bullet.bulletAmount, 1)));
    for (size_t i = 0; i < event.projectiles.size(); ++i) {
        CHECK(event.projectiles[i].pelletIndex == static_cast<int>(i));
        // Every pellet carries the same damage table, scaled by 1/pellets.
        auto const expectedPellet = 1.0f / static_cast<float>(event.projectiles.size());
        CHECK(event.projectiles[i].damage.pelletModifier == doctest::Approx(expectedPellet));
    }
}

TEST_CASE("Ammo, heat and fire mode survive a save/restore round trip") {
    Fixture fixture;
    auto runtime = fixture.make("ak47");
    runtime.tryShoot({ 0, 0, 0 }, { 0, 0, 1 }, triggerAt(0));
    runtime.cycleFireMode();
    auto const magazine = runtime.ammo().magazine;
    auto const mode     = runtime.fireMode();

    auto saved = runtime.saveState();
    auto other = fixture.make("ak47");
    REQUIRE(other.restoreState(saved));
    CHECK(other.ammo().magazine == magazine);
    CHECK(other.fireMode() == mode);

    // Restoring garbage must not throw or corrupt the state.
    CHECK(other.restoreState(nlohmann::json{ "not an object" }) == false);
    CHECK(other.ammo().magazine == magazine);
}

TEST_CASE("An extended magazine raises the capacity") {
    Fixture fixture;
    auto runtime = fixture.make("ak47");
    auto const base = fixture.gun("ak47").data.ammoAmount;
    auto const& mags = fixture.gun("ak47").data.extendedMagAmmoAmount;
    if (!mags || mags->empty()) return;

    runtime.setExtendedMagLevel(1);
    runtime.cancelReload();
    // Drain, reload, and expect the level-1 capacity.
    int64_t now = 0;
    for (int i = 0; i < base + 4; ++i) {
        auto event = runtime.tryShoot({ 0, 0, 0 }, { 0, 0, 1 }, triggerAt(now));
        if (!event.fired) break;
        now += event.cooldownMs + 1;
    }
    REQUIRE(runtime.ammo().magazine < (*mags)[0]);
    REQUIRE(runtime.startReload(now));
    auto const& data = fixture.gun("ak47").data;
    auto const total = static_cast<int64_t>(data.reload.cooldown.empty * 1000.f);
    runtime.tick(now + total, false, fullSupply);
    CHECK(runtime.ammo().magazine == (*mags)[0] - 1);
    CHECK(runtime.ammo().magazine > base);
}

TEST_CASE("An overheated gun refuses to fire") {
    Fixture fixture;
    // Only guns with a heat block can overheat.
    auto const& data = fixture.gun("ak47").data;
    if (!data.heat) return;

    auto runtime = fixture.make("ak47");
    int64_t now = 0;
    for (int i = 0; i < 10000 && !runtime.heat().locked; ++i) {
        auto event = runtime.tryShoot({ 0, 0, 0 }, { 0, 0, 1 }, triggerAt(now));
        // Reload whenever the magazine runs out so the gun can keep heating.
        if (!event.fired) {
            if (runtime.ammo().magazine == 0) {
                runtime.startReload(now);
                runtime.tick(now + 60'000, false, fullSupply);
                now += 60'001;
                continue;
            }
            return;
        }
        now += event.cooldownMs + 1;
    }
    if (!runtime.heat().locked) return; // this gun's heat block never locks
    auto event = runtime.tryShoot({ 0, 0, 0 }, { 0, 0, 1 }, triggerAt(now));
    CHECK_FALSE(event.fired);
    CHECK(event.overheated);
}

TEST_CASE("scheduled burst rounds keep trigger cooldown and prepared inaccuracy") {
    Fixture fixture;
    auto const& entry = fixture.gun("b93r");
    auto data = entry.data;
    data.heat = tacz::pack::GunHeatData{};
    data.heat->max = 1;
    data.heat->perShot = 1;
    GunRuntime runtime(data, tacz::gun::identityFor(entry.id));
    auto first = runtime.tryShoot({0,0,0}, {0,0,1}, triggerAt(0));
    REQUIRE(first.fired);
    CHECK(first.overheated);
    auto next = runtime.tryBurstFollowUp({0,0,0}, {0,0,1}, triggerAt(100), first.inaccuracy);
    CHECK(next.fired); // a burst already accepted continues even if the first round locked heat
    CHECK(next.inaccuracy == first.inaccuracy);
    auto nextTrigger = runtime.tryShoot({0,0,0}, {0,0,1}, triggerAt(200));
    CHECK_FALSE(nextTrigger.fired);
    CHECK(nextTrigger.overheated);
    runtime.setFireMode(tacz::pack::FireMode::Semi);
    CHECK_FALSE(runtime.tryBurstFollowUp({0,0,0}, {0,0,1}, triggerAt(300), 1).fired);
}

TEST_CASE("reload feeds at its first boundary and preserves a tactical chamber") {
    Fixture fixture;
    auto const& entry = fixture.gun("ak47");
    auto data = entry.data;
    data.reload.feed.tactical = 1.f;
    data.reload.cooldown.tactical = 2.f;
    GunRuntime runtime(data, tacz::gun::identityFor(entry.id));
    REQUIRE(runtime.restoreState({{"magazine", 2}, {"chambered", true}}));
    REQUIRE(runtime.startReload(0));
    CHECK_FALSE(runtime.tick(999));
    CHECK(runtime.ammo().magazine == 2);
    CHECK_FALSE(runtime.tick(1000, false, fullSupply));
    CHECK(runtime.ammo().magazine == data.ammoAmount);
    CHECK(runtime.ammo().barrel);
    CHECK_FALSE(runtime.tick(1999));
    CHECK(runtime.tick(2000));
}

TEST_CASE("an open-bolt empty reload does not invent a chambered round") {
    Fixture fixture;
    auto const& entry = fixture.gun("ak47");
    auto data = entry.data;
    data.bolt = tacz::pack::Bolt::OpenBolt;
    data.reload.feed.empty = 1.f;
    data.reload.cooldown.empty = .5f; // malformed ordering still cannot finish before feeding
    GunRuntime runtime(data, tacz::gun::identityFor(entry.id));
    REQUIRE(runtime.restoreState({{"magazine", 0}, {"chambered", false}}));
    REQUIRE(runtime.startReload(0));
    CHECK_FALSE(runtime.tick(999));
    CHECK(runtime.tick(1000, false, fullSupply));
    CHECK(runtime.ammo().magazine == data.ammoAmount);
    CHECK_FALSE(runtime.ammo().barrel);
}

TEST_CASE("burst follow-ups do not restart the trigger cooldown") {
    Fixture fixture;
    auto runtime = fixture.make("b93r");
    auto first = runtime.tryShoot({0,0,0}, {0,0,1}, triggerAt(0));
    REQUIRE(first.fired);
    auto follow = runtime.tryBurstFollowUp({0,0,0}, {0,0,1}, triggerAt(67), first.inaccuracy);
    REQUIRE(follow.fired);
    CHECK_FALSE(runtime.tryShoot({0,0,0}, {0,0,1}, triggerAt(first.cooldownMs - 1)).fired);
    CHECK(runtime.tryShoot({0,0,0}, {0,0,1}, triggerAt(first.cooldownMs)).fired);
}

TEST_CASE("huge reload durations saturate without integer overflow") {
    Fixture fixture;
    auto const& entry = fixture.gun("ak47");
    auto data = entry.data;
    data.reload.feed.empty = std::numeric_limits<float>::max();
    data.reload.cooldown.empty = std::numeric_limits<float>::max();
    GunRuntime runtime(data, tacz::gun::identityFor(entry.id));
    REQUIRE(runtime.restoreState({{"magazine", 0}, {"chambered", false}}));
    REQUIRE(runtime.startReload(100));
    CHECK(runtime.reloadRemainingMs() > 0);
    CHECK_FALSE(runtime.tick(101));
    CHECK(runtime.ammo().magazine == 0);
}

TEST_CASE("runtime heat uses draw time and the default TACZ cooling rule") {
    Fixture fixture;
    auto const& entry = fixture.gun("ak47");
    auto data = entry.data;
    data.heat = tacz::pack::GunHeatData{};
    data.heat->coolingDelay = 1000;
    data.heat->coolingMultiplier = 10;
    GunRuntime runtime(data, tacz::gun::identityFor(entry.id));
    REQUIRE(runtime.restoreState({{"heat", 10.0}, {"heat_locked", false}}));
    runtime.tick(50000);
    CHECK(runtime.heat().amount == doctest::Approx(10));
    runtime.tick(50999);
    CHECK(runtime.heat().amount == doctest::Approx(10));
    runtime.tick(51000);
    CHECK(runtime.heat().amount == doctest::Approx(9));
    runtime.tick(51050);
    CHECK(runtime.heat().amount == doctest::Approx(7.95));
}

TEST_CASE("runtime overheat cools after delay and unlocks only when empty") {
    Fixture fixture;
    auto const& entry = fixture.gun("ak47");
    auto data = entry.data;
    data.heat = tacz::pack::GunHeatData{};
    data.heat->overHeatTime = 3000;
    data.heat->coolingMultiplier = 10;
    GunRuntime runtime(data, tacz::gun::identityFor(entry.id));
    REQUIRE(runtime.restoreState({{"heat", 10.0}, {"heat_locked", true}}));
    runtime.tick(1000);
    runtime.tick(3999);
    CHECK(runtime.heat().amount == doctest::Approx(10));
    runtime.tick(4000);
    CHECK(runtime.heat().amount == doctest::Approx(7));
    CHECK(runtime.heat().locked);
    runtime.tick(5000);
    CHECK(runtime.heat().amount == doctest::Approx(3));
    CHECK(runtime.heat().locked);
    runtime.tick(6000);
    CHECK(runtime.heat().amount == doctest::Approx(0));
    CHECK_FALSE(runtime.heat().locked);
}

TEST_CASE("burst follow-up heat does not reset the trigger cooling timestamp") {
    Fixture fixture;
    auto const& entry = fixture.gun("b93r");
    auto data = entry.data;
    data.heat = tacz::pack::GunHeatData{};
    data.heat->coolingDelay = 1000;
    data.heat->coolingMultiplier = 10;
    data.heat->perShot = 3;
    GunRuntime runtime(data, tacz::gun::identityFor(entry.id));
    auto first = runtime.tryShoot({0,0,0}, {0,0,1}, triggerAt(1000));
    REQUIRE(first.fired);
    auto second = runtime.tryBurstFollowUp({0,0,0}, {0,0,1}, triggerAt(1100), first.inaccuracy);
    REQUIRE(second.fired);
    CHECK(runtime.heat().amount == doctest::Approx(6));
    runtime.tick(2000);
    CHECK(runtime.heat().amount == doctest::Approx(5));
}

TEST_CASE("infinite reserve does not disable the reload action") {
    Fixture fixture;
    auto const& entry = fixture.gun("ak47");
    auto data = entry.data;
    data.reload.infinite = true;
    GunRuntime runtime(data, tacz::gun::identityFor(entry.id));
    REQUIRE(runtime.restoreState({{"magazine", 0}, {"chambered", false}}));
    REQUIRE(runtime.startReload(0));
    CHECK(runtime.tick(60000, false, fullSupply));
    CHECK(runtime.ammo().magazine == data.ammoAmount - 1);
    CHECK(runtime.ammo().barrel);
}

TEST_CASE("reload without an authoritative feed callback never invents ammunition") {
    Fixture fixture;
    auto const& entry = fixture.gun("ak47");
    auto data = entry.data;
    data.reload.infinite = true;
    GunRuntime runtime(data, tacz::gun::identityFor(entry.id));
    REQUIRE(runtime.restoreState({{"magazine", 0}, {"chambered", false}}));
    REQUIRE(runtime.startReload(0));
    CHECK(runtime.tick(60000));
    CHECK(runtime.ammo().magazine == 0);
    CHECK_FALSE(runtime.ammo().barrel);
}

TEST_CASE("inventory runtime requires reserve authority and never fires from a fake magazine") {
    Fixture fixture;
    auto runtime = fixture.make("minigun");
    REQUIRE(runtime.restoreState({{"magazine", 500}, {"chambered", true}}));
    auto shot = runtime.tryShoot({0,0,0}, {0,0,1}, triggerAt(0));
    CHECK_FALSE(shot.fired);
    CHECK(shot.check == ShotCheck::NoAmmo);
    CHECK(runtime.ammo().magazine == 500);
    int reserve = 2;
    auto commit = [&](tacz::gun::InventoryShotRequest const& request) {
        auto plan = tacz::gun::planInventoryShot(request, reserve);
        if (plan) reserve -= plan->reserveConsumed;
        return plan;
    };
    shot = runtime.tryShoot({0,0,0}, {0,0,1}, triggerAt(0), commit);
    REQUIRE(shot.fired);
    CHECK(reserve == 1);
    CHECK(runtime.ammo().magazine == 500);
    shot = runtime.tryShoot({0,0,0}, {0,0,1}, triggerAt(0), commit);
    CHECK_FALSE(shot.fired);
    CHECK(reserve == 1); // cooldown does not consume
    shot = runtime.tryShoot({0,0,0}, {0,0,1}, triggerAt(1000), commit);
    REQUIRE(shot.fired);
    CHECK(reserve == 0);
    shot = runtime.tryShoot({0,0,0}, {0,0,1}, triggerAt(2000), commit);
    CHECK_FALSE(shot.fired);
    CHECK(shot.check == ShotCheck::NoAmmo);
}

#endif // TACZ_GUNPACK_DIR
