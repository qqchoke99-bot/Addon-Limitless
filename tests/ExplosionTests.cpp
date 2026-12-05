#include <doctest/doctest.h>

#include <limits>
#include <set>
#include <tuple>

#include "gun/Explosion.h"
#include "gun/BulletPhysics.h"

using namespace tacz;

TEST_CASE("Explosion damage is Java linear falloff, not vanilla explosion damage") {
    CHECK(gun::explosion::damage(50,0,5)==50);
    CHECK(gun::explosion::damage(50,2.5,5)==25);
    CHECK(gun::explosion::damage(50,5,5)==0);
    CHECK(gun::explosion::damage(50,5.01,5)==0);
    CHECK(gun::explosion::damage(50,0,0)==0);
    CHECK(gun::explosion::damage(50,0,-1)==0);
    CHECK(gun::explosion::attenuation(std::numeric_limits<double>::infinity(),5)==0);
    for (int i=0;i<=500;++i)
        CHECK(gun::explosion::damage(50,i/100.0,5)==doctest::Approx(50-i/10.0));
}
TEST_CASE("Explosion uses all fifteen Java visibility points and the nearest clear one") {
    gun::Box box{{2,-1,-1},{4,1,1}};
    auto samples=gun::explosion::samples(box);
    std::set<std::tuple<double,double,double>> unique;
    for (auto p:samples) unique.emplace(p.x,p.y,p.z);
    CHECK(unique.size()==15);
    CHECK(samples[14]==glm::dvec3(3,0,0));
    CHECK(gun::explosion::nearestVisibleDistance(glm::dvec3(0),box,5,[](auto) { return true; })==2);
    CHECK(gun::explosion::nearestVisibleDistance(glm::dvec3(0),box,5,[](auto) { return false; })==10);
    auto distance=gun::explosion::nearestVisibleDistance(glm::dvec3(0),box,5,[](auto p) { return p.x==4; });
    CHECK(distance==4);
    CHECK(gun::explosion::damage(50,distance,5)==doctest::Approx(10));
    auto scan=gun::explosion::scanBox({0.2,1.9,-0.2},2);
    CHECK(scan.min==glm::dvec3(-3,-2,-4));
    CHECK(scan.max==glm::dvec3(3,4,2));
}
TEST_CASE("Explosion impulse uses power times doubled radius and blast protection") {
    auto impulse=gun::explosion::impulse({3,0,4},50,5,2.5,0);
    CHECK(impulse.x==doctest::Approx(0.3));
    CHECK(impulse.z==doctest::Approx(0.4));
    auto protectedImpulse=gun::explosion::impulse({3,0,4},50,5,2.5,4);
    CHECK(protectedImpulse.x==doctest::Approx(0.12));
    CHECK(protectedImpulse.z==doctest::Approx(0.16));
    CHECK(gun::explosion::impulse(glm::dvec3(0),50,5,0,0)==glm::dvec3(0));
    CHECK(gun::explosion::impulse({1,0,0},50,5,5,0)==glm::dvec3(0));
}
TEST_CASE("Explosion delay counts from launch and detonates after countdown reaches zero") {
    CHECK(gun::explosion::delayTicks(30)==600);
    CHECK(gun::explosion::delayTicks(0)==1);
    CHECK(gun::explosion::delayTicks(-1)==INT_MAX);
    CHECK(gun::explosion::delayTicks(-0.01f)==1); // Java truncates toward zero before testing sign.
    CHECK(gun::explosion::delayTicks(std::numeric_limits<float>::infinity())==INT_MAX);
    CHECK(gun::explosion::delayTicks(std::numeric_limits<float>::quiet_NaN())==1);
    int delay=gun::explosion::delayTicks(0.1f);
    CHECK_FALSE(gun::explosion::fuseDue(delay));
    CHECK(delay==1);
    CHECK_FALSE(gun::explosion::fuseDue(delay));
    CHECK(delay==0);
    CHECK(gun::explosion::fuseDue(delay));
    pack::BulletData data; data.life=1;
    auto motion=gun::BulletMotion::launch(data,glm::dvec3(0),{1,0,0});
    delay=gun::explosion::delayTicks(30);
    while (motion.step()) CHECK_FALSE(gun::explosion::fuseDue(delay));
    CHECK(delay>0); // Expiration removes the bullet, it does not force an explosion.
}
TEST_CASE("Explosive ammo stops after the first entity regardless of configured pierce") {
    CHECK(gun::explosion::stopsAfterEntity(true,99));
    CHECK(gun::explosion::stopsAfterEntity(true,0));
    CHECK_FALSE(gun::explosion::stopsAfterEntity(false,99));
    CHECK_FALSE(gun::explosion::stopsAfterEntity(false,1));
    CHECK(gun::explosion::stopsAfterEntity(false,0));
}
