#include <doctest/doctest.h>
#include <glm/gtc/matrix_transform.hpp>
#include <limits>
#include "debug/WorldFovDiagnostics.h"

using namespace tacz::debug::fov;
TEST_CASE("World FOV diagnostics read standard perspective scales in both axes") {
    for (double vertical : {30.,60.,75.05,91.22,98.,110.,170.}) {
        for (double aspect : {.5,1.,16./9.,21./9.}) {
            auto matrix=glm::perspective(glm::radians(vertical),aspect,.1,1000.);
            auto result=fovFromProjection(matrix[0][0],matrix[1][1]);
            REQUIRE(result);
            CHECK(result->vertical==doctest::Approx(vertical));
            CHECK(result->aspect==doctest::Approx(aspect));
            // Independent axis oracle: direction through top-right near-plane corner.
            auto corner=glm::inverse(matrix)*glm::dvec4(1,1,-1,1);
            CHECK(result->horizontal==doctest::Approx(glm::degrees(2*std::atan2(corner.x,-corner.z))));
        }
    }
    for (double bad : {0.,-1.,std::numeric_limits<double>::infinity(),std::numeric_limits<double>::quiet_NaN()}) {
        CHECK_FALSE(fovFromProjection(bad,1));
        CHECK_FALSE(fovFromProjection(1,bad));
    }
}
TEST_CASE("World FOV diagnostic ratio distinguishes changing native base from ADS zoom") {
    CHECK(*magnification(98,98)==doctest::Approx(1));
    CHECK(*magnification(98,75.05)==doctest::Approx(1.4978356251));
    auto p=glm::perspective(glm::radians(98.),16./9.,.1,1000.);
    auto zoomed=p; zoomed[0][0]*=1.33; zoomed[1][1]*=1.33;
    auto a=fovFromProjection(p[0][0],p[1][1]);
    auto b=fovFromProjection(zoomed[0][0],zoomed[1][1]);
    CHECK(*magnification(a->vertical,b->vertical)==doctest::Approx(1.33));
    CHECK(*magnification(a->horizontal,b->horizontal)==doctest::Approx(1.33));
    for (double bad : {0.,-1.,180.,std::numeric_limits<double>::infinity(),std::numeric_limits<double>::quiet_NaN()}) {
        CHECK_FALSE(magnification(bad,60));
        CHECK_FALSE(magnification(98,bad));
    }
}
TEST_CASE("World FOV independent variable windows count repeated per-frame calls and limit reports") {
    CallWindow variable, fixed;
    for (uint64_t frame=0;frame<60;++frame) {
        double now=static_cast<double>(frame)/60;
        CHECK_FALSE(variable.sample(now,frame));
        CHECK_FALSE(variable.sample(now,frame));
        CHECK_FALSE(fixed.sample(now,frame));
    }
    CHECK(variable.sample(1,60));
    CHECK(fixed.sample(1,60));
    CHECK(variable.calls==121); CHECK(variable.frames==61); CHECK(variable.maxFrameCalls==2);
    CHECK(fixed.calls==61); CHECK(fixed.maxFrameCalls==1);
    variable.restart(1);
    CHECK_FALSE(variable.sample(1.999,120));
    CHECK(variable.sample(2,120));
    CHECK(variable.calls==2); CHECK(variable.frames==1); CHECK(variable.maxFrameCalls==2);
    CHECK_FALSE(variable.sample(.5,1)); // clock reset
    CHECK(variable.calls==1);
}
TEST_CASE("World FOV endpoint samples require continuous half-second and rearm per visit") {
    StableEndpoint stable;
    CHECK_FALSE(stable.sample(0,0));
    CHECK_FALSE(stable.sample(.25,0));
    CHECK_FALSE(stable.sample(.5,0));
    CHECK(stable.sample(.501,0)==0);
    CHECK_FALSE(stable.sample(.8,0));
    CHECK_FALSE(stable.sample(1,.3f));
    CHECK_FALSE(stable.sample(1.1,1));
    CHECK_FALSE(stable.sample(1.4,1));
    CHECK(stable.sample(1.601,1)==1);
    CHECK_FALSE(stable.sample(1.8,1));
    CHECK_FALSE(stable.sample(2,0));
    CHECK_FALSE(stable.sample(2.3,0));
    CHECK(stable.sample(2.501,0)==0);
    CHECK_FALSE(stable.sample(5,0)); // gap cannot prove stable observation
    CHECK_FALSE(stable.sample(5.3,0));
    CHECK(stable.sample(5.501,0)==0);
    CHECK_FALSE(stable.sample(1,0)); // clock reset
    CHECK_FALSE(stable.sample(1.2,std::numeric_limits<float>::quiet_NaN()));
    CHECK_FALSE(stable.sample(1.4,1));
}
