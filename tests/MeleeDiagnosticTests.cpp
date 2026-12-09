#include <doctest/doctest.h>
#include <random>
#include "gun/Melee.h"
#include "gun/MeleeDiagnostic.h"

using namespace tacz;
namespace m = gun::melee;
namespace {
// Verbatim pre-0.4.59 hit body, retained as a regression oracle.
template<class LineOfSight>
bool oldHit(m::Action const& action, m::Box const& attackerBox, glm::dvec3 eye,
    float pitch, float yaw, m::Box const& targetBox, glm::dvec3 targetEye, LineOfSight&& los) {
    using namespace m;
    if (!validSource(action.values) || !std::isfinite(action.distance) || action.distance <= 0 || action.distance > 16
        || !finite(eye) || !finite(targetEye) || !std::isfinite(pitch) || !std::isfinite(yaw) || !valid(attackerBox)) return false;
    double length = action.distance;
    if (!intersects({attackerBox.min - length, attackerBox.max + length}, targetBox)) return false;
    auto axis = forward(pitch, yaw) * length;
    auto v = targetEye - (eye - axis);
    double r = glm::length(v);
    if (!std::isfinite(r) || r < length) return false;
    double cosine = glm::dot(v, axis) / (r * length);
    if (!std::isfinite(cosine)) return false;
    double degrees = std::acos(std::clamp(cosine, -1.0, 1.0)) * 180.0 / std::numbers::pi;
    return degrees < action.values.rangeAngle / 2.f && los();
}
m::Action action() { return {m::Source::Default,pack::MeleeSourceData{},2.25f,1.f}; }
m::Box box(glm::dvec3 p) { return {p-.3,p+.3}; }
void compare(m::Action const& a,m::Box attacker,glm::dvec3 eye,float pitch,float yaw,m::Box target,glm::dvec3 t,bool visible) {
    int oldCalls=0,hitCalls=0,evalCalls=0,fastCalls=0;
    bool expected=oldHit(a,attacker,eye,pitch,yaw,target,t,[&] { ++oldCalls; return visible; });
    CHECK(m::hit(a,attacker,eye,pitch,yaw,target,t,[&] { ++hitCalls; return visible; })==expected);
    auto evaluated=m::evaluate(a,attacker,eye,pitch,yaw,target,t,[&] { ++evalCalls; return visible; });
    auto fast=m::evaluate(a,attacker,eye,pitch,yaw,target,t,[&] { ++fastCalls; return visible; },false);
    CHECK(evaluated.hit()==expected); CHECK(fast.hit()==expected);
    CHECK(hitCalls==oldCalls); CHECK(evalCalls==oldCalls); CHECK(fastCalls==oldCalls);
    CHECK(evaluated.losCalled==(oldCalls==1)); CHECK(evaluated.stage==fast.stage);
}
}
TEST_CASE("Melee diagnostic old hit oracle 100000 deterministic random points and callback counts") {
    std::mt19937 rng{459}; std::uniform_real_distribution<double> pos(-20,20),offset(-8,8),size(0,4);
    std::uniform_real_distribution<float> angle(-720,720),length(.001f,16.f),cone(.001f,360.f);
    for (int i=0;i<100000;++i) {
        auto a=action(); a.distance=length(rng); a.values.rangeAngle=cone(rng);
        glm::dvec3 eye{pos(rng),pos(rng),pos(rng)},t=eye+glm::dvec3{offset(rng),offset(rng),offset(rng)};
        auto attacker=box(eye); double extent=size(rng);
        compare(a,attacker,eye,angle(rng),angle(rng),{t-extent,t+extent},t,(i%3)!=0);
    }
}
TEST_CASE("Melee diagnostic old hit oracle nextafter inner AABB angle boundaries") {
    auto a=action(); a.values.rangeAngle=180;
    for (double x:{-1.,0.,1.}) for (double z:{-4.5,-2.25,0.,2.85}) {
        for (double near:{std::nextafter(z,-INFINITY),z,std::nextafter(z,INFINITY)})
            for (bool visible:{false,true}) compare(a,box({0,0,0}),{0,0,0},0,0,box({x,0,near}),{x,0,near},visible);
    }
    for (float angle:{std::nextafter(180.f,0.f),180.f,std::nextafter(180.f,360.f)}) {
        a.values.rangeAngle=angle;
        for (bool visible:{false,true}) compare(a,box({0,0,0}),{0,0,0},0,0,box({2.25,0,-2.25}),{2.25,0,-2.25},visible);
    }
}
TEST_CASE("Melee diagnostic old hit oracle invalid nonfinite and extreme inputs") {
    for (double value:{-std::numeric_limits<double>::infinity(),std::numeric_limits<double>::infinity(),std::numeric_limits<double>::quiet_NaN(),-1e300,1e300}) {
        for (int field=0;field<10;++field) {
            auto a=action(); auto attacker=box({0,0,0}),target=box({0,0,1});
            glm::dvec3 eye{0},t{0,0,1}; float pitch=0,yaw=0;
            switch (field) {
            case 0: a.distance=static_cast<float>(value); break;
            case 1: a.values.rangeAngle=static_cast<float>(value); break;
            case 2: a.values.damage=static_cast<float>(value); break;
            case 3: eye.x=value; break;
            case 4: t.y=value; break;
            case 5: pitch=static_cast<float>(value); break;
            case 6: yaw=static_cast<float>(value); break;
            case 7: attacker.min.z=value; break;
            case 8: target.max.z=value; break;
            case 9: target.min.x=target.max.x+1; break;
            }
            compare(a,attacker,eye,pitch,yaw,target,t,true);
        }
    }
    for (float length:{-1.f,0.f,std::numeric_limits<float>::denorm_min(),16.f,std::nextafter(16.f,17.f)}) {
        auto a=action(); a.distance=length;
        compare(a,box({0,0,0}),{0,0,0},0,0,box({0,0,0}),{0,0,0},true);
    }
}
TEST_CASE("Melee diagnostic first failing stage and LOS laziness") {
    auto a=action(); int calls=0; auto los=[&] { ++calls; return false; };
    auto run=[&](glm::dvec3 t,m::Box target) { return m::evaluate(a,box({0,0,0}),{0,0,0},0,0,target,t,los); };
    auto outside=run({1,0,-2.25},box({20,0,0})); CHECK(outside.stage==m::Stage::Aabb);
    CHECK(outside.r==1); CHECK(outside.degrees==doctest::Approx(90)); CHECK(calls==0);
    auto inner=run({0,0,-1},box({0,0,-1})); CHECK(inner.stage==m::Stage::Inner); CHECK(inner.r==1.25); CHECK(inner.degrees==0); CHECK(calls==0);
    auto angle=run({2,0,0},box({2,0,0})); CHECK(angle.stage==m::Stage::Angle); CHECK(calls==0);
    auto blocked=run({0,0,1},box({0,0,1})); CHECK(blocked.stage==m::Stage::Los); CHECK(blocked.losCalled); CHECK_FALSE(blocked.losResult); CHECK(calls==1);
    auto hit=m::evaluate(a,box({0,0,0}),{0,0,0},0,0,box({0,0,1}),{0,0,1},[]{return true;});
    CHECK(hit.stage==m::Stage::Hit); CHECK(hit.hit()); CHECK(hit.losResult);
    CHECK(std::string(m::stageName(hit.stage))=="hit");
}
TEST_CASE("Melee diagnostic strict half angle r equality and undefined angle") {
    auto a=action(); a.values.rangeAngle=180;
    auto right=m::evaluate(a,box({0,0,0}),{0,0,0},0,0,box({1,0,-2.25}),{1,0,-2.25},[]{FAIL("strict boundary called LOS");return true;});
    CHECK(right.stage==m::Stage::Inner); // r=1 < 2.25 takes precedence over angle
    auto equal=m::evaluate(a,box({0,0,0}),{0,0,0},0,0,box({2.25,0,-2.25}),{2.25,0,-2.25},[]{FAIL("strict boundary called LOS");return true;});
    CHECK(equal.r==2.25); CHECK(equal.degrees==90); CHECK(equal.stage==m::Stage::Angle);
    auto zero=m::evaluate(a,box({0,0,0}),{0,0,0},0,0,box({0,0,-2.25}),{0,0,-2.25},[]{return true;});
    CHECK(zero.stage==m::Stage::Inner); CHECK(zero.r==0); CHECK(std::isnan(zero.degrees)); CHECK_FALSE(zero.losCalled);
}
TEST_CASE("Melee diagnostic aligned close target is outside inner sphere for both guns") {
    for (float length:{2.f,2.25f}) {
        auto a=action(); a.distance=length;
        auto e=m::evaluate(a,box({0,0,0}),{0,0,0},0,0,box({0,0,.5}),{0,0,.5},[]{return true;});
        CHECK(e.hit()); CHECK(e.r==length+.5); CHECK(e.degrees==0);
    }
}
TEST_CASE("Melee diagnostic action budget reserves eight targets one truncation and summary") {
    m::DiagnosticBudget b{m::DiagnosticPrefixLines};
    for (unsigned n=0;n<8;++n) CHECK(b.nextTarget()==m::TargetTrace::Target);
    CHECK(b.nextTarget()==m::TargetTrace::Budget);
    for (int n=0;n<256;++n) CHECK(b.nextTarget()==m::TargetTrace::Silent);
    CHECK(b.summary()); CHECK(b.lines==32); CHECK_FALSE(b.summary());
}
TEST_CASE("Melee diagnostic budget is bounded for every transferred line count") {
    for (unsigned used=0;used<=32;++used) {
        m::DiagnosticBudget b{used}; unsigned targets=0,budgets=0;
        for (int n=0;n<256;++n) {
            auto next=b.nextTarget(); targets+=next==m::TargetTrace::Target; budgets+=next==m::TargetTrace::Budget;
        }
        CHECK(targets<=8); CHECK(budgets<=1); CHECK(b.summary()==(used<32)); CHECK(b.lines<=32);
    }
}
