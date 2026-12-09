#include <doctest/doctest.h>
#include <array>
#include <random>
#include "gun/BulletKnockback.h"
#include "gun/BulletPhysics.h"
#include "gun/BulletHit.h"
#include "gun/CycleTasks.h"
#include "gun/ShootRules.h"

using namespace tacz;
namespace kb=gun::bulletknockback;

TEST_CASE("Bullet knockback pointwise vanilla formula including resistance ground and Y cap") {
    std::mt19937 rng{454};
    std::uniform_real_distribution<double> random(-2,2),unit(0,1);
    for(int i=0;i<2000;++i) {
        glm::dvec3 before{random(rng),random(rng),random(rng)};
        glm::dvec2 ratio{random(rng),random(rng)};
        double strength=unit(rng),resistance=unit(rng);
        bool ground=i%2;
        double s=strength*(1-resistance),angle=std::atan2(ratio.y,ratio.x);
        glm::dvec3 java{before.x*.5-std::cos(angle)*s,
            ground ? std::min(.4,before.y*.5+s) : before.y,
            before.z*.5-std::sin(angle)*s};
        auto result=kb::velocity(before,strength,resistance,ratio,ground);
        REQUIRE(result);CHECK(glm::length(*result-java)<1e-12);
    }
    auto capped=kb::velocity({0,2,0},1,0,{0,-1},true);REQUIRE(capped);CHECK(capped->y==.4);
    auto air=kb::velocity({0,-.3,0},1,0,{0,-1},false);REQUIRE(air);CHECK(air->y==-.3);
    CHECK_FALSE(kb::velocity({1,2,3},0,0,{0,-1},true));
    CHECK_FALSE(kb::velocity({1,2,3},.1,1,{0,-1},true));
}

TEST_CASE("Bullet knockback attacker position ratio differs from pellet direction and yaw") {
    CHECK(kb::ratio({3,100,4},{0,-30,0},{9,9})==glm::dvec2{3,4});
    CHECK(kb::ratio({0,100,0},{0,-30,0},{.01,0})==glm::dvec2{.01,0});
    auto v=kb::velocity({0,0,0},.1,0,{3,4},true);REQUIRE(v);
    CHECK(v->x==doctest::Approx(-.06));CHECK(v->z==doctest::Approx(-.08));CHECK(v->y==.1);
}

TEST_CASE("Bullet knockback same tick positive hurt parts recur rather than multiply or deduplicate") {
    for(int parts:{1,2}) for(int pellets:{1,4,5,9,20}) for(double resistance:{0.,.5,1.}) {
        glm::dvec3 v{0};int accepted=0;
        for(int i=0;i<pellets*parts;++i) {
            ++accepted; // each positive accepted hurt; no target-per-tick dedup
            if(auto result=kb::velocity(v,.1,resistance,{0,-1},true)) v=*result;
        }
        double closedForm=.2*(1-resistance)*(1-std::pow(.5,accepted));
        CHECK(v.z==doctest::Approx(closedForm));CHECK(v.y==doctest::Approx(closedForm));
        CHECK(accepted==parts*pellets);
    }
    // Ground flag is re-read per part: hurt may lift the target between parts.
    auto first=kb::velocity({0,0,0},.1,0,{0,-1},true);REQUIRE(first);
    auto second=kb::velocity(*first,.1,0,{0,-1},false);REQUIRE(second);
    CHECK(second->z==doctest::Approx(.15));CHECK(second->y==doctest::Approx(.1));
    // Rejected/zero parts never enter velocity(), retaining the approved damage gate.
}

TEST_CASE("Blade range independent Java tick oracle keeps first scan and life minus one boundary") {
    struct Input {float speed,life,friction;double range;};
    for(auto input:std::array<Input,5>{{{15,.18f,.01f,2.9850000143051147},
        {60,.1f,0,6},{60,.1f,0,6},{60,.1f,0,6},{70,.1f,0,7}}}) {
        pack::GunData data;data.bullet.speed=input.speed;data.bullet.life=input.life;
        data.bullet.friction=input.friction;data.bullet.gravity=0;
        double javaVelocity=static_cast<float>(input.speed*2/20);
        auto motion=gun::BulletMotion::launchWithVelocity(data.bullet,{0,0,0},{0,0,gun::bulletSpeedPerTick(data,{})});
        int tickCount=0;double position=0;
        bool alive=true;
        while(alive) {
            ++tickCount;
            CHECK(motion.pos.z==doctest::Approx(position));
            CHECK(motion.next().z==doctest::Approx(position+javaVelocity));
            position+=javaVelocity;
            javaVelocity*=static_cast<double>(1.f-input.friction);
            alive=motion.step();
            CHECK(alive==(tickCount < static_cast<int>(input.life*20)-1));
        }
        CHECK(position==doctest::Approx(input.range));
        CHECK(tickCount==std::max(1,static_cast<int>(input.life*20)-1));
    }
}

TEST_CASE("Katana segment oracle distinguishes path length from target center and diagonal spread") {
    pack::GunData data;data.bullet.speed=15;data.bullet.life=.18f;data.bullet.friction=.01f;data.bullet.gravity=0;
    for(double distance:{2.,2.5,3.,3.3}) {
        auto motion=gun::BulletMotion::launchWithVelocity(data.bullet,{0,1,0},{0,0,gun::bulletSpeedPerTick(data,{})});
        gun::Box box{{-.3,0,distance-.3},{.3,2,distance+.3}};
        bool hit=false;
        do { hit|=gun::clip(box,motion.pos,motion.next()).has_value(); } while(motion.step());
        CHECK(hit==(distance-.3<=2.9850000143051147));
    }
    // A stationary zero-width front face at 3m is beyond the two scans.
    CHECK_FALSE(gun::clip({{-.3,0,3},{.3,2,3.6}},{0,1,1.5},{0,1,2.9850000143051147}));
}

TEST_CASE("Bullet clip matches Java entering planes edge epsilon strict endpoint and tiny motion") {
    auto scan=gun::bulletScanBox({0,1,0},{-2,0,3});
    CHECK(scan.min==glm::dvec3{-3.03125,0,-1.03125});
    CHECK(scan.max==glm::dvec3{1.03125,2.0625,4.03125});
    gun::Box box{{0,0,1},{1,2,2}};
    CHECK(gun::clip(box,{-5e-8,1,0},{-5e-8,1,3}));
    CHECK_FALSE(gun::clip(box,{-2e-7,1,0},{-2e-7,1,3}));
    CHECK_FALSE(gun::clip(box,{.5,1,0},{.5,1,1}));
    CHECK_FALSE(gun::clip(box,{.5,1,1},{.5,1,3}));
    CHECK_FALSE(gun::clip(box,{.5,1,1-2e-8},{.5,1,1+2e-8}));
    std::mt19937 rng{5454};std::uniform_real_distribution<double> random(-4,4);
    for(int n=0;n<10000;++n) {
        glm::dvec3 from{random(rng),random(rng),random(rng)},to{random(rng),random(rng),random(rng)};
        auto delta=to-from;double expected=1;
        // Independent six-plane oracle: discard outgoing planes by their normal.
        for(int axis=0;axis<3;++axis)for(int side=0;side<2;++side) {
            double normal=side ? 1 : -1;
            if (normal*delta[axis]>=-1e-7)continue;
            double t=((side ? box.max[axis] : box.min[axis])-from[axis])/delta[axis];
            if(t<=0 || t>=expected)continue;
            auto point=from+t*delta;bool valid=true;
            for(int j=0;j<3;++j)if(j!=axis)valid&=point[j]>box.min[j]-1e-7 && point[j]<box.max[j]+1e-7;
            if(valid)expected=t;
        }
        auto result=gun::clip(box,from,to);
        CHECK(result.has_value()==(expected<1));
        if(result)CHECK(glm::length(*result-(from+expected*delta))<1e-12);
    }
}

TEST_CASE("Blade safeAsyncTask oracle matches Java cumulative elapsed not ceil delay to ticks") {
    struct Input {int delay,bedrock,java;};
    for(auto input:std::array<Input,7>{{{300,150,110},{600,250,160},{700,250,200},
        {4000,650,450},{6000,750,550},{7000,850,600},{8000,900,650}}}) {
        CAPTURE(input.delay);
        int64_t now=1000,onceAt=-1,twiceAt=-1;
        gun::CycleTasks once([&]{return now;}),twice([&]{return now;});
        once.add([&]{onceAt=now-1000;return false;},input.delay,0,1,gun::CycleTasks::Kind::Async);
        twice.add([&]{twiceAt=now-1000;return false;},input.delay,0,1,gun::CycleTasks::Kind::Async);
        for(int t=0;t<=1200;t+=50) {
            now=1000+t;if(t>0)once.tick();twice.tick();
            now+=10;twice.tick();
        }
        CHECK(onceAt==input.bedrock);CHECK(twiceAt==input.java);
    }
}

TEST_CASE("Ordinary bullet knockback zero is unchanged and shotgun positive strength is explicit") {
    CHECK(kb::applyPart(true,true,true,1));
    CHECK_FALSE(kb::applyPart(false,true,true,1));
    CHECK_FALSE(kb::applyPart(true,false,true,1));
    CHECK_FALSE(kb::applyPart(true,true,false,1));
    CHECK_FALSE(kb::applyPart(true,true,true,0));
    CHECK_FALSE(kb::applyPart(true,true,true,-1));
    CHECK_FALSE(kb::velocity({.3,.2,-.1},0,0,{0,1},true)); // installed AK47=0
    auto shotgun=kb::velocity({0,0,0},.15f,0,{0,-1},true);REQUIRE(shotgun);
    CHECK(shotgun->z==doctest::Approx(.15));
    // No explosion helpers are used: the existing ExplosionTests own that path.
    CHECK(kb::enabled.load());CHECK_FALSE(kb::diagnostic.load());
}
