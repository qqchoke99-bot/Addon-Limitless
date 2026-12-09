#include <doctest/doctest.h>

#include <limits>
#include <chrono>
#include <iostream>
#include <tuple>
#include <filesystem>
#include "lua/GunLogic.h"
#include "lua/NumericCoercion.h"
#include "pack/GunPackParser.h"
#include "gun/RecoilPush.h"
#include "debug/ScriptTaskDiagnostic.h"
#include "gun/TaskPump.h"

using namespace tacz;
namespace {
struct Source final : pack::PackSource {
    std::string label = "synthetic", script;
    std::string const& name() const override { return label; }
    std::vector<std::string> list(std::string_view prefix) const override {
        return prefix == "data/" ? std::vector<std::string>{"data/fixture/scripts/shoot.lua"} : std::vector<std::string>{};
    }
    std::optional<std::string> read(std::string_view path) const override {
        if (path == "gunpack.meta.json") return R"({"namespace":"fixture"})";
        if (path == "data/fixture/scripts/shoot.lua") return script;
        return {};
    }
};
struct Fixture {
    int64_t now = 1000, last = -1, previous = -1;
    bool alive = true;
    gun::HoldIdentity hold{1, 0, {"fixture", "gun"}};
    gun::GunAmmo ammo{20, true};
    gun::HeatState heat;
    pack::GunData data;
    pack::GunPackRegistry registry;
    std::vector<std::string> warnings;
    std::vector<std::string> diagnostics;
    std::vector<std::tuple<std::optional<pack::FireMode>, int, bool>> shots;
    std::vector<gun::RecoilPushMotion> pushes;
    glm::dvec3 velocity{1,2,3};
    std::unique_ptr<lua::GunLogic> logic;
    Fixture(std::string script = "return {}") {
        auto source = std::make_unique<Source>(); source->script = std::move(script);
        std::vector<std::unique_ptr<pack::PackSource>> sources; sources.push_back(std::move(source));
        registry.load(std::move(sources), [](auto const&) {}, [](auto const&) {});
        logic = std::make_unique<lua::GunLogic>(registry, [&](auto const& w) { warnings.push_back(w); }, [&] { return now; },
            [&](auto const& line) { diagnostics.push_back(line); });
        data.script = pack::ResourceId{"fixture", "shoot"};
        data.bolt = pack::Bolt::OpenBolt;
        data.burst.count = 3; data.burst.bpm = 600; data.burst.minInterval = .5;
    }
    lua::ScriptApi api(std::optional<pack::FireMode> mode = pack::FireMode::Semi) {
        lua::ScriptApi a; a.data = &data; a.gunId = hold.gunId; a.shooterKey = 1;
        a.ammo = ammo; a.maxAmmo = 20; a.fireMode = mode; a.heat = heat;
        auto identity = hold;
        auto detached = std::make_shared<gun::GunAmmo>(ammo);
        auto detachedHeat = std::make_shared<gun::HeatState>(heat);
        a.alive = [&] { return alive; };
        a.sameHold = [this, identity] { return hold == identity; };
        a.refresh = [this, identity, detached, detachedHeat](lua::ScriptApi& a) {
            if (hold == identity) *detached = ammo;
            a.ammo = *detached;
            if (hold == identity) *detachedHeat = heat;
            a.heat = *detachedHeat;
        };
        a.commit = [this, identity, detached, detachedHeat](lua::ScriptApi const& a) {
            *detached = a.ammo;
            if (hold == identity) ammo = a.ammo;
            *detachedHeat = a.heat;
            if (hold == identity) heat = a.heat;
        };
        a.prepareRound = [this, identity](lua::ScriptApi& a, bool consume) {
            auto bolt = a.bolt(); auto mode = a.fireMode; int bullets = a.data->bullet.bulletAmount;
            return [this, identity, bolt, mode, bullets, consume] {
                if (!alive || hold != identity) return false;
                if (consume && !gun::reduceAmmoOnce(bolt, ammo)) return false;
                if (data.heat) { auto heatApi=api(mode); if (!logic->handleShootHeat(heatApi)) return false; heatApi.commitView(); }
                if (auto push=gun::recoilPushMotion(data.recoilPush,{true,false,true},bullets,{0,0,1},velocity)) {
                    pushes.push_back(*push); velocity=push->velocity;
                }
                shots.emplace_back(mode, bullets, consume);
                logic->diagnosticShot(1); // synthetic projectile creation after all gates
                return true;
            };
        };
        a.wallClock = [&] { return now; };
        a.previousShot = [&] { return previous; };
        a.adjustShot = [&](int64_t alpha) { last = gun::addTime(last, alpha); };
        return a;
    }
    void shoot(std::optional<pack::FireMode> mode = pack::FireMode::Semi) { auto a = api(mode); logic->shoot(a); }
    void tick(int64_t ms) { now = ms; logic->tickTasks(1); }
};
}

TEST_CASE("Script task diagnostic is opt in and preserves nested context through captured API") {
    struct Reset { ~Reset() { debug::scripttaskdiag::enabled.store(false); } } reset;
    CHECK_FALSE(debug::scripttaskdiag::enabled.load());
    auto source=R"(return {shoot=function(a)
        a:cacheScriptData({spread=100})
        a:safeAsyncTask(function()
            a:shootOnce(false)
            a:safeAsyncTask(function() a:shootOnce(false); return false end,100,0,1)
            return false
        end,100,0,1)
    end})";
    Fixture off(source); off.shoot(); off.tick(1150); off.tick(1300);
    CHECK(off.shots.size()==2); CHECK(off.diagnostics.empty());
    debug::scripttaskdiag::enabled.store(true);
    Fixture on(source); on.logic->diagnosticPump(42); on.shoot(); on.tick(1150); on.tick(1300);
    CHECK(on.shots.size()==off.shots.size()); REQUIRE(on.diagnostics.size()==7);
    CHECK(on.diagnostics[0].find("[taskdiag] shoot shooter=1 gun=fixture:gun chain=")==0);
    CHECK(on.diagnostics[0].find("tick=42")!=std::string::npos);
    CHECK(on.diagnostics[0].find("pump_mode=2")!=std::string::npos);
    CHECK(on.diagnostics[1].find("task=1 parent=0 delay_ms=100 period_ms=0 cycles=1")!=std::string::npos);
    CHECK(on.diagnostics[2].find("task_fire")!=std::string::npos);
    CHECK(on.diagnostics[2].find("ticks=1")!=std::string::npos);
    CHECK(on.diagnostics[3].find("shoot_once")!=std::string::npos);
    CHECK(on.diagnostics[3].find("task=1")!=std::string::npos);
    CHECK(on.diagnostics[3].find("spread_idx=100")!=std::string::npos);
    CHECK(on.diagnostics[4].find("task=2 parent=1")!=std::string::npos);
    CHECK(on.diagnostics[6].find("task=2")!=std::string::npos);
    on.shoot(); auto size=on.diagnostics.size(); on.logic->clearTasks(1); on.tick(1500);
    CHECK(on.diagnostics.size()==size); // cancellation adds no callbacks/logs
    on.shoot(); size=on.diagnostics.size(); debug::scripttaskdiag::enabled.store(false); on.tick(1700);
    CHECK(on.diagnostics.size()==size); // disabling an existing chain silences it
    debug::scripttaskdiag::setEnabled(true); on.tick(1900);
    CHECK(on.diagnostics.size()==size); // re-arm never resumes a partially sampled chain
}

TEST_CASE("Script task diagnostic budget is shared by concurrent tasks of one shoot") {
    struct Reset { ~Reset() { debug::scripttaskdiag::enabled.store(false); } } reset;
    debug::scripttaskdiag::enabled.store(true);
    Fixture f(R"(return {shoot=function(a)
        for i=1,100 do a:safeAsyncTask(function() a:shootOnce(false); return false end,10,0,1) end
    end})");
    f.shoot(); f.tick(1050);
    CHECK(f.shots.size()==100); REQUIRE(f.diagnostics.size()==65);
    CHECK(f.diagnostics.back().find("[taskdiag] budget exceeded chain=")==0);
    // New shoot gets its own budget; old tasks never inherit the new chain.
    f.shoot(); f.tick(1100); CHECK(f.shots.size()==200); CHECK(f.diagnostics.size()==130);
}

TEST_CASE("Script task diagnostic retains overlapping shoot chains and immediate task parents") {
    struct Reset { ~Reset() { debug::scripttaskdiag::enabled.store(false); } } reset;
    debug::scripttaskdiag::enabled.store(true);
    Fixture f(R"(return {shoot=function(a)
        a:safeAsyncTask(function()
            a:safeAsyncTask(function() a:shootOnce(false); return false end,100,0,1)
            return false
        end,0,0,1)
    end})");
    f.shoot(); f.shoot();
    REQUIRE(f.diagnostics.size()==8);
    auto chainField=[](std::string const& line) {
        auto begin=line.find("chain="); auto end=line.find(' ',begin);
        return line.substr(begin,end-begin);
    };
    auto first=chainField(f.diagnostics[0]),second=chainField(f.diagnostics[4]);
    CHECK(first!=second);
    CHECK(f.diagnostics[1].find("task=1 parent=0 delay_ms=0")!=std::string::npos);
    CHECK(f.diagnostics[3].find("task=2 parent=1 delay_ms=100")!=std::string::npos);
    f.tick(1150); REQUIRE(f.diagnostics.size()==12); CHECK(f.shots.size()==2);
    CHECK(chainField(f.diagnostics[8])==first); CHECK(chainField(f.diagnostics[9])==first);
    CHECK(chainField(f.diagnostics[10])==second); CHECK(chainField(f.diagnostics[11])==second);
}

TEST_CASE("Script task diagnostic preserves the 256 task admission limit") {
    struct Reset { ~Reset() { debug::scripttaskdiag::enabled.store(false); } } reset;
    auto source=R"(return {shoot=function(a)
        for i=1,257 do a:safeAsyncTask(function() a:shootOnce(false); return false end,100,0,1) end
    end})";
    Fixture off(source); off.shoot(); off.tick(1200); off.tick(1400);
    debug::scripttaskdiag::enabled.store(true);
    Fixture on(source); on.shoot(); on.tick(1200); on.tick(1400);
    CHECK(on.shots.size()==off.shots.size()); CHECK(on.shots.empty());
    // The full scheduler refuses immediate Shot tasks until the snapshot ends;
    // pruning happens at the same original points, with diagnostics on or off.
    CHECK(on.warnings==off.warnings); CHECK(on.warnings.size()==1);
    CHECK(on.diagnostics.size()==65); CHECK(off.diagnostics.empty());
}

TEST_CASE("Recoil push follows actual cycles after heat and never dry refused or stale tasks") {
    auto enable=[](Fixture& f) { f.data.recoilPush=pack::GunRecoilPushData{.05,.25}; f.data.bullet.bulletAmount=8; };
    Fixture burst; enable(burst); burst.shoot(pack::FireMode::Burst); burst.tick(1251);
    CHECK(burst.shots.size()==3); CHECK(burst.pushes.size()==3);
    CHECK(burst.velocity.z==doctest::Approx(2.85));
    Fixture dry; enable(dry); dry.ammo={0,false}; dry.shoot(); CHECK(dry.pushes.empty());
    Fixture refused("return {shoot=function(a) return end}"); enable(refused); refused.shoot(); CHECK(refused.pushes.empty());
    Fixture failed("return {handle_shoot_heat=function(a) error('failed heat') end}");
    enable(failed); failed.data.heat=pack::GunHeatData{}; failed.shoot();
    CHECK(failed.ammo.magazine==19); CHECK(failed.shots.empty()); CHECK(failed.pushes.empty());
    Fixture old; enable(old); old.shoot(pack::FireMode::Burst); REQUIRE(old.pushes.size()==1);
    ++old.hold.generation; old.tick(1251); CHECK(old.pushes.size()==1);
    Fixture stale; enable(stale); auto api=stale.api(); ++stale.hold.generation;
    stale.logic->shoot(api); CHECK(stale.pushes.empty());
    Fixture dead; enable(dead); dead.alive=false; dead.shoot(); CHECK(dead.pushes.empty());
    Fixture free("return {shoot=function(a) a:shootOnce(false) end}"); enable(free); free.ammo={0,false};
    free.shoot(); CHECK(free.pushes.size()==1); CHECK(free.ammo.magazine==0);
    Fixture legacy; legacy.shoot(); CHECK(legacy.shots.size()==1); CHECK(legacy.pushes.empty());
}

TEST_CASE("Heat Lua API defaults getter values and nil hook cooling") {
    Fixture f(R"(return {tick_heat=function(a,t)
        assert(a:hasHeatData() and a:getHeatMax()==10 and a:getHeatPerShot()==3)
        assert(a:getHeatMinRpm()==1 and a:getHeatMaxRpm()==1)
        assert(a:getHeatMinInaccuracy()==1 and a:getHeatMaxInaccuracy()==1)
        assert(a:getOverheatTime()==3000 and a:getCoolingDelay()==1000)
        assert(a:calcHeatReduction(t)==1)
        a:setHeatAmount(14); a:setOverheatLocked(true)
    end})");
    f.data.heat=pack::GunHeatData{}; f.data.heat->max=10; f.now=10000;
    auto a=f.api(); f.logic->tickHeat(a,0); CHECK(f.warnings.empty()); CHECK(f.heat.amount==14); CHECK(f.heat.locked);
    Fixture defaults; defaults.data.heat=f.data.heat; defaults.heat={5,false}; defaults.now=10000;
    auto b=defaults.api(); defaults.logic->tickHeat(b,0); CHECK(defaults.heat.amount==4);
    pack::GunData noHeat; lua::ScriptApi absent; absent.data=&noHeat;
    CHECK_FALSE(absent.hasHeatData()); CHECK(absent.getHeatMax()==0); CHECK(absent.getCoolingDelay()==0);
    CHECK(absent.calcHeatReduction(0)==0); absent.setHeatAmount(-2); CHECK(absent.getHeatAmount()==0);
}

TEST_CASE("Heat Lua shooting runs per successful cycle after ammo including non-consuming shots") {
    Fixture f; f.data.heat=pack::GunHeatData{}; f.data.heat->max=5; f.data.heat->perShot=3;
    f.shoot(pack::FireMode::Burst); CHECK(f.heat.amount==3); CHECK(f.ammo.magazine==19);
    f.tick(1250); CHECK(f.heat.amount==5); CHECK(f.heat.locked); CHECK(f.shots.size()==3);
    // Existing burst cycles are not re-gated by the trigger's overheat lock, as Java.
    Fixture dry; dry.data.heat=f.data.heat; dry.ammo={0,false}; dry.shoot(); CHECK(dry.heat.amount==0);
    Fixture free("return {shoot=function(a) a:shootOnce(false) end}"); free.data.heat=f.data.heat;
    free.shoot(); CHECK(free.heat.amount==3); CHECK(free.ammo.magazine==20);
}

TEST_CASE("Heat custom hooks override defaults errors do not cool and pre-error writes persist") {
    Fixture custom("return {handle_shoot_heat=function(a) a:setHeatAmount(2) end, tick_heat=function(a,t) a:setHeatAmount(a:getHeatAmount()+1) end}");
    custom.data.heat=pack::GunHeatData{}; custom.shoot(); CHECK(custom.heat.amount==2);
    auto a=custom.api(); custom.logic->tickHeat(a,0); CHECK(custom.heat.amount==3); CHECK(custom.warnings.empty());
    for (auto script : {"return {tick_heat=false}", "return {tick_heat=function(a) error('stop') end}"}) {
        Fixture bad(script); bad.data.heat=pack::GunHeatData{}; bad.heat={10,false}; bad.now=100000;
        auto b=bad.api(); bad.logic->tickHeat(b,0); bad.logic->tickHeat(b,0);
        CHECK(bad.heat.amount==10); CHECK(bad.warnings.size()==1);
    }
    Fixture bad("return {handle_shoot_heat=function(a) a:setHeatAmount(7); a:setOverheatLocked(true); error('stop') end}");
    bad.data.heat=pack::GunHeatData{}; bad.shoot(); CHECK(bad.heat.amount==7); CHECK(bad.heat.locked); CHECK(bad.warnings.size()==1);
    CHECK(bad.ammo.magazine==19); CHECK(bad.shots.empty());
    Fixture invalid("return {handle_shoot_heat=1}"); invalid.data.heat=pack::GunHeatData{};
    invalid.shoot(); CHECK(invalid.heat.amount==0); CHECK(invalid.ammo.magazine==19);
    CHECK(invalid.shots.empty()); CHECK(invalid.warnings.size()==1);
}

TEST_CASE("Heat retained API mutates detached old state and never replacement or returned selection") {
    Fixture f; f.data.heat=pack::GunHeatData{}; f.heat={6,true}; auto a=f.api();
    ++f.hold.generation; f.heat={1,false};
    a.refreshView(); CHECK(a.getHeatAmount()==6); a.setHeatAmount(20); a.setOverheatLocked(false); a.commitView();
    CHECK(f.heat.amount==1); CHECK_FALSE(f.heat.locked);
    ++f.hold.generation; a.refreshView(); CHECK(a.getHeatAmount()==20);
    CHECK(f.heat.amount==1);
}

TEST_CASE("Cycle scheduler immediate strict period compensation and positive cycle limit") {
    int64_t now = 1000; int calls = 0;
    gun::CycleTasks tasks([&] { return now; });
    REQUIRE(tasks.add([&] { ++calls; return true; }, 0, 100, 4, gun::CycleTasks::Kind::Shot));
    CHECK(calls == 1); CHECK(tasks.pendingShots());
    now = 1100; tasks.tick(); CHECK(calls == 1); // strict >
    now = 1351; tasks.tick(); CHECK(calls == 4); // compensation catch-up
    now = 1401; tasks.tick(); CHECK(calls == 4); CHECK(tasks.size() == 0);
}

TEST_CASE("Shoot Lua bridge receives accepted charge amount and current-mode data") {
    Fixture f(R"(
        local M={}
        function M.shoot(api)
            assert(api:hasChargeData())
            assert(api:getChargeProgress()==0.75)
            assert(api:getMaxCharge()==1)
            assert(math.abs(api:getFireThreshold()-0.6)<0.0001)
            assert(api:getChargeRatio()==0.75)
            api:shootOnce(true)
        end
        return M
    )");
    f.data.charging[pack::FireMode::Semi] = {};
    auto api = f.api(); api.chargeProgress = .75f;
    f.logic->shoot(api);
    CHECK(f.warnings.empty());
    CHECK(f.shots.size() == 1);
}

TEST_CASE("Cycle scheduler delayed branch retains cumulative elapsed and zero-before-subtract quirks") {
    int64_t now = 1000; int calls = 0;
    gun::CycleTasks tasks([&] { return now; });
    tasks.add([&] { ++calls; return true; }, 300, 100, 10, gun::CycleTasks::Kind::Async);
    CHECK(calls == 0);
    now = 1100; tasks.tick(); CHECK(calls == 0); // delay .3 -> .2, timestamp NOT updated
    now = 1201; tasks.tick(); CHECK(calls == 3); // (.201 + .1), not (.201 - .2 + .1)
    CHECK_FALSE(tasks.pendingShots());
}

TEST_CASE("20 TPS phase contract defaults to two pumps and mode 1 retains historical expectations") {
    CHECK(gun::taskpump::current()==2);
    CHECK_FALSE(gun::taskpump::setMode(0)); CHECK_FALSE(gun::taskpump::setMode(3));
    for(int mode:{1,2}) {
    int64_t now = 1000, delayedAt = -1, burstAt = -1;
    gun::CycleTasks once([&] { return now; });
    once.add([&] { delayedAt = now; return false; }, 1000, 0, 1, gun::CycleTasks::Kind::Async);
    int rounds = 0;
    once.add([&] { if (++rounds == 2) burstAt = now; return true; }, 0, 100, 2, gun::CycleTasks::Kind::Shot);
    // START-like pump then END-like pump before publication, coincident clock.
    for (now = 1050; now <= 1300; now += 50) {
        once.tick(); if(gun::taskpump::secondPump(mode)) once.tick();
    }
    CHECK(delayedAt == (mode==1 ? 1300 : 1200)); CHECK(burstAt == 1150);

    int64_t javaDelayedAt = -1, javaBurstAt = -1;
    now = 1000; rounds = 0;
    gun::CycleTasks twice([&] { return now; });
    twice.add([&] { javaDelayedAt = now; return false; }, 1000, 0, 1, gun::CycleTasks::Kind::Async);
    twice.add([&] { if (++rounds == 2) javaBurstAt = now; return true; }, 0, 100, 2, gun::CycleTasks::Kind::Shot);
    // Example Java phases: START at 0/50/... and END 10ms after each START.
    for (int64_t start = 1000; start <= 1300; start += 50) {
        now = start; twice.tick(); now = start + 10; twice.tick();
    }
    CHECK(javaDelayedAt == 1210); CHECK(javaBurstAt == 1110);
    CHECK(delayedAt - javaDelayedAt == (mode==1 ? 90 : -10)); CHECK(burstAt - javaBurstAt == 40);
    }
}

TEST_CASE("Task pump switch reports the selected mode and diagnostic ticks count pumps") {
    struct Reset {~Reset(){gun::taskpump::setMode(2);debug::scripttaskdiag::enabled.store(false);}} reset;
    debug::scripttaskdiag::setEnabled(true);
    for(int mode:{1,2}) {
        REQUIRE(gun::taskpump::setMode(mode));CHECK(gun::taskpump::current()==mode);
        Fixture f("return {shoot=function(a) a:safeAsyncTask(function() return false end,100,0,1) end}");
        f.shoot();f.tick(1050);f.tick(1050);
        REQUIRE(f.diagnostics.size()==3);
        CHECK(f.diagnostics.front().find("pump_mode="+std::to_string(mode))!=std::string::npos);
        CHECK(f.diagnostics.back().find("ticks=2")!=std::string::npos);
    }
}

TEST_CASE("Cycle scheduler unlimited zero negative cycles false stop and nested task staging") {
    for (int cycles : {-1, 0, -2}) {
        int64_t now = 1000; int calls = 0;
        gun::CycleTasks tasks([&] { return now; });
        tasks.add([&] { return ++calls < 5; }, -1, 10, cycles, gun::CycleTasks::Kind::Async);
        now += 100; tasks.tick(); CHECK(calls == 5); CHECK(tasks.size() == 0);
    }
    int64_t now = 1000; int parent = 0, child = 0;
    gun::CycleTasks tasks([&] { return now; });
    tasks.add([&] {
        ++parent;
        tasks.add([&] { ++child; return true; }, 0, 10, 2, gun::CycleTasks::Kind::Shot);
        return false;
    }, 10, 100, 1, gun::CycleTasks::Kind::Async);
    now += 11; tasks.tick(); CHECK(parent == 1); CHECK(child == 1);
    tasks.tick(); CHECK(child == 1);
    now += 11; tasks.tick(); CHECK(child == 2);
}

TEST_CASE("Cycle scheduler task bound cancellation and reentrant lifecycle cleanup") {
    int64_t now = 1000; gun::CycleTasks tasks([&] { return now; });
    for (size_t i = 0; i < gun::CycleTasks::Limit; ++i)
        REQUIRE(tasks.add([] { return true; }, 100, 100, -1, gun::CycleTasks::Kind::Async));
    CHECK_FALSE(tasks.add([] { return true; }, 0, 1, 1, gun::CycleTasks::Kind::Shot));
    tasks.clear(); CHECK(tasks.size() == 0);
    tasks.add([&] { tasks.clear(); return true; }, 0, 1, 1, gun::CycleTasks::Kind::Shot);
    CHECK(tasks.size() == 0);
    tasks.add([] { return true; }, 100, 1, 1, gun::CycleTasks::Kind::Shot);
    tasks.add([] { return true; }, 100, 1, 1, gun::CycleTasks::Kind::Async);
    tasks.cancelShots(); CHECK_FALSE(tasks.pendingShots()); CHECK(tasks.size() == 1);
}

TEST_CASE("Shoot nil defaults missing module and non-function hook errors without fallback") {
    for (auto script : {"return {}", "return {shoot=nil}", "return setmetatable({}, {__index=function() return nil end})"}) {
        Fixture f(script); f.shoot(); CHECK(f.shots.size() == 1); CHECK(f.warnings.empty());
    }
    for (auto script : {"return {shoot=7}", "return setmetatable({}, {__index=function() error('lookup') end})", "return {shoot=function() error('shoot') end}"}) {
        Fixture f(script); f.shoot(); f.shoot(); CHECK(f.shots.empty()); CHECK(f.warnings.size() == 1);
    }
    Fixture f; f.data.script.reset(); f.shoot(); CHECK(f.shots.size() == 1);
}

TEST_CASE("Inventory Lua API consumes reserve and exposes reduceAmmoOnce without magazine fallback") {
    Fixture f(R"(return {shoot=function(api)
        assert(api:useInventoryAmmo())
        assert(api:useDummyAmmo())
        assert(api:getDummyAmmoAmount() == 3)
        assert(api:hasAmmoToConsume())
        assert(api:consumeAmmoFromPlayer(2) == 2)
        assert(api:reduceAmmoOnce())
        assert(not api:hasAmmoToConsume())
        assert(not api:reduceAmmoOnce())
    end})");
    f.data.reload.type = pack::FeedType::Inventory;
    int reserve = 3;
    auto a = f.api();
    a.dummyAmmo = 3;
    a.inventoryHasAmmo = [&] { return reserve > 0; };
    a.extractAmmo = [&](int n) { return gun::extractDummyAmmo(reserve, n); };
    f.logic->shoot(a);
    CHECK(reserve == 0); CHECK(f.ammo.magazine == 20); CHECK(f.warnings.empty());
}

TEST_CASE("Inventory scheduled burst rechecks live reserves and stops without phantom rounds") {
    Fixture f;
    f.data.reload.type = pack::FeedType::Inventory;
    int reserve = 2, fired = 0;
    auto a = f.api(pack::FireMode::Burst);
    a.prepareRound = [&](lua::ScriptApi&, bool consume) -> std::function<bool()> {
        return [&, consume] {
            if (!f.alive) return false;
            if (consume && !gun::reduceInventoryAmmoOnce(pack::Bolt::OpenBolt, f.ammo, reserve > 0,
                [&](int n) { return gun::extractDummyAmmo(reserve, n); })) return false;
            ++fired; return true;
        };
    };
    f.logic->shoot(a); CHECK(fired == 1); CHECK(reserve == 1);
    // Simulate dropping/moving the remaining stack before the next server cycle.
    reserve = 0; f.tick(1101);
    CHECK(fired == 1); CHECK_FALSE(f.logic->pendingShots(1));
    CHECK(f.ammo.magazine == 20); CHECK(f.warnings.empty());
}

TEST_CASE("ShootOnce uses LuaJ boolean arguments and each bolt ammo rule") {
    for (auto bolt : {pack::Bolt::OpenBolt, pack::Bolt::ClosedBolt, pack::Bolt::ManualAction}) {
        for (auto argument : {"true", "false", "0", "nil", "'text'", "{}"}) {
            Fixture f(std::string("return {shoot=function(api) api:shootOnce(") + argument + ") end}");
            f.data.bolt = bolt; f.ammo = {2, true}; f.shoot();
            bool consume = std::string(argument) != "false" && std::string(argument) != "nil";
            auto expected = gun::GunAmmo{2, true}; if (consume) gun::reduceAmmoOnce(bolt, expected);
            CHECK(f.ammo == expected); REQUIRE(f.shots.size() == 1); CHECK(std::get<2>(f.shots[0]) == consume);
            CHECK(f.warnings.empty());
        }
        Fixture dry("return {shoot=function(api) api:shootOnce(true); api:shootOnce(false) end}");
        dry.data.bolt = bolt; dry.ammo = {}; dry.shoot(); CHECK(dry.shots.size() == 1);
    }
}

TEST_CASE("Shoot receives only the API and ignores its result while heat receives a timestamp") {
    Fixture f(R"(return {
        shoot=function(...)
            assert(select('#',...) == 1)
            local api = ...
            api:shootOnce(false)
            return false
        end,
        tick_heat=function(...)
            assert(select('#',...) == 2)
            local api, timestamp = ...
            assert(timestamp == 123)
        end
    })");
    f.shoot(); CHECK(f.shots.size() == 1);
    auto a = f.api(); f.logic->tickHeat(a, 123); CHECK(f.warnings.empty());
}

TEST_CASE("Two shootOnce calls are independent concurrent bursts with call-time captures") {
    Fixture f("return {shoot=function(api) api:shootOnce(true); api:shootOnce(true) end}");
    f.data.bullet.bulletAmount = 7;
    f.shoot(pack::FireMode::Burst); CHECK(f.shots.size() == 2);
    f.data.burst.count = 99; f.data.burst.bpm = 1; f.data.bullet.bulletAmount = 99;
    f.tick(1251); CHECK(f.shots.size() == 6); CHECK(f.ammo.magazine == 14);
    for (auto const& [mode, bullets, consume] : f.shots) {
        CHECK(mode == pack::FireMode::Burst); CHECK(bullets == 7); CHECK(consume);
    }
    f.tick(1400); CHECK_FALSE(f.logic->pendingShots(1)); CHECK(f.warnings.empty());
}

TEST_CASE("Absent burst count defaults to three but explicit zero remains unlimited until dry") {
    CHECK(pack::parseGunData(pack::parseJsonText("{}")).burst.count == 3);
    CHECK(pack::parseGunData(pack::parseJsonText(R"({"burst_data":{}})")).burst.count == 3);
    auto parsed = pack::parseGunData(pack::parseJsonText(R"({"burst_data":{"count":0}})"));
    REQUIRE(parsed.burst.count == 0);
    Fixture f; f.data.burst.count = parsed.burst.count; f.ammo = {5, false};
    f.shoot(pack::FireMode::Burst); CHECK(f.shots.size() == 1);
    f.tick(1451); CHECK(f.shots.size() == 5); CHECK(f.ammo.magazine == 0);
    CHECK(f.logic->pendingShots(1));
    f.tick(1551); CHECK(f.shots.size() == 5); CHECK_FALSE(f.logic->pendingShots(1)); CHECK(f.warnings.empty());
}

TEST_CASE("ShootOnce prepares first then immediate cycle rejects a stale hold without mutations") {
    Fixture f("return {shoot=function(api) api:shootOnce(true) end}");
    auto a = f.api(); int prepared = 0;
    auto prepare = a.prepareRound;
    a.prepareRound = [&](lua::ScriptApi& api, bool consume) { ++prepared; return prepare(api, consume); };
    ++f.hold.generation;
    auto before = f.ammo;
    f.logic->shoot(a);
    CHECK(prepared == 1); CHECK(f.shots.empty()); CHECK(f.ammo == before);
    CHECK_FALSE(f.logic->pendingShots(1)); CHECK(f.warnings.empty());
}

TEST_CASE("Burst re-chamber follows the immediate cycle and precedes later cycles") {
    Fixture f(R"(return {shoot=function(api)
        api:shootOnce(true)
        assert(not api:hasAmmoInBarrel())
        assert(api:removeAmmoFromMagazine(1) == 1)
        api:setAmmoInBarrel(true)
    end})");
    f.data.bolt = pack::Bolt::ManualAction; f.ammo = {2, true};
    f.shoot(pack::FireMode::Burst); CHECK(f.shots.size() == 1); CHECK(f.ammo == gun::GunAmmo{1, true});
    f.tick(1101); CHECK(f.shots.size() == 2); CHECK(f.ammo == gun::GunAmmo{1, false});
    f.tick(1201); CHECK(f.shots.size() == 2); CHECK_FALSE(f.logic->pendingShots(1)); CHECK(f.warnings.empty());
}

TEST_CASE("Post-shot mutation and final non-consuming extra shot remain ordered") {
    Fixture f(R"(return {shoot=function(api)
        api:shootOnce(true)
        if api:getAmmoAmount() == 0 then api:shootOnce(false) end
    end})");
    f.ammo = {1, false}; f.shoot(); CHECK(f.shots.size() == 2); CHECK(f.ammo.magazine == 0); CHECK(f.warnings.empty());
}

TEST_CASE("Safe async delayed shot owns its API after the original hook returns") {
    Fixture f(R"(return {shoot=function(api)
        api:safeAsyncTask(function() api:shootOnce(true); return false end, 1000, 0, 1)
    end})");
    f.shoot(); CHECK(f.shots.empty()); CHECK_FALSE(f.logic->pendingShots(1));
    f.tick(1500); CHECK(f.shots.empty());
    f.tick(2000); CHECK(f.shots.size() == 1); CHECK(f.ammo.magazine == 19); CHECK(f.warnings.empty());
}

TEST_CASE("Safe async invalid function non-boolean and callback errors warn once and stop") {
    for (auto body : {"api:safeAsyncTask(1,0,0,1)",
        "api:safeAsyncTask(function() return 1 end,1,0,1)",
        "api:safeAsyncTask(function() error('callback') end,1,0,1)"}) {
        Fixture f(std::string("return {shoot=function(api) ") + body + " end}");
        f.shoot(); f.tick(1002); f.tick(1003); f.shoot(); f.tick(1005);
        CHECK(f.shots.empty()); CHECK(f.warnings.size() == 1);
    }
}

TEST_CASE("Safe async survives switching but shots require the original hold generation") {
    for (int switches : {0, 1, 2}) {
        Fixture f(R"(return {shoot=function(api)
            api:safeAsyncTask(function()
                api:shootOnce(false); api:adjustShootInterval(20)
                api:removeAmmoFromMagazine(2); api:setAmmoInBarrel(false)
                return false
            end,100,0,1)
        end})");
        f.shoot();
        auto original = f.hold;
        if (switches) { ++f.hold.generation; f.hold.slot = 1; f.hold.gunId = {"fixture", "replacement"}; f.ammo = {8, true}; }
        if (switches == 2) { f.hold = original; f.hold.generation += 2; }
        f.tick(1101);
        CHECK(f.shots.size() == (switches ? 0 : 1)); CHECK(f.last == 19);
        CHECK(f.ammo == (switches ? gun::GunAmmo{8, true} : gun::GunAmmo{18, false}));
        CHECK(f.warnings.empty());
    }
}

TEST_CASE("Later shot cycles stop on switching death disconnect and session cleanup") {
    for (int cancellation : {0, 1, 2, 3}) {
        Fixture f; f.shoot(pack::FireMode::Burst); CHECK(f.shots.size() == 1);
        if (cancellation == 0) ++f.hold.generation;
        if (cancellation == 1) f.alive = false;
        if (cancellation >= 2) f.logic->clearTasks(1);
        f.tick(1201); CHECK(f.shots.size() == 1); CHECK_FALSE(f.logic->pendingShots(1));
    }
    Fixture f("return {shoot=function(api) api:safeAsyncTask(function() api:shootOnce(false); return true end,100,100,-1) end}");
    f.shoot(); f.alive = false; f.tick(1201); f.alive = true; f.tick(2000); CHECK(f.shots.empty());
}

TEST_CASE("Two pump GunLogic cancels death disconnect and clear between checkpoints") {
    for(int cancellation:{0,1,2}) {
        Fixture f(R"(return {shoot=function(a)
            a:safeAsyncTask(function() a:shootOnce(false); return false end,100,0,1)
        end})");
        f.shoot();f.tick(1050);CHECK(f.shots.empty());CHECK_FALSE(f.logic->pendingShots(1));
        if(cancellation==0) f.alive=false;
        if(cancellation==1) f.logic->clearTasks(1);
        if(cancellation==2) f.logic->removeShooter(1);
        f.tick(1050);f.alive=true;f.tick(1100);f.tick(1100);CHECK(f.shots.empty());
    }
}

TEST_CASE("END-like second pump observes heat processing before publication") {
    // Candidate A fires before heat replenishes ammo; B sees the completed state.
    for(bool afterHeat:{false,true}) {
        Fixture f(R"(return {
            shoot=function(a) a:safeAsyncTask(function() a:shootOnce(true);return false end,100,0,1) end,
            tick_heat=function(a,t) a:putAmmoInMagazine(1) end
        })");
        f.ammo={0,false};f.shoot();f.tick(1050);CHECK(f.shots.empty());
        if(!afterHeat)f.tick(1050);
        auto a=f.api();f.logic->tickHeat(a,0);
        if(afterHeat)f.tick(1050);
        CHECK(f.shots.size()==(afterHeat ? 1 : 0));
        CHECK(f.ammo.magazine==(afterHeat ? 0 : 1));CHECK(f.warnings.empty());
    }
}

TEST_CASE("Second task pump warmed benchmark per player excludes first pump and task creation") {
    for(int count:{0,1,8}) {
        Fixture f("return {shoot=function(a) a:safeAsyncTask(function() return true end,0,100,-1) end}");
        if(count==0) {f.shoot();f.logic->clearTasks(1);} // retained empty scheduler, as after a completed shot
        for(int i=0;i<count;++i) f.shoot();
        for(int i=0;i<10000;++i) {f.logic->tickTasks(1);f.logic->tickTasks(1);}
        constexpr int batches=9,repeats=100000;
        std::vector<double> times;
        for(int batch=0;batch<batches;++batch) {
            std::chrono::steady_clock::duration elapsed{};
            // Time batches of second-pump calls at a fixed clock: no callbacks due.
            // The first pump has identical code and is executed outside the timed span.
            f.logic->tickTasks(1);
            auto start=std::chrono::steady_clock::now();
            for(int i=0;i<repeats;++i) f.logic->tickTasks(1);
            elapsed=std::chrono::steady_clock::now()-start;
            times.push_back(std::chrono::duration<double,std::micro>(elapsed).count()/repeats);
        }
        std::sort(times.begin(),times.end());
        std::cout<<"[taskpump benchmark] tasks="<<count<<" us/player/tick="<<times.front()<<"/"<<times[batches/2]<<"/"<<times.back()
            <<" (min/median/max; warmed GunLogic tickTasks, fixed clock, no due callbacks; actor checks excluded)\n";
        CHECK(f.warnings.empty());
    }
}

TEST_CASE("Two pump installed ordinary shotgun burst Python bamboo and blades read only smoke") {
    std::filesystem::path root="F:/Games/Minecraft/LeviLauncher/versions/1.26.60.05-LeviLamina-hi2/mods/tacz/gunpacks";
    if(!std::filesystem::exists(root)) {MESSAGE("installed taskpump smoke skipped: directory absent");return;}
    pack::GunPackRegistry registry;
    std::vector<std::unique_ptr<pack::PackSource>> sources;
    for(auto const& entry:std::filesystem::directory_iterator(root)) if(entry.is_directory()) sources.push_back(pack::openFolderPack(entry.path()));
    registry.load(std::move(sources),[](auto const&){},[](auto const&){});
    int64_t now=1000,key=0;std::vector<std::string>warnings;
    lua::GunLogic logic(registry,[&](auto const& w){warnings.push_back(w);},[&]{return now;});
    int guns=0;bool python=false,bamboo=false;
    for(auto const& [id,entry]:registry.guns()) {
        auto script=entry.data.script ? entry.data.script->path : "";
        if(id.toString()!="tacz:ak47" && id.toString()!="tacz:m870" && id.path.find("bamboo")==std::string::npos && script!="python_logic" && script!="bamboo_mk1_logic"
            && script!="katana_logic" && script!="jumonji_yari_mk1_logic") continue;
        ++guns;
        python|=script=="python_logic";bamboo|=script=="bamboo_mk1_logic";
        std::array<int,2> baseline{};
        for(int mode:{1,2}) for(auto fire:{pack::FireMode::Semi,pack::FireMode::Burst}) {
            lua::ScriptApi a;a.data=&entry.data;a.gunId=id;a.shooterKey=++key;a.maxAmmo=100;a.ammo={100,true};a.fireMode=fire;
            a.alive=[] {return true;};a.sameHold=[] {return true;};
            a.wallClock=[&]{return now;};a.previousShot=[&]{return now;};a.adjustShot=[](auto){};
            int shots=0;a.prepareRound=[&](auto&,bool){return [&]{++shots;return true;};};
            for(int attack=0;attack<4;++attack) {
                a.aimingProgress=script=="jumonji_yari_mk1_logic" ? 1.f : 0.f;
                logic.shoot(a);
                for(int tick=0;tick<100;++tick) {now+=50;logic.tickTasks(key);if(mode==2)logic.tickTasks(key);}
            }
            CHECK(shots>0);CHECK_FALSE(logic.pendingShots(key));logic.removeShooter(key);
            auto index=fire==pack::FireMode::Semi ? 0 : 1;
            if(mode==1)baseline[index]=shots;else CHECK(shots==baseline[index]);
            std::cout<<"[taskpump smoke] gun="<<id.toString()<<" mode="<<mode<<" fire="<<int(fire)<<" shots="<<shots<<"\n";
        }
    }
    CHECK(guns>=6);CHECK(python);CHECK(bamboo);for(auto const& w:warnings)MESSAGE(w);CHECK(warnings.empty());
}

TEST_CASE("Heat tick dispatch sees shoot cache and can refill then shoot on a later tick") {
    Fixture f(R"(return {
        shoot=function(api) api:cacheScriptData({pending=true}) end,
        tick_heat=function(api, timestamp)
            assert(timestamp == 12345)
            local cache = api:getCachedScriptData()
            if cache and cache.pending then
                api:putAmmoInMagazine(1)
                api:shootOnce(false)
                cache.pending = false
            end
        end
    })");
    f.ammo = {}; f.shoot(); CHECK(f.shots.empty());
    auto a = f.api(); f.logic->tickHeat(a, 12345); CHECK(f.shots.size() == 1); CHECK(f.ammo.magazine == 1);
    f.logic->tickHeat(a, 12345); CHECK(f.shots.size() == 1); CHECK(f.warnings.empty());
}

TEST_CASE("Heat absent defaults to no-op non-function fails and pre-error mutations persist") {
    Fixture absent; auto a = absent.api(); absent.logic->tickHeat(a, -1); CHECK(absent.shots.empty()); CHECK(absent.warnings.empty());
    for (auto script : {"return {tick_heat=1}", "return {tick_heat=function(api) api:missingHeatMethod() end}"}) {
        Fixture f(script); auto a = f.api(); f.logic->tickHeat(a, -1); f.logic->tickHeat(a, -1); CHECK(f.warnings.size() == 1);
    }
    Fixture f("return {tick_heat=function(api) api:removeAmmoFromMagazine(1); api:missingHeatMethod() end}");
    auto b = f.api(); f.logic->tickHeat(b, -1); CHECK(f.ammo.magazine == 19); CHECK(f.warnings.size() == 1);
}

TEST_CASE("Absent heat hook protected-dispatch benchmark excludes native API construction and NBT clone") {
    Fixture f; auto a = f.api();
    f.logic->tickHeat(a, -1); // load/warm the synthetic module first
    constexpr int repeats = 5000;
    auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < repeats; ++i) f.logic->tickHeat(a, -1);
    auto us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count() / repeats;
    std::cout << "[heat benchmark] absent tick_heat protected dispatch: " << us
              << " us/call (native API construction and CompoundTag clone excluded)\n";
    CHECK(f.warnings.empty()); CHECK(f.shots.empty());
}

TEST_CASE("Selection reset drops cache for every shoot reload bolt to heat transition and back") {
    for (auto writer : {"shoot", "start_reload", "start_bolt"}) {
        Fixture f(std::string("return {") + writer + "=function(api) api:cacheScriptData({fromPrevious=true}); return true end,"
            "tick_heat=function(api) assert(api:getCachedScriptData() == nil) end}");
        auto a = f.api();
        if (std::string(writer) == "shoot") f.logic->shoot(a);
        else if (std::string(writer) == "start_reload") CHECK(f.logic->startReload(a) == lua::ReloadStartResult::Started);
        else CHECK(f.logic->startBolt(a));
        ++f.hold.generation; f.logic->clearScriptData(1); auto b = f.api(); b.gunId = {"fixture", "second"};
        f.logic->tickHeat(b, -1);
        ++f.hold.generation; f.logic->clearScriptData(1); f.logic->tickHeat(a, -1);
        CHECK(f.warnings.empty());
    }
}

TEST_CASE("Shoot timing uses previous raw shot plus wall base and interval adjustment delays cooldown") {
    for (auto offset : {std::optional<int64_t>{}, std::optional<int64_t>{400}}) {
        auto base = gun::shotWallBase(offset, 1'000'000, 10'000, 900'000);
        CHECK(base == (offset ? 990'400 : 900'000));
        std::optional<int64_t> current; int64_t previous = 70;
        current.reset(); // initialData resets current, not previous
        previous = current.value_or(-1); current = 100;
        CHECK(gun::addTime(previous, base) == base - 1);
        previous = *current; current = 200;
        CHECK(gun::addTime(previous, base) == base + 100);
    }
    Fixture f(R"(return {shoot=function(api)
        assert(api:getLastShootTimestamp() == 1234)
        assert(api:getCurrentTimestamp() == 1000)
        assert(api:getShootInterval() == 495)
        api:adjustShootInterval('100.9')
    end})");
    f.previous = 1234; f.last = 1000; f.shoot(pack::FireMode::Burst);
    CHECK(f.last == 1100); CHECK(gun::serverCooldownMs(f.data, pack::FireMode::Burst, 1500, f.last) == 95);
    CHECK(f.warnings.empty());
}

TEST_CASE("Reload start strict results keep initialized state on errors and refuse only explicit false") {
    using Result = lua::ReloadStartResult;
    for (auto const& [tail, expected] : std::vector<std::pair<std::string, Result>>{
        {"", Result::Error}, {"return nil", Result::Error},
        {"return 7", Result::Error}, {"return 'true'", Result::Error},
        {"return {}", Result::Error}, {"error('start failed after mutations')", Result::Error},
        {"return false", Result::Refused}, {"return true", Result::Started}}) {
        for (auto initialState : {gun::ReloadStateType::EmptyFeeding, gun::ReloadStateType::TacticalFeeding}) {
            CAPTURE(tail);
            CAPTURE(initialState);
            Fixture f(std::string(R"(return {
                start_reload=function(api)
                    api:cacheScriptData({pending=true})
                    api:putAmmoInMagazine(1)
                    api:setAmmoInBarrel(true)
                    api:adjustBoltTime(25)
            )") + tail + R"(
                end,
                tick_reload=function(api)
                    assert(api:getCachedScriptData().pending)
                    api:putAmmoInMagazine(4)
                    return NOT_RELOADING, -1
                end,
                start_bolt=function(api)
                    assert(api:getCachedScriptData().pending)
                    return false
                end
            })");
            f.ammo = {0, false};
            auto a = f.api(); a.reloadState = initialState; a.boltTimestamp = 500;
            int64_t committedBolt = 500;
            auto commitAmmo = a.commit;
            a.commit = [&, commitAmmo](lua::ScriptApi const& api) { commitAmmo(api); committedBolt = api.boltTimestamp; };
            auto result = f.logic->startReload(a);
            CHECK(result == expected);
            CHECK(a.reloadState == initialState);
            CHECK(a.ammo == gun::GunAmmo{1, true}); CHECK(f.ammo == a.ammo);
            CHECK(a.boltTimestamp == 475); CHECK(committedBolt == 475);
            CHECK_FALSE(f.logic->startBolt(a)); // proves the cache survived every outcome
            CHECK(f.warnings.size() == (expected == Result::Error ? 1 : 0));
            if (expected == Result::Error) {
                CHECK(f.warnings.front().find("start_reload failed for fixture:gun") != std::string::npos);
                if (tail.find("error(") == std::string::npos)
                    CHECK(f.warnings.front().find("boolean result expected") != std::string::npos);
            }

            // LivingEntityReload/handleReload state is initialized before dispatch;
            // only Refused resets it. Error must remain eligible for tick_reload.
            auto state = initialState; int64_t startedAt = 1000;
            if (result == Result::Refused) { state = gun::ReloadStateType::NotReloading; startedAt = -1; }
            CHECK(gun::isReloading(state) == (expected != Result::Refused));
            CHECK(startedAt == (expected == Result::Refused ? -1 : 1000));
            if (gun::isReloading(state)) {
                auto next = f.logic->tickReload(a);
                CHECK(next.type == gun::ReloadStateType::NotReloading);
                CHECK(f.ammo == gun::GunAmmo{5, true});
            } else CHECK(f.ammo == gun::GunAmmo{1, true});
            CHECK(f.logic->startReload(a) == expected);
            CHECK(f.warnings.size() == (expected == Result::Error ? 1 : 0)); // warn once, not once per attempt
        }
    }
}

TEST_CASE("Reload start absent hook defaults true but present non-function or lookup error keeps started with warning") {
    using Result = lua::ReloadStartResult;
    for (auto const& [hook, expected] : std::vector<std::pair<std::string, Result>>{
        {"", Result::Started}, {"start_reload=nil,", Result::Started},
        {"start_reload=false,", Result::Error}, {"start_reload=1,", Result::Error},
        {"start_reload='text',", Result::Error}, {"start_reload={},", Result::Error}}) {
        CAPTURE(hook);
        Fixture f("return {" + hook + R"(tick_reload=function(api)
            api:putAmmoInMagazine(3); return NOT_RELOADING,-1 end})");
        f.ammo = {}; auto a = f.api(); a.reloadState = gun::ReloadStateType::EmptyFeeding;
        CHECK(f.logic->startReload(a) == expected);
        CHECK(f.logic->startReload(a) == expected);
        CHECK(f.warnings.size() == (expected == Result::Error ? 1 : 0));
        if (expected == Result::Error) CHECK(f.warnings.front().find("function or nil expected") != std::string::npos);
        CHECK(f.logic->tickReload(a).type == gun::ReloadStateType::NotReloading);
        CHECK(f.ammo.magazine == 3);
    }
    Fixture lookup(R"(return setmetatable({}, {__index=function() error('lookup failed') end}))");
    auto a = lookup.api();
    CHECK(lookup.logic->startReload(a) == Result::Error);
    CHECK(lookup.logic->startReload(a) == Result::Error);
    REQUIRE(lookup.warnings.size() == 1);
    CHECK(lookup.warnings[0].find("lookup failed") != std::string::npos);
    Fixture noScript; noScript.data.script.reset(); a = noScript.api();
    CHECK(noScript.logic->startReload(a) == Result::Started); CHECK(noScript.warnings.empty());
}

TEST_CASE("Reload tick runtime error still returns idle and preserves pre-error mutations without retry") {
    Fixture f(R"(return {
        start_reload=function(api) api:cacheScriptData({ticks=0}); return true end,
        tick_reload=function(api)
            local cache = api:getCachedScriptData(); cache.ticks = cache.ticks + 1
            api:putAmmoInMagazine(1)
            error('tick failed')
        end,
        start_bolt=function(api) assert(api:getCachedScriptData().ticks == 1); return false end
    })");
    f.ammo = {}; auto a = f.api(); a.reloadState = gun::ReloadStateType::EmptyFeeding;
    REQUIRE(f.logic->startReload(a) == lua::ReloadStartResult::Started);
    for (int tick = 0; tick < 3; ++tick) if (gun::isReloading(a.reloadState)) a.reloadState = f.logic->tickReload(a).type;
    CHECK(a.reloadState == gun::ReloadStateType::NotReloading); CHECK(f.ammo.magazine == 1);
    CHECK_FALSE(f.logic->startBolt(a)); // server stops calling tick_reload after the first idle result
    REQUIRE(f.warnings.size() == 1); CHECK(f.warnings[0].find("tick_reload failed") != std::string::npos);
}

TEST_CASE("Figura LuaJ numeric coercion saturates long narrows int and defaults non-numbers") {
    sol::state state;
    auto number = [&](double d) { return sol::make_object(state, d); };
    auto text = [&](std::string s) { return sol::make_object(state, s); };
    CHECK(lua::luaJLong(number(12.9)) == 12); CHECK(lua::luaJLong(number(-12.9)) == -12);
    CHECK(lua::luaJLong(number(std::numeric_limits<double>::quiet_NaN())) == 0);
    CHECK(lua::luaJLong(number(std::numeric_limits<double>::infinity())) == INT64_MAX);
    CHECK(lua::luaJLong(number(-std::numeric_limits<double>::infinity())) == INT64_MIN);
    CHECK(lua::luaJInt(number(4294967297.0)) == 1); CHECK(lua::luaJInt(number(2147483648.0)) == INT32_MIN);
    CHECK(lua::luaJInt(number(0x1p63)) == -1);
    for (auto s : {"", "word", "\t12", "0x1p2", "nan", "inf"}) CHECK(lua::luaJLong(text(s)) == 0);
    CHECK(lua::luaJLong(text(" 12.9 ")) == 12); CHECK(lua::luaJLong(text("0x10")) == 16);
    CHECK(lua::luaJLong(sol::make_object(state, true)) == 0);
    CHECK(lua::luaJLong(sol::make_object(state, state.create_table())) == 0);
    CHECK(lua::luaJLong(sol::make_object(state, sol::lua_nil)) == 0);
    Fixture f(R"(return {shoot=function(api)
        api:safeAsyncTask(function() api:shootOnce(false); return false end,'100.9',{},4294967297)
    end})");
    f.shoot(); f.tick(1101); CHECK(f.shots.size() == 1); CHECK(f.warnings.empty());
}
