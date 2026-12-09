#include <doctest/doctest.h>
#include <filesystem>
#include <fstream>
#include <limits>
#include "gun/RecoilPush.h"
#include "pack/GunPackParser.h"
#include "pack/GunPackLoader.h"

using namespace tacz;
namespace {
gun::RecoilPushPose ground{true,false,true};
void vectorNear(glm::dvec3 actual, glm::dvec3 expected) {
    CHECK(actual.x == doctest::Approx(expected.x).epsilon(1e-10));
    CHECK(actual.y == doctest::Approx(expected.y).epsilon(1e-10));
    CHECK(actual.z == doctest::Approx(expected.z).epsilon(1e-10));
}
}

TEST_CASE("Recoil push absent null and empty object retain Java defaults") {
    for (auto j : {nlohmann::json::object(), nlohmann::json{{"recoil_push",nullptr}}}) {
        auto data=pack::parseGunData(j);
        CHECK_FALSE(data.recoilPush);
        CHECK_FALSE(gun::recoilPushMotion(data.recoilPush,ground,1,{0,0,1},{1,2,3}));
    }
    auto data=pack::parseGunData({{"recoil_push",nlohmann::json::object()}});
    REQUIRE(data.recoilPush);
    auto const& p=*data.recoilPush;
    CHECK(p.groundStrength==0); CHECK(p.airStrength==0);
    CHECK_FALSE(p.sneakStrength); CHECK_FALSE(p.crawlStrength);
    CHECK_FALSE(p.perProjectile); CHECK(p.projectileMultiplier==1);
    CHECK_FALSE(gun::recoilPushMotion(data.recoilPush,ground,1,{0,0,1},{1,2,3}));
}

TEST_CASE("Recoil push pose precedence fallbacks and native crawl ground adaptation") {
    pack::GunRecoilPushData data{.05,.25};
    auto pose=ground;
    CHECK(gun::recoilPushStrength(data,pose,1).value==.05);
    pose.sneaking=true;
    CHECK(gun::recoilPushStrength(data,pose,1).value==.05);
    CHECK(gun::recoilPushStrength(data,pose,1).type==gun::RecoilPushType::Sneak);
    pose.crawling=true; pose.onGround=false;
    CHECK(gun::recoilPushStrength(data,pose,1).value==.05);
    CHECK(gun::recoilPushStrength(data,pose,1).type==gun::RecoilPushType::Crawl);
    data.sneakStrength=.025; data.crawlStrength=0;
    CHECK(gun::recoilPushStrength(data,pose,1).value==0);
    pose.swimming=true;
    CHECK(gun::recoilPushStrength(data,pose,1).value==.25);
    CHECK(gun::recoilPushStrength(data,pose,1).type==gun::RecoilPushType::Air);
    pose.crawling=false;
    CHECK(gun::recoilPushStrength(data,pose,1).value==.25); // air beats sneak
    pose.onGround=true;
    CHECK(gun::recoilPushStrength(data,pose,1).value==.025);
    pose.sneaking=false;
    CHECK(gun::recoilPushStrength(data,pose,1).type==gun::RecoilPushType::Ground);
    for (bool player : {false,true}) for (bool passenger : {false,true}) {
        pose.player=player; pose.passenger=passenger;
        CHECK(gun::recoilPushMotion(data,pose,1,{0,0,1},{0,0,0}).has_value()==(player && !passenger));
    }
}

TEST_CASE("Recoil push clamps individual strength before projectile scaling then final value") {
    pack::GunRecoilPushData data{10,10}; data.perProjectile=true; data.projectileMultiplier=.1;
    CHECK(gun::recoilPushStrength(data,ground,1).value==doctest::Approx(.4)); // clamp first, not 1
    data.groundStrength=.05; data.projectileMultiplier=.35;
    for (int pellets : {-3,0,1,8})
        CHECK(gun::recoilPushStrength(data,ground,pellets).value==doctest::Approx(.05*std::max(pellets,1)*.35));
    data.projectileMultiplier=-1;
    CHECK(gun::recoilPushStrength(data,ground,8).value==0);
    data.perProjectile=false;
    CHECK(gun::recoilPushStrength(data,ground,8).value==.05);
    data.perProjectile=true; data.projectileMultiplier=100;
    CHECK(gun::recoilPushStrength(data,ground,8).value==4);
    data.groundStrength=-10;
    CHECK(gun::recoilPushStrength(data,ground,8).value==0);
    data.projectileMultiplier=std::numeric_limits<double>::max();
    CHECK(gun::recoilPushStrength(data,ground,std::numeric_limits<int>::max()).value==0);
    data.groundStrength=.05;
    CHECK(gun::recoilPushStrength(data,ground,std::numeric_limits<int>::max()).value==4);
}

TEST_CASE("Recoil push rejects nonfinite fields at parse and application boundaries") {
    for (auto field : {"ground_strength","air_strength","sneak_strength","crawl_strength","projectile_multiplier"}) {
        for (auto text : {"NaN","Infinity","-Infinity"}) {
            nlohmann::json j={{"recoil_push",{{field,text}}}};
            CHECK_THROWS_AS(pack::parseGunData(j),pack::ParseError);
        }
        nlohmann::json j={{"recoil_push",{{field,std::numeric_limits<double>::infinity()}}}};
        CHECK_THROWS_AS(pack::parseGunData(j),pack::ParseError);
    }
    for (double invalid : {std::numeric_limits<double>::quiet_NaN(),std::numeric_limits<double>::infinity(),-std::numeric_limits<double>::infinity()}) {
        for (int field=0;field<5;++field) {
            pack::GunRecoilPushData data{.05,.25};
            if (field==0) data.groundStrength=invalid;
            if (field==1) data.airStrength=invalid;
            if (field==2) data.sneakStrength=invalid;
            if (field==3) data.crawlStrength=invalid;
            if (field==4) data.projectileMultiplier=invalid;
            CHECK_FALSE(gun::finiteRecoilPush(data));
            CHECK_FALSE(gun::recoilPushMotion(data,ground,1,{0,0,1},{0,0,0}));
        }
        pack::GunRecoilPushData data{.05,.25};
        CHECK_FALSE(gun::recoilPushMotion(data,ground,1,{invalid,0,1},{0,0,0}));
        CHECK_FALSE(gun::recoilPushMotion(data,ground,1,{0,0,1},{0,invalid,0}));
    }
    auto nullable=pack::parseGunData({{"recoil_push",{{"ground_strength",.1},{"sneak_strength",nullptr},{"crawl_strength",nullptr}}}});
    CHECK(gun::recoilPushStrength(*nullable.recoilPush,{true,false,true,true,true},1).value==.1);
}

TEST_CASE("Recoil push invalid data produces one loader diagnostic per file") {
    struct Source final : pack::PackSource {
        std::string label="synthetic-recoil-push";
        std::string const& name() const override { return label; }
        std::vector<std::string> list(std::string_view prefix) const override {
            return prefix=="data/" ? std::vector<std::string>{"data/fixture/data/guns/invalid.json"} : std::vector<std::string>{};
        }
        std::optional<std::string> read(std::string_view path) const override {
            if (path=="gunpack.meta.json") return R"({"namespace":"fixture"})";
            if (path=="data/fixture/data/guns/invalid.json")
                return R"({"recoil_push":{"ground_strength":"NaN","air_strength":"Infinity"}})";
            return {};
        }
    };
    pack::GunPackRegistry registry;
    std::vector<std::unique_ptr<pack::PackSource>> sources; sources.push_back(std::make_unique<Source>());
    std::vector<std::string> warnings;
    registry.load(std::move(sources),[](auto const&) {},[&](auto const& text) { warnings.push_back(text); });
    REQUIRE(warnings.size()==1);
    CHECK(warnings[0].find("recoil_push")!=std::string::npos);
    CHECK(warnings[0].find("finite")!=std::string::npos);
}

TEST_CASE("Recoil push shares unspread round direction and adds per-tick velocity including pitch") {
    pack::GunRecoilPushData data{.25,.25};
    std::vector<std::pair<glm::dvec2,glm::dvec3>> samples{
        {{0,0},{0,0,1}}, {{0,90},{-1,0,0}}, {{0,180},{0,0,-1}}, {{0,270},{1,0,0}},
        {{-90,45},{0,1,0}}, {{90,225},{0,-1,0}},
        {{0,45},{-std::sqrt(.5),0,std::sqrt(.5)}},
        {{0,135},{-std::sqrt(.5),0,-std::sqrt(.5)}},
        {{0,225},{std::sqrt(.5),0,-std::sqrt(.5)}},
        {{0,315},{std::sqrt(.5),0,std::sqrt(.5)}}};
    for (auto const& [rotation,expected] : samples) {
        gun::AuthInputRing input;
        input.receive({{0,1.62,0},rotation});
        auto round=gun::roundAim(input,{99,99,99},{10,20},1.62);
        vectorNear(round.direction,expected);
        CHECK(glm::length(round.direction)==doctest::Approx(1));
        auto motion=gun::recoilPushMotion(data,ground,8,round.direction,{1,2,3});
        REQUIRE(motion);
        vectorNear(motion->velocity,glm::dvec3{1,2,3}-expected*.25);
        // Changing the input later cannot change this round's pellets or push.
        input.receive({{10,10,10},{20,30}});
        vectorNear(round.direction,expected);
        auto next=gun::recoilPushMotion(data,ground,8,round.direction,motion->velocity);
        REQUIRE(next); vectorNear(next->velocity,glm::dvec3{1,2,3}-expected*.5);
    }
}

TEST_CASE("Recoil push M107 M95 read-only Java 1.2 default data and old pack stays disabled") {
    auto root=std::filesystem::path(TACZ_PROJECT_DIR)/"_reference/TACZ-1.2.0/src/main/resources/assets/tacz/custom/tacz_default_gun/data/tacz/data/guns";
    for (auto name : {"m107_data.json","m95_data.json"}) {
        std::ifstream file(root/name); REQUIRE(file.good());
        std::string text((std::istreambuf_iterator<char>(file)),{});
        auto gun=pack::parseGunData(pack::parseJsonText(text)); REQUIRE(gun.recoilPush);
        auto const& data=*gun.recoilPush;
        CHECK(data.groundStrength==.05); CHECK(data.airStrength==.25);
        CHECK(data.sneakStrength==.025); CHECK(data.crawlStrength==0);
        CHECK_FALSE(data.perProjectile); CHECK(data.projectileMultiplier==1);
        CHECK(gun::recoilPushStrength(data,ground,gun.bullet.bulletAmount).value==.05);
        CHECK(gun::recoilPushStrength(data,{true,false,false},1).value==.25);
        CHECK(gun::recoilPushStrength(data,{true,false,true,true},1).value==.025);
        CHECK(gun::recoilPushStrength(data,{true,false,false,true,true},1).value==0);
    }
    auto legacy=pack::parseGunData({{"recoil",{{"pitch",nlohmann::json::array()}}}});
    CHECK_FALSE(legacy.recoilPush);
}
