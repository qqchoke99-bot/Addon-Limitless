#include "fixtures/ReferenceFixtures.h"
#include <doctest/doctest.h>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>
#include "gun/TracerCounter.h"
#include "model/TracerDiagnostic.h"
#include "pack/AmmoVisualAssets.h"

namespace {
struct Bounds { glm::dvec3 low,high; };
// TACZ-1.2.0 basic_bullet.json:19-20,31-32 (read-only fixture).
// BedrockModel.java:292-305,326-331; BedrockCubePerFace.java:24-50,86-90.
// Root pivot is zero, no cube rotations/inflate; Java root Y pivot is 24 pixels.
Bounds javaCube(glm::dvec3 origin,glm::dvec3 size,double length,double width,bool first) {
    glm::dvec3 converted{origin.x,-origin.y-size.y,origin.z};
    auto low=(glm::min(converted,converted+size)+glm::dvec3(0,24,0))/16.;
    auto high=(glm::max(converted,converted+size)+glm::dvec3(0,24,0))/16.;
    glm::dvec3 scale{width,width,length},translation{0,first ? 0 : -.2,length/2};
    return {translation+low*scale,translation+high*scale};
}
Bounds bedrockCube(double length,double width,bool first) {
    glm::dvec3 low(100),high(-100),scale{width,width,length};
    auto translation=glm::dvec3(tacz::gun::tracer::beamTranslation(first,length));
    for (auto const& vertex:tacz::pack::tracerVertices()) {
        auto p=translation+glm::dvec3(vertex.pos)*scale;
        low=glm::min(low,p); high=glm::max(high,p);
    }
    return {low,high};
}
}
TEST_CASE("Java tracer fixture confirms signed extents and pixel units without copying reference assets") {
    std::string const fixture = std::string(TACZ_PROJECT_DIR)
        + "/_reference/TACZ-1.2.0/src/main/resources/assets/tacz/models/bedrock/basic_bullet.json";
    if (!tacz::test::fileExists(fixture)) {
        // Hand-authored Java fixture; not published upstream. See fixtures/ReferenceFixtures.h.
        return;
    }
    std::ifstream file(fixture);
    REQUIRE(file.good());
    auto model=nlohmann::json::parse(file);
    auto bone=model.at("minecraft:geometry").at(0).at("bones").at(0);
    CHECK(bone.at("pivot")==nlohmann::json::array({0,0,0}));
    auto cubes=bone.at("cubes"); REQUIRE(cubes.size()==2);
    CHECK(cubes.at(0).at("origin")==nlohmann::json::array({8,16,8}));
    CHECK(cubes.at(0).at("size")==nlohmann::json::array({-16,-16,-16}));
    CHECK(cubes.at(1).at("origin")==nlohmann::json::array({-7,1,-7}));
    CHECK(cubes.at(1).at("size")==nlohmann::json::array({14,14,14}));
    for (auto const& cube:cubes) { CHECK_FALSE(cube.contains("rotation")); CHECK_FALSE(cube.contains("inflate")); }
}
TEST_CASE("Java outer tracer and production unit mesh have equal full length and width") {
    struct Row { double speed,distance,length,width; };
    for (auto row:{Row{25,2,1.6,.005},Row{45,2,1.6,.005},Row{25,10,8,1./70},Row{45,10,8,1./70},
        Row{25,50,21.25,1./14},Row{45,50,38.25,1./14},Row{25,100,21.25,1./7},Row{45,100,38.25,1./7}}) {
        CAPTURE(row.speed);
        CAPTURE(row.distance);
        // Independent Java renderer formula: EntityBulletRenderer.java:88-92,117-122.
        double length=std::min(.85*row.speed,.8*row.distance),width=.005*std::max(1.,row.distance/3.5);
        CHECK(length==doctest::Approx(row.length)); CHECK(width==doctest::Approx(row.width));
        for (bool first:{false,true}) {
            auto beam=tacz::gun::tracer::beam(5,row.distance,row.speed,first);
            CHECK(beam.visible); CHECK(beam.length==doctest::Approx(length)); CHECK(beam.width==doctest::Approx(width));
            auto outer=javaCube({8,16,8},{-16,-16,-16},length,width,first);
            auto inner=javaCube({-7,1,-7},{14,14,14},length,width,first);
            auto ours=bedrockCube(beam.length,beam.width,first);
            CHECK(outer.low.z==doctest::Approx(0)); CHECK(outer.high.z==doctest::Approx(length));
            CHECK(inner.low.z==doctest::Approx(length/16)); CHECK(inner.high.z==doctest::Approx(15*length/16));
            CHECK(ours.low.z==doctest::Approx(outer.low.z)); CHECK(ours.high.z==doctest::Approx(outer.high.z));
            CHECK(outer.high.z-outer.low.z==doctest::Approx(length));
            CHECK(inner.high.z-inner.low.z==doctest::Approx(.875*length));
            CHECK(outer.high.x-outer.low.x==doctest::Approx(width));
            CHECK(inner.high.x-inner.low.x==doctest::Approx(.875*width));
            CHECK(ours.high.x-ours.low.x==doctest::Approx(width));
            CHECK((outer.high.y+outer.low.y)/2-(ours.high.y+ours.low.y)/2==doctest::Approx(width));
        }
        std::cout<<"[tracer-geometry] speed="<<row.speed<<" distance="<<row.distance<<" outer/oursLocalZ=[0,"<<length
            <<"] innerLocalZ=["<<length/16<<","<<15*length/16<<"] outer/oursWidth="<<width<<" innerWidth="<<.875*width<<'\n';
    }
}
TEST_CASE("tracer yaw and pitch put the common unit box behind the bullet along its trajectory") {
    for (auto angles:{glm::vec2(0,0),glm::vec2(30,60),glm::vec2(-35,-110)}) {
        auto rotation=glm::rotate(glm::mat4(1),glm::radians(angles.y-180),glm::vec3(0,1,0));
        rotation=glm::rotate(rotation,glm::radians(angles.x),glm::vec3(1,0,0));
        auto yaw=glm::radians(angles.y),pitch=glm::radians(angles.x);
        glm::vec3 direction{std::sin(yaw)*std::cos(pitch),std::sin(pitch),std::cos(yaw)*std::cos(pitch)};
        auto tail=glm::vec3(rotation*glm::vec4(0,0,21.25f,0));
        CHECK(glm::dot(tail,direction)==doctest::Approx(-21.25));
        CHECK(glm::length(glm::cross(tail,direction))==doctest::Approx(0).epsilon(.00001));
    }
}
TEST_CASE("tracer diagnostic consumes a bounded one shot budget and logs first submission then every fifth frame") {
    namespace d=tacz::model::tracerdiag;
    d::Budget budget; budget.arm(100); unsigned accepted=0; while (budget.take()) ++accepted;
    CHECK(accepted==16); budget.arm(3); CHECK(budget.take()); budget.arm(0); CHECK_FALSE(budget.take());
    d::Shot shot; CHECK_FALSE(shot.observe(true,0,{}).emit); shot.active=true;
    CHECK_FALSE(shot.observe(false,0,{}).emit); CHECK_FALSE(shot.observe(false,.1,{2.5,0,0}).emit);
    unsigned lines=0;
    for (int frame=0;frame<50;++frame) {
        double tick=.2+frame*.1;
        auto sample=shot.observe(frame==0 || frame%2,tick,{25*tick,0,0});
        CHECK(sample.emit==(frame<=25 && frame%5==0));
        if (sample.emit) { ++lines; CHECK(sample.deltaValid); CHECK(sample.deltaTicks==doctest::Approx(.1)); CHECK(sample.speedPerTick==doctest::Approx(25)); }
    }
    CHECK(lines==6); CHECK(shot.lines==6);
}
TEST_CASE("tracer diagnostic derives per tick movement across frame and tick boundaries and rejects repeated time") {
    tacz::model::tracerdiag::Shot shot; shot.active=true;
    auto first=shot.observe(true,9.9,{0,0,0}); CHECK(first.emit); CHECK_FALSE(first.deltaValid);
    auto next=shot.observe(true,10.1,{5,0,0}); CHECK(next.deltaValid); CHECK(next.speedPerTick==doctest::Approx(25));
    auto repeat=shot.observe(true,10.1,{5,0,0}); CHECK_FALSE(repeat.deltaValid);
    auto rewind=shot.observe(true,10.0,{5,0,0}); CHECK_FALSE(rewind.deltaValid);
    auto skip=shot.observe(true,12.0,{55,0,0}); CHECK(skip.deltaValid); CHECK(skip.speedPerTick==doctest::Approx(25));
}
