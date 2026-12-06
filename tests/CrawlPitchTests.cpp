#include <doctest/doctest.h>
#include <limits>
#include "gun/NativeCrawl.h"
#include "model/Aiming.h"
#include "model/CameraRecoil.h"
#include "model/CrawlPitch.h"

using namespace tacz;
namespace {
// Independent literal oracle for MouseHandlerMixin.java:83-88. The divisor is
// Java's float literal promoted to double, NOT an exact double 0.15.
double javaPitch(double current, double up, double down, double input) {
    double minInput = std::min(0., (-up-current)/double(.15f));
    double maxInput = std::max(0., (down-current)/double(.15f));
    return std::clamp(input,minInput,maxInput);
}
}

TEST_CASE("Crawl pitch degrees agree pointwise with Java mouse units") {
    for (float up : {0.f, 10.f, 45.f, 90.f}) for (float down : {0.f, 30.f, 60.f, 90.f})
        for (double current : {-100., -90., -60., -45., -44.9, -10., 0., 29.9, 30., 60., 90., 100.})
            for (double input : {-10000., -100., -1., 0., 1., 100., 10000.}) {
                CAPTURE(up);
                CAPTURE(down);
                CAPTURE(current);
                CAPTURE(input);
                double expected=javaPitch(current,up,down,input)*double(.15f);
                CHECK(model::javaCrawlPitchInput(input,current,{up,down})==javaPitch(current,up,down,input));
                CHECK(model::crawlPitchDegrees(input*double(.15f),current,{up,down})==doctest::Approx(expected));
                auto native=model::crawlMouseTurn({float(-input*double(.15f)),7.f},1.f,current,{up,down},true,true);
                CHECK(-native.pitch==doctest::Approx(expected).epsilon(1e-5));
                CHECK(native.yaw==7.f);
            }
}

TEST_CASE("Crawl pitch boundary and already outside recovery do not snap") {
    CHECK(model::crawlPitchDegrees(-10,-40,{})==-5);
    CHECK(model::crawlPitchDegrees(10,25,{})==5);
    CHECK(model::crawlPitchDegrees(-1,-45,{})==0);
    CHECK(model::crawlPitchDegrees(1,30,{})==0);
    CHECK(model::crawlPitchDegrees(-1,-60,{})==0);
    CHECK(model::crawlPitchDegrees(1,-60,{})==1);
    CHECK(model::crawlPitchDegrees(0,-60,{})==0);
    CHECK(model::crawlPitchDegrees(1,60,{})==0);
    CHECK(model::crawlPitchDegrees(-1,60,{})==-1);
    CHECK(model::crawlPitchDegrees(-200,60,{})==-105);
    CHECK(model::crawlPitchDegrees(200,-60,{})==90);
    for (double start : {-75.,-45.,0.,30.,65.}) {
        double actual=start, expected=start;
        for (double input : {-200.,-200.,1.,1.,200.,200.,-1.,-1000.,0.,1000.}) {
            actual+=model::crawlPitchDegrees(input*double(.15f),actual,{});
            expected+=javaPitch(expected,45,30,input)*double(.15f);
            CHECK(actual==doctest::Approx(expected));
        }
    }
}

TEST_CASE("Crawl native turn conversion is degrees with reversed pitch") {
    auto up=model::crawlMouseTurn({20,3},1,-40,{},true,true);
    CHECK(up.pitch==5); CHECK(up.yaw==3); CHECK(-40-up.pitch==-45);
    auto down=model::crawlMouseTurn({-20,-3},1,25,{},true,true);
    CHECK(down.pitch==-5); CHECK(down.yaw==-3); CHECK(25-down.pitch==30);
    auto recoil=model::bedrockRecoilTurn({-5,3});
    CHECK(recoil.pitch==up.pitch); CHECK(recoil.yaw==up.yaw);
}

TEST_CASE("Only gun mouse crawl is clamped and swimming wins") {
    for (bool held : {false,true}) for (bool crawling : {false,true}) for (bool swimming : {false,true}) {
        bool pose=gun::nativeCrawl(crawling,swimming);
        auto turn=model::crawlMouseTurn({10,-10},.5f,-45,{},held,pose);
        CHECK(turn.pitch==(held ? (pose ? 0.f : 5.f) : 10.f));
        CHECK(turn.yaw==(held ? -5.f : -10.f));
    }
    auto zero=model::crawlMouseTurn({0,0},1,-70,{},true,true);
    CHECK(zero.pitch==0); CHECK(zero.yaw==0);
}

TEST_CASE("Crawl config missing invalid and finite bounds use own defaults") {
    auto check=[](nlohmann::json const& j,float up,float down) {
        auto limits=model::crawlPitchLimits(j); CHECK(limits.up==up); CHECK(limits.down==down);
    };
    check(nlohmann::json::object(),45,30);
    check({{"crawlPitchUp",nullptr},{"crawlPitchDown","bad"}},45,30);
    check({{"crawlPitchUp",false},{"crawlPitchDown",nlohmann::json::array()}},45,30);
    check({{"crawlPitchUp",-5},{"crawlPitchDown",100}},0,90);
    check({{"crawlPitchUp",20.5},{"crawlPitchDown",15.25}},20.5,15.25);
    check({{"crawlPitchUp",std::numeric_limits<double>::quiet_NaN()},
           {"crawlPitchDown",std::numeric_limits<double>::infinity()}},45,30);
    check({{"crawlPitchUp",-std::numeric_limits<double>::infinity()},{"crawlPitchDown",0}},45,0);
    check({{"crawlPitchUp",1e300},{"crawlPitchDown",-1e300}},90,0);
    auto migrated=nlohmann::json{{"unrelated",42}};
    auto limits=model::crawlPitchLimits(migrated);
    migrated["crawlPitchUp"]=limits.up; migrated["crawlPitchDown"]=limits.down;
    check(nlohmann::json::parse(migrated.dump()),45,30);
    CHECK(migrated["unrelated"]==42);
}

TEST_CASE("Crawl clamp follows ADS scaling and still works without FOV base") {
    // Scale .5: 20 native degrees -> 10 -> remaining 5, not clamp(20)*.5=2.5.
    auto turn=model::crawlMouseTurn({20,8},.5f,-40,{},true,true);
    CHECK(turn.pitch==5); CHECK(turn.yaw==4);
    CHECK(turn.pitch!=model::crawlMouseTurn({20,8},1,-40,{},true,true).pitch*.5f);
    for (float progress : {0.f,.1f,.5f,1.f}) {
        float scale=model::aimingSensitivity(107.8f,1.33f,progress,1.33f,1.f);
        auto out=model::crawlMouseTurn({100,-8},scale,-44,{},true,true);
        CHECK(out.pitch==1); CHECK(out.yaw==-8*scale);
    }
    CHECK(model::crawlMouseTurn({100,8},1,-44,{},true,true).pitch==1);
    CHECK(model::crawlMouseTurn({100,8},0,-44,{},true,true).pitch==0);
}

TEST_CASE("Programmatic camera recoil bypasses sensitivity and crawl clamp") {
    auto native=model::bedrockRecoilTurn({-10,2});
    auto turn=model::crawlMouseTurn({float(native.pitch),float(native.yaw)},.1f,-45,{},true,true,true);
    CHECK(turn.pitch==10); CHECK(turn.yaw==2); CHECK(-45-turn.pitch==-55);
    CHECK(model::crawlMouseTurn({10,2},1,-55,{},true,true).pitch==0);
    CHECK(model::crawlMouseTurn({-1,2},1,-55,{},true,true).pitch==-1);
    auto nan=std::numeric_limits<double>::quiet_NaN();
    CHECK(model::crawlPitchDegrees(5,nan,{})==5);
    CHECK(std::isnan(model::crawlPitchDegrees(nan,0,{})));
}
