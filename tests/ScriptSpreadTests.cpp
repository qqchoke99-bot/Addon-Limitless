#include <doctest/doctest.h>
#include <filesystem>
#include <limits>
#include <random>
#include "lua/GunLogic.h"
#include "gun/BulletPhysics.h"

using namespace tacz;
namespace {
struct SpreadSource : pack::PackSource {
    std::string label="spread synthetic", source;
    std::string const& name() const override { return label; }
    std::vector<std::string> list(std::string_view prefix) const override {
        return prefix=="data/" ? std::vector<std::string>{"data/test/scripts/spread.lua"}:std::vector<std::string>{};
    }
    std::optional<std::string> read(std::string_view p) const override {
        if(p=="gunpack.meta.json") return R"({"namespace":"test"})";
        if(p=="data/test/scripts/spread.lua") return source;
        return {};
    }
};
struct SpreadFixture {
    pack::GunPackRegistry registry;
    pack::GunData data;
    std::vector<std::string> warnings;
    std::unique_ptr<lua::GunLogic> logic;
    int64_t now=0;
    bool alive=true,held=true;
    int ammo=10,cycles=0;
    std::vector<gun::SpreadResult> results;
    SpreadFixture(std::string source) {
        auto p=std::make_unique<SpreadSource>(); p->source=std::move(source);
        std::vector<std::unique_ptr<pack::PackSource>> packs; packs.push_back(std::move(p));
        registry.load(std::move(packs),[](auto const&){},[](auto const&){});
        data.script=pack::ResourceId{"test","spread"};data.bolt=pack::Bolt::OpenBolt;
        logic=std::make_unique<lua::GunLogic>(registry,[&](auto const&w){warnings.push_back(w);},[&]{return now;});
    }
    lua::ScriptApi api() {
        lua::ScriptApi a; a.data=&data;a.gunId={"test","gun"};a.shooterKey=1;a.fireMode=pack::FireMode::Semi;
        a.alive=[&]{return alive;};a.sameHold=[&]{return held;};
        a.refresh=[&](auto&v){v.ammo.magazine=ammo;};a.commit=[&](auto const&v){ammo=v.ammo.magazine;};
        a.prepareRound=[&](auto&,bool consume) {
            return [&,consume] {
                if(!alive||!held)return false;
                if(consume&&ammo--<=0)return false;
                ++cycles;auto v=api();gun::SpreadBudget budget;
                for(int i=0;i<std::max(1,data.bullet.bulletAmount);++i) {
                    auto r=logic->calcSpread(v,i,2.5f,budget);results.push_back(r);
                    if(r.status==gun::SpreadStatus::Error)return false;
                }
                return true;
            };
        };
        return a;
    }
    void shoot(){auto a=api();logic->shoot(a);}
    gun::SpreadResult spread(int i=0) {auto a=api();gun::SpreadBudget b;return logic->calcSpread(a,i,2.5f,b);}
};
// Independent rotation matrix oracle, J EntityKineticBullet.java:362-381.
glm::dvec3 oracle(glm::dvec2 r,glm::dvec2 offset,double speed) {
    double pitch=r.x*static_cast<double>(0.017453292F),yaw=-r.y*static_cast<double>(0.017453292F);
    double c=std::cos(pitch),s=std::sin(pitch),cy=std::cos(yaw),sy=std::sin(yaw);
    glm::dmat3 rx{{1,0,0},{0,c,s},{0,-s,c}};
    glm::dmat3 ry{{cy,0,-sy},{0,1,0},{sy,0,cy}};
    auto v=ry*rx*glm::dvec3{offset,8};return glm::normalize(v)*speed;
}
}

TEST_CASE("calcSpread per cycle zero based pellets cache mutations and unchanged ammo gate") {
    SpreadFixture f(R"(return {
      shoot=function(a) a:cacheScriptData({n=0});a:shootOnce(true) end,
      calcSpread=function(a,i,v)
        local c=a:getCachedScriptData();assert(c.n==i and v==2.5);c.n=c.n+1
        return {i-2,c.n}
      end})");
    f.data.bullet.bulletAmount=5;f.shoot();REQUIRE(f.results.size()==5);
    for(int i=0;i<5;++i){CHECK(f.results[i].status==gun::SpreadStatus::Override);CHECK(f.results[i].offset==glm::dvec2{i-2,i+1});}
    CHECK(f.ammo==9);CHECK(f.cycles==1);CHECK(f.warnings.empty());
}
TEST_CASE("calcSpread absent nil non table use default including normal shotgun") {
    for(auto source:{"return {}","return {calcSpread=function() return nil end}","return {calcSpread=function() return 1 end}","return {calcSpread=function() return false end}","return {calcSpread=function() return 'text' end}"}) {
        SpreadFixture f(source);f.data.bullet.bulletAmount=8;f.shoot();REQUIRE(f.results.size()==8);
        for(auto r:f.results)CHECK(r.status==gun::SpreadStatus::Default);
        CHECK(f.ammo==9);CHECK(f.warnings.empty());
    }
    SpreadFixture noScript("return {}");noScript.data.script.reset();CHECK(noScript.spread().status==gun::SpreadStatus::Default);
}
TEST_CASE("calcSpread malformed tables and callback errors stop once after ammo without retry") {
    for(auto value:{"{}","{1}","{true,2}","{'bad',2}","{0/0,2}","{math.huge,0}","{0,-math.huge}"}) {
        SpreadFixture f(std::string("return {calcSpread=function(a,i) if i==2 then return ")+value+" end return {i,0} end}");
        f.data.bullet.bulletAmount=8;f.shoot();REQUIRE(f.results.size()==3);CHECK(f.results[2].status==gun::SpreadStatus::Error);CHECK(f.ammo==9);
        f.shoot();CHECK(f.ammo==8);CHECK(f.warnings.size()==1);
    }
    for(auto source:{"return {calcSpread=false}","return {calcSpread=function() error('broken') end}","return setmetatable({}, {__index=function() error('lookup') end})","return {calcSpread=function() return setmetatable({}, {__index=function() error('table lookup') end}) end}"}) {
        SpreadFixture f(source);CHECK(f.spread().status==gun::SpreadStatus::Error);CHECK(f.warnings.size()==1);
    }
    SpreadFixture numeric("return {calcSpread=function() return {'1.25','-2.5',999} end}");CHECK(numeric.spread().offset==glm::dvec2{1.25,-2.5});
}
TEST_CASE("calcSpread budget protects lookup return metatable runaway and recursive actions") {
    for(auto source:{"return {calcSpread=function() while true do end end}","return setmetatable({}, {__index=function() while true do end end})","return {calcSpread=function() return setmetatable({}, {__index=function() while true do end end}) end}","return {calcSpread=function(a) a:shootOnce(false) end}","return {calcSpread=function(a) a:safeAsyncTask(function() return false end,0,0,1) end}"}) {
        SpreadFixture f(source);CHECK(f.spread().status==gun::SpreadStatus::Error);CHECK(f.cycles==0);CHECK(f.warnings.size()==1);
    }
    SpreadFixture f("return {calcSpread=function() return {0,0} end}");auto a=f.api();gun::SpreadBudget b;
    b.remaining=0;CHECK(f.logic->calcSpread(a,0,1,b).status==gun::SpreadStatus::Error);
    b={};b.calls=gun::SpreadBudget::MaxCalls;CHECK(f.logic->calcSpread(a,0,1,b).status==gun::SpreadStatus::Error);
    b={};CHECK(f.logic->calcSpread(a,0,std::numeric_limits<float>::infinity(),b).status==gun::SpreadStatus::Error);
}
TEST_CASE("calcSpread shared instruction budget and cache writes before error persist") {
    SpreadFixture expensive("return {calcSpread=function(a,i) local n=0 for j=1,10000 do n=n+j end return {i,n} end}");
    auto a=expensive.api();gun::SpreadBudget budget;int passed=0;
    for(int i=0;i<100;++i) {
        auto r=expensive.logic->calcSpread(a,i,0,budget);
        if(r.status==gun::SpreadStatus::Error)break;
        ++passed;
    }
    CHECK(passed>0);CHECK(passed<100);CHECK(budget.remaining<gun::SpreadBudget::Instructions);
    SpreadFixture cache(R"(return {calcSpread=function(a,i)
        if i==0 then a:cacheScriptData({value=7}); error('after write') end
        return {a:getCachedScriptData().value,i}
    end})");
    CHECK(cache.spread(0).status==gun::SpreadStatus::Error);CHECK(cache.spread(1).offset==glm::dvec2{7,1});
    SpreadFixture recovery("return {calcSpread=function(a,i) if i==0 then while true do end end return {i,0} end}");
    CHECK(recovery.spread(0).status==gun::SpreadStatus::Error);
    CHECK(recovery.spread(1).offset==glm::dvec2{1,0});
    SpreadFixture brokenBurst("return {calcSpread=function(a,i) if i==2 then error('stop cycle') end return {i,0} end}");
    brokenBurst.data.bullet.bulletAmount=5;brokenBurst.data.burst.count=3;brokenBurst.data.burst.bpm=600;
    auto burstApi=brokenBurst.api();burstApi.fireMode=pack::FireMode::Burst;brokenBurst.logic->shoot(burstApi);
    brokenBurst.now=1000;brokenBurst.logic->tickTasks(1);
    CHECK(brokenBurst.cycles==1);CHECK(brokenBurst.results.size()==3);CHECK(brokenBurst.ammo==9);
}
TEST_CASE("calcSpread delayed shoot cancellation death switch and per actual burst cycle") {
    auto source=R"(return {shoot=function(a) a:safeAsyncTask(function() a:shootOnce(false);return false end,300,0,1) end,
        calcSpread=function(a,i) return {i,0} end})";
    for(int cancel:{0,1,2}) {
        SpreadFixture f(source);f.data.bullet.bulletAmount=4;f.shoot();CHECK(f.results.empty());
        if(cancel==1)f.alive=false;if(cancel==2)f.held=false;
        f.now=301;f.logic->tickTasks(1);
        CHECK(f.results.size()==(cancel?0:4));CHECK(f.ammo==10);
    }
    SpreadFixture burst("return {calcSpread=function(a,i) return {i,0} end}");burst.data.bullet.bulletAmount=3;
    burst.data.burst.count=3;burst.data.burst.bpm=600;auto a=burst.api();a.fireMode=pack::FireMode::Burst;
    burst.logic->shoot(a);burst.now=1000;burst.logic->tickTasks(1);CHECK(burst.cycles==3);REQUIRE(burst.results.size()==9);
    for(int i=0;i<9;++i)CHECK(burst.results[i].offset.x==i%3);
}
TEST_CASE("calcSpread rotation offset units signs order and pointwise Java matrix comparison") {
    for(auto r:{glm::dvec2{0,0},{90,0},{-90,0},{0,90},{30,45},{-45,-123},{180,270}})
        for(auto offset:{glm::dvec2{0,0},{1,0},{0,1},{-4,3},{20,-30}}) {
            auto result=gun::scriptedSpreadDirection(r,offset);REQUIRE(result);
            CHECK(glm::length(*result-oracle(r,offset,1))<1e-12);
        }
    auto horizontal=*gun::scriptedSpreadDirection({0,0},{8,0});CHECK(horizontal.x==doctest::Approx(std::sqrt(.5)));CHECK(horizontal.z==doctest::Approx(std::sqrt(.5)));
    std::mt19937 rng{452};std::uniform_real_distribution<double> angle(-360,360),off(-100,100);
    for(int i=0;i<10000;++i){glm::dvec2 r{angle(rng),angle(rng)},o{off(rng),off(rng)};auto d=gun::scriptedSpreadDirection(r,o);REQUIRE(d);CHECK(glm::length(*d*3.-oracle(r,o,3))<1e-12);}
    CHECK(gun::scriptedSpreadDirection({0,0},{1e308,-1e308}));CHECK_FALSE(gun::scriptedSpreadDirection({0,0},{NAN,0}));CHECK_FALSE(gun::scriptedSpreadDirection({INFINITY,0},{0,0}));
    CHECK(gun::pendingShooterInheritance()==glm::dvec3{0}); // existing approved Bedrock difference remains
}

TEST_CASE("calcSpread read only installed blade scripts smoke when user packs exist") {
    std::filesystem::path root="F:/Games/Minecraft/LeviLauncher/versions/1.26.51.01-LeviLamina/mods/tacz/gunpacks";
    if(!std::filesystem::exists(root))return;
    std::vector<std::unique_ptr<pack::PackSource>> sources;
    for(auto const& p:std::filesystem::directory_iterator(root))if(p.is_directory())sources.push_back(pack::openFolderPack(p.path()));
    pack::GunPackRegistry packs;packs.load(std::move(sources),[](auto const&){},[](auto const&){});
    int64_t now=0;
    std::vector<std::string>warnings;lua::GunLogic logic(packs,[&](auto const&w){warnings.push_back(w);},[&]{return now;});
    int64_t key=0;
    for(std::string id:{"cyber_armorer:mantis_blade","cyber_armorer:mantis_blade_maxtac","sfms:katana","sfms:sword_life","sfms:emergency_baton","sfms:trident_dea"}) {
        auto parsed=pack::ResourceId::parse(id);auto gun=packs.gun(*parsed);REQUIRE(gun);CAPTURE(id);
        lua::ScriptApi a;a.data=&gun->data;a.gunId=*parsed;a.shooterKey=++key;
        a.ammo={1,false};a.maxAmmo=1;a.fireMode=pack::FireMode::Semi;
        a.wallClock=[&]{return now;};a.previousShot=[&]{return now;};
        int calls=0,overrides=0,defaults=0;
        a.prepareRound=[&](auto&,bool){return [&]{
            gun::SpreadBudget budget;
            for(int i=0;i<gun->data.bullet.bulletAmount;++i) {
                auto result=logic.calcSpread(a,i,0,budget);
                CHECK(result.status!=gun::SpreadStatus::Error);
                overrides+=result.status==gun::SpreadStatus::Override;
                defaults+=result.status==gun::SpreadStatus::Default;
                ++calls;
            }
            return true;
        };};
        logic.shoot(a);
        if(parsed->ns=="cyber_armorer") {
            CHECK(calls==0);
            for(int tick=0;tick<4;++tick){logic.tickHeat(a,0);CHECK(calls==0);}
            logic.tickHeat(a,0);CHECK(calls==gun->data.bullet.bulletAmount);
            for(int attack=0;attack<2;++attack){logic.shoot(a);for(int tick=0;tick<5;++tick)logic.tickHeat(a,0);}
            CHECK(calls==4*gun->data.bullet.bulletAmount); // third attack has two distinct cycles
        } else for(int tick=0;tick<100;++tick){now+=50;logic.tickTasks(key);}
        CHECK(calls>=gun->data.bullet.bulletAmount);
        if(id=="sfms:trident_dea") {
            // Author's light thrust deliberately returns nil (spread=0).
            CHECK(overrides==0);CHECK(defaults==gun->data.bullet.bulletAmount);
            a.aimingProgress=1;
            for(int attack=0;attack<2;++attack) {
                logic.shoot(a);
                for(int tick=0;tick<1000;++tick){now+=50;logic.tickTasks(key);}
            }
            CHECK(overrides==4*gun->data.bullet.bulletAmount);
            CHECK(defaults==6*gun->data.bullet.bulletAmount);
        } else CHECK(defaults==0);
        logic.removeShooter(key); // retire closures before their scoped fixture references
    }
    for(auto const&w:warnings)MESSAGE(w);CHECK(warnings.empty());
}
