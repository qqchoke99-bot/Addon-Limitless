#include <doctest/doctest.h>
#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include "model/Aiming.h"
#include "fixtures/AdsSensitivityJavaValues.h"

using namespace tacz;
namespace {
double magnification(double hip,double ads) {
    constexpr double radians=std::numbers::pi/180;
    return std::tan(hip*radians/2)/std::tan(ads*radians/2);
}
auto renewCurve() {
    pack::AdsCurve curve;
    curve.ease=pack::AdsEase::InOutCubic;
    return std::optional{curve};
}
}
TEST_CASE("ADS world base: measured 0.4.38 PKM timeline removes movement magnification and releases continuously") {
    for (int fps:{30,60,144}) {
        CAPTURE(fps);
        model::WorldAimFov camera;
        double dt=1.0/fps;
        auto curve=renewCurve();
        // Native hip changes (sprint/settings) are passed through bit for bit.
        for (float base:{70.f,110.f,117.f,107.80f}) {
            CHECK(camera.update(base,1.33f,0,false,curve,dt)==base);
            CHECK(camera.base()==base);
        }
        auto first=camera.update(107.80f,1.33f,0,true,curve,dt);
        CHECK(first==doctest::Approx(107.80));
        float output=first;
        for (int frame=1;frame<=3*fps;++frame) {
            float p=std::min(static_cast<float>(frame*dt/.3),1.f);
            float base=std::lerp(107.80f,90.16f,std::min(static_cast<float>(frame*dt/.2),1.f));
            output=camera.update(base,1.33f,p,true,curve,dt);
            CHECK(camera.base()==107.80f);
        }
        CHECK(magnification(107.80,output)==doctest::Approx(1.33).epsilon(.00001));
        CHECK(magnification(107.80,model::worldAimFov(90.16f,1.33f,1,curve))
            ==doctest::Approx(1.8186).epsilon(.0001));
        CHECK(camera.phase()==model::WorldAimFov::Phase::Aiming);
        float last=output, maxStep=0;
        for (int frame=0;frame<3*fps;++frame) {
            float p=std::max(1.f-static_cast<float>(frame*dt/.3),0.f);
            // Native recovery lags the visual aim progress by half a second.
            float base=std::lerp(90.16f,107.80f,std::clamp(static_cast<float>((frame*dt-.5)/.4),0.f,1.f));
            output=camera.update(base,1.33f,p,false,curve,dt);
            maxStep=std::max(maxStep,std::abs(output-last));
            last=output;
        }
        CAPTURE(maxStep);
        CHECK(maxStep<4.f); // 30 FPS bound for the entire normal release, not only the endpoint
        CHECK(output==107.80f);
        CHECK(camera.phase()==model::WorldAimFov::Phase::Hip);
        CHECK(camera.update(115.5f,1.33f,0,false,curve,dt)==115.5f);
    }
}
TEST_CASE("ADS world base: setting changes during ADS timeout to native hip without a release snap") {
    for (bool smooth:{false,true}) {
        model::WorldAimFov camera;
        auto curve=renewCurve(); curve->smooth=smooth;
        camera.update(107.80f,1.33f,0,false,curve,.01);
        for (int i=0;i<300;++i) camera.update(90.16f,1.33f,1,true,curve,.01);
        // The native base changed with settings; freezing it until release is intentional.
        CHECK(camera.update(65,1.33f,1,true,curve,.01)<107.80f);
        CHECK(camera.base()==107.80f);
        // Finish the authored release first, then inspect the base handoff.
        for (int i=0;i<100;++i) camera.update(65,1.33f,1-i/100.f,false,curve,.01);
        float last=camera.update(65,1.33f,0,false,curve,0), maxStep=0;
        CHECK(camera.phase()==model::WorldAimFov::Phase::Recovering);
        for (int i=0;i<170;++i) {
            float value=camera.update(65,1.33f,0,false,curve,.01);
            maxStep=std::max(maxStep,std::abs(value-last)); last=value;
        }
        CHECK(maxStep<1.4f); // 42.8 degree settings change, 100 FPS, .5 s smoothstep
        CHECK(last==65);
        CHECK(camera.base()==65);
        CHECK(camera.phase()==model::WorldAimFov::Phase::Hip);
        CHECK(camera.update(65,1.33f,1,true,curve,.01)<65.001f);
        CHECK(camera.base()==65);
    }
}
TEST_CASE("ADS world base: reversal, target-before-progress, lifecycle reset and invalid time") {
    model::WorldAimFov camera;
    auto curve=renewCurve();
    camera.update(107.80f,1.33f,0,false,curve,.01);
    CHECK(camera.update(90.16f,1.33f,0,true,curve,.01)==doctest::Approx(107.80));
    CHECK(camera.phase()==model::WorldAimFov::Phase::Aiming);
    for (int i=0;i<300;++i) camera.update(90.16f,1.33f,1,true,curve,.01);
    for (int i=0;i<130;++i) camera.update(80,1.33f,0,false,curve,.01);
    CHECK(camera.phase()==model::WorldAimFov::Phase::Handoff);
    float shownBase=camera.base();
    camera.update(80,1.33f,0,true,curve,.01);
    CHECK(camera.base()==shownBase);
    CHECK(camera.phase()==model::WorldAimFov::Phase::Aiming);
    for (auto reason:{"gun","world","resources","reset serial","death/menu","gap > 1 second"}) {
        CAPTURE(reason);
        // ClientAim's existing identity/lifecycle gates invoke this same reset.
        camera.reset();
        CHECK(camera.phase()==model::WorldAimFov::Phase::Hip);
        CHECK(camera.update(95,2,0,false,curve,.01)==95);
        camera.update(70,2,1,true,curve,.01);
        CHECK(camera.base()==95);
    }
    camera.update(70,2,0,false,curve,0);
    camera.update(70,2,0,false,curve,-1);
    camera.update(70,2,0,false,curve,std::numeric_limits<double>::quiet_NaN());
    CHECK(camera.phase()==model::WorldAimFov::Phase::Recovering);
    CHECK(camera.update(0,2,0,false,curve,.01)==0);
    CHECK(camera.base()==95);
}
TEST_CASE("ADS world base: RPG Expo onset is not bypassed by native movement FOV") {
    model::WorldAimFov camera;
    auto curve=pack::legacyAdsPreset().fov->world;
    curve->smooth=false;
    CHECK(camera.update(107.80f,1.2f,0,false,curve,1.0/60)==107.80f);
    auto early=camera.update(90.16f,1.2f,.1f,true,curve,1.0/60);
    CHECK(107.80f-early<.03f);
    CHECK(magnification(107.80,early)==doctest::Approx(1+.2/512).epsilon(.000001));
    CHECK(magnification(107.80,camera.update(90.16f,1.2f,1,true,curve,1.0/60))
        ==doctest::Approx(1.2).epsilon(.000001));
}
TEST_CASE("ADS sensitivity: Java 1.2.0 Expo magnification and raw synced multiplier pointwise") {
    size_t index=0;
    for (float base:{70.f,107.80f})
    for (float zoom:{1.2f,1.33f})
    for (float coefficient:{1.f,1.33f})
    for (float multiplier:{0.f,1.f,2.f})
    for (int i=0;i<=10;++i) {
        CHECK(model::aimingSensitivity(base,zoom,i/10.f,coefficient,multiplier)
            ==doctest::Approx(javaSensitivityValues[index++]).epsilon(.000003).scale(1));
    }
    CHECK(index==std::size(javaSensitivityValues));
    // Independent double-precision oracle, MouseHandlerMixin:60-70,
    // Easing:4-11 and MathUtil:19-22,29-31 (not the display/world curve).
    for (double base:{30.,70.,90.16,107.80,110.,130.})
    for (double zoom:{1.,1.2,1.33,2.,8.})
    for (double coefficient:{.5,1.,1.33,2.})
    for (double multiplier:{0.,.5,1.,2.})
    for (int i=0;i<=100;++i) {
        float synced=i/100.f;
        double p=synced;
        double q=p<=0 ? 0 : p>=1 ? 1 : std::pow(2.,10*p-10);
        double tanBase=std::tan(base*std::numbers::pi/360);
        double expected=std::atan(tanBase/(1+(zoom-1)*q)*coefficient)
            /std::atan(tanBase*coefficient)*(1+(multiplier-1)*p);
        CHECK(model::aimingSensitivity(static_cast<float>(base),static_cast<float>(zoom),synced,
            static_cast<float>(coefficient),static_cast<float>(multiplier))
            ==doctest::Approx(expected).epsilon(.000003).scale(1));
    }
    auto java=model::aimingSensitivity(107.80f,1.33f,.5f);
    auto oldFov=model::aimingFov(107.80f,1.33f,.5f);
    auto old=std::atan(std::tan(glm::radians(oldFov)/2)*1.33f)
        /std::atan(std::tan(glm::radians(107.80f)/2)*1.33f);
    CHECK(java>old);
    CHECK(model::aimingSensitivity(0,1.33f,1)==1);
}
