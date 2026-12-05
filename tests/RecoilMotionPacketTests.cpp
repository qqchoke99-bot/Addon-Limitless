#include <doctest/doctest.h>
#include <limits>
#include "gun/RecoilMotionPacket.h"

using namespace tacz;
namespace motion = gun::recoilmotion;

TEST_CASE("Recoil motion notification gates owner life passenger dimension and behavior switch") {
    CHECK(motion::enabled.load());
    for (bool player : {false,true}) for (bool passenger : {false,true})
    for (bool alive : {false,true}) for (bool dead : {false,true})
    for (bool connected : {false,true}) for (bool dimension : {false,true})
    for (bool enabled : {false,true}) for (double strength : {0.0,.025,.05,.25}) {
        auto route = motion::notification(strength,player,passenger,alive,dead,connected,dimension,enabled);
        bool eligible = strength>0 && player && !passenger && alive && !dead && connected && dimension;
        CHECK(route == (!eligible ? motion::Notification::Skip
            : enabled ? motion::Notification::Explicit : motion::Notification::Legacy));
    }
    for (double invalid : {-1.,std::numeric_limits<double>::infinity(),std::numeric_limits<double>::quiet_NaN()})
        CHECK(motion::notification(invalid,true,false,true,false,true,true,true)==motion::Notification::Skip);
}

TEST_CASE("Recoil motion tick prefers native agrees with replay and never offsets input ticks") {
    for (uint64_t tick : {uint64_t{0},uint64_t{2369},std::numeric_limits<uint64_t>::max()}) {
        auto absent=motion::selectTick(tick,{});
        CHECK(absent.value==tick); CHECK(std::string(absent.source)=="PlayerInputTick");
        CHECK(absent.native==tick); CHECK_FALSE(absent.replay);
        auto same=motion::selectTick(tick,tick);
        CHECK(same.value==tick); CHECK(std::string(same.source)=="PlayerInputTick");
        CHECK(same.replay==tick);
    }
    for (auto [native,replay] : {std::pair<uint64_t,uint64_t>{0,2369},{2370,2369},{2368,2369},{2369,0}}) {
        auto different=motion::selectTick(native,replay);
        CHECK(different.value==replay); CHECK(std::string(different.source)=="replayCurrentTick");
        CHECK(different.native==native); CHECK(different.replay==replay);
    }
}

TEST_CASE("Recoil motion sends written float total and readback mismatch cannot change it") {
    pack::GunRecoilPushData data{.05,.25};
    auto before=glm::dvec3{.31,-.0784,-.02};
    auto push=gun::recoilPushMotion(data,{true,false,true},8,{0,0,1},before);
    REQUIRE(push);
    CHECK(push->velocity==before-glm::dvec3{0,0,.05});
    auto written=glm::dvec3{glm::vec3{push->velocity}};
    CHECK(motion::readbackMatches(push->velocity,written));
    CHECK_FALSE(motion::readbackMatches(push->velocity,written+glm::dvec3{0,0,.000001}));
    CHECK_FALSE(motion::readbackMatches(push->velocity,{0,0,-.05})); // impulse is not total
    CHECK_FALSE(motion::readbackMatches(push->velocity,{0,std::numeric_limits<double>::quiet_NaN(),0}));
    auto next=gun::recoilPushMotion(data,{true,false,true},8,{0,0,1},written);
    REQUIRE(next);
    CHECK(next->velocity==written-glm::dvec3{0,0,.05}); // one addition per actual cycle
    CHECK(push->velocity==before-glm::dvec3{0,0,.05}); // mismatch never mutates requested
}

TEST_CASE("Recoil motion legacy A B keeps total while no-push poses never notify") {
    pack::GunRecoilPushData data{.05,.25,.025,0};
    for (auto pose : {gun::RecoilPushPose{true,true,true}, {false,false,true}, {true,false,false,true,true}}) {
        auto push=gun::recoilPushMotion(data,pose,1,{0,0,1},{1,2,3});
        CHECK_FALSE(push);
        CHECK(motion::notification(push ? push->strength : 0,pose.player,pose.passenger,true,false,true,true,true)
            ==motion::Notification::Skip);
    }
    for (auto pose : {gun::RecoilPushPose{true,false,true}, {true,false,false}, {true,false,true,true}}) {
        auto push=gun::recoilPushMotion(data,pose,1,{0,0,1},{1,2,3}); REQUIRE(push);
        for (bool enabled : {false,true}) {
            auto route=motion::notification(push->strength,pose.player,pose.passenger,true,false,true,true,enabled);
            CHECK(route==(enabled ? motion::Notification::Explicit : motion::Notification::Legacy));
            // Legacy and explicit use the identical pre-existing total composition.
            CHECK(push->velocity==glm::dvec3{1,2,3}-glm::dvec3{0,0,1}*push->strength);
        }
    }
}
