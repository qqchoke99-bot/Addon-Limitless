#include <doctest/doctest.h>
#include <limits>
#include <map>
#include "gun/TracerCounter.h"
#include "model/AmmoVisual.h"
#include "model/MuzzleFlash.h"
#include "model/PackedUV.h"
#include "pack/AmmoVisualAssets.h"

namespace t=tacz::gun::tracer;
TEST_CASE("tracer intervals follow Java short circuit per pellet") {
    for (int interval:{-1,0,1,2,4}) {
        uint64_t count=0;
        for (int pellet=1;pellet<=30;++pellet) {
            CHECK(t::next(count,interval)==(interval>=0 && pellet%(interval+1)==0));
            CHECK(count==(interval<0 ? 0 : uint64_t(pellet)));
        }
    }
}
TEST_CASE("tracer sequence is per entity across rounds with explicit lifecycle reset") {
    std::map<int64_t,uint64_t> counts;
    CHECK_FALSE(t::next(counts[10],2)); CHECK_FALSE(t::next(counts[20],2));
    CHECK_FALSE(t::next(counts[10],2)); CHECK(t::next(counts[10],2));
    CHECK(counts[20]==1);
    CHECK_FALSE(t::next(counts[10],-1)); CHECK(counts[10]==3);
    counts.erase(10); CHECK_FALSE(t::next(counts[10],2)); CHECK(counts[20]==1);
    // One shotgun round of six pellets: tracer pellets 3 and 6.
    uint64_t shotgun=0; int tracers=0;
    for (int pellet=0;pellet<6;++pellet) tracers+=t::next(shotgun,2);
    CHECK(tracers==2);
}
TEST_CASE("tracer counter widening and unsigned wrap are defined") {
    uint64_t count=uint64_t(std::numeric_limits<int32_t>::max());
    CHECK(t::next(count,1)); CHECK(count==2147483648ULL);
    count=std::numeric_limits<uint64_t>::max();
    CHECK(t::next(count,4)); CHECK(count==0); CHECK_FALSE(t::next(count,4));
    count=0; CHECK_FALSE(t::next(count,std::numeric_limits<int>::max()));
}
TEST_CASE("tracer beam near owner gate length width and first person") {
    struct Row { int age; double distance; bool visible; };
    for (auto r:{Row{0,0,false},Row{4,2,false},Row{0,2.001,true},Row{5,1,true}})
        CHECK(t::beam(r.age,r.distance,10,false).visible==r.visible);
    CHECK(t::beam(10,100,10,true).visible);
    CHECK_FALSE(t::beam(10,100,10,true,1,-1,false).visible);
    CHECK_FALSE(t::beam(0,3,10,false,1,2).visible);
    CHECK(t::beam(0,1,10,false,1,3).visible);
    CHECK(t::beam(5,1,10,false).length==doctest::Approx(.8));
    CHECK(t::beam(5,100,10,false).length==doctest::Approx(8.5));
    CHECK(t::beam(5,3.5,10,false).width==doctest::Approx(.005));
    CHECK(t::beam(5,7,10,false,2).width==doctest::Approx(.02));
    CHECK_FALSE(t::beam(5,7,0,false).visible);
    CHECK_FALSE(t::beam(5,-1,10,false).visible);
    CHECK_FALSE(t::beam(5,7,std::numeric_limits<double>::infinity(),false).visible);
}
TEST_CASE("first person tracer Java lateral compensation preserves depth") {
    struct Row { double item,world,ratio; };
    for (auto r:{Row{0,2,1},Row{1e-7,2,1},Row{1e-6,2,1},Row{1,1,1},Row{1,2,2},Row{2,1,.5}})
        CHECK(t::lateral(r.item,r.world)==doctest::Approx(r.ratio));
    for (auto fovs:{glm::vec2(70,70),glm::vec2(45,80),glm::vec2(80,45)}) {
        auto ratio=std::tan(glm::radians(fovs.y)*.5f)/std::tan(glm::radians(fovs.x)*.5f);
        auto v=t::viewOffset({2,-3,-4},fovs.x,fovs.y);
        CHECK(v.x==doctest::Approx(2*ratio)); CHECK(v.y==doctest::Approx(-3*ratio)); CHECK(v.z==-4);
    }
}
TEST_CASE("first person tracer offset converges at fifty blocks") {
    struct Row { double distance,reducer; };
    for (auto r:{Row{0,1},Row{25,.5},Row{50,0},Row{75,0}})
        CHECK(t::offsetReducer(r.distance)==doctest::Approx(r.reducer));
    CHECK(t::beamTranslation(true,8)==glm::vec3(0,0,4));
    CHECK(t::beamTranslation(false,8)==glm::vec3(0,-.2f,4));
    for (auto r:{Row{0,0},Row{2,0},Row{2.001,1}})
        CHECK(t::beam(0,r.distance,10,true).visible==bool(r.reducer));
    CHECK(t::beam(5,1,10,true).visible);
}
TEST_CASE("muzzle cache publishes independent Java 1.2.0 tracer and legacy offsets") {
    namespace m=tacz::model::muzzle;
    auto locator=glm::translate(glm::mat4(1),glm::vec3(.2f,-.3f,-2.f));
    auto tracer=m::tracerViewOffset(locator,45,80); REQUIRE(tracer);
    auto legacy=m::viewOffset(locator,45,80); REQUIRE(legacy);
    CHECK(tracer->z==-2); CHECK(legacy->x==.2f); CHECK(legacy->y==-.3f);
    CHECK(tracer->x==doctest::Approx(.2*std::tan(glm::radians(40.))/std::tan(glm::radians(22.5))));
    m::OffsetCache cache; m::Scope scope{1,1,1,0}; tacz::pack::ResourceId gun{"fixture","tool"};
    cache.publish(scope,3,gun,locator,45,80);
    auto snapshot=cache.get(scope,3,gun); REQUIRE(snapshot);
    CHECK(snapshot->tracerView==*tracer); CHECK(snapshot->view==*legacy);
    CHECK(cache.getForTracer(scope,3,gun)); CHECK(cache.getForTracer(scope,4,gun));
    CHECK_FALSE(cache.getForTracer(scope,2,gun)); CHECK_FALSE(cache.getForTracer(scope,5,gun));
    CHECK_FALSE(cache.getForTracer(scope,4,{"fixture","other"}));
    for (int change=0;change<4;++change) {
        auto changed=scope;
        if (change==0) ++changed.selection; if (change==1) ++changed.dimension;
        if (change==2) ++changed.world; if (change==3) ++changed.resources;
        CHECK_FALSE(cache.getForTracer(changed,4,gun));
    }
    snapshot->tracerView.x=100; CHECK(cache.get(scope,3,gun)->tracerView==*tracer);
    for (auto invalid:{glm::vec2(0,70),glm::vec2(70,180),glm::vec2(70,std::numeric_limits<float>::quiet_NaN())}) {
        CHECK_FALSE(m::tracerViewOffset(locator,invalid.x,invalid.y));
        cache.publish(scope,3,gun,locator,invalid.x,invalid.y); CHECK_FALSE(cache.get(scope,3,gun));
    }
    cache.publish(scope,3,gun,locator,45,80); cache.clear(); CHECK_FALSE(cache.get(scope,3,gun));
}
TEST_CASE("first person tracer locks each bullet on first render and preserves Java matrix order") {
    for (auto angles:{glm::vec2(0,0),glm::vec2(25,80),glm::vec2(-40,-120)}) {
        t::FirstPersonLock first,second;
        CHECK(first.capture({1,2,-3},angles.x,angles.y));
        auto before=first.transform(25);
        CHECK_FALSE(first.capture({9,8,7},-60,140));
        CHECK(first.offset==glm::vec3(1,2,-3));
        CHECK(first.camX==angles.x); CHECK(first.camY==angles.y);
        CHECK(second.capture({9,8,7},-60,140)); CHECK(second.offset!=first.offset);
        auto rotation=glm::rotate(glm::mat4(1),glm::radians(-(angles.y+180)),glm::vec3(0,1,0));
        rotation=glm::rotate(rotation,glm::radians(-angles.x),glm::vec3(1,0,0));
        auto expected=glm::vec3(rotation*glm::vec4(.5f,1,-1.5f,0));
        for (int col=0;col<4;++col) for (int row=0;row<4;++row) {
            CHECK(first.transform(25)[col][row]==doctest::Approx(before[col][row]));
            CHECK(first.transform(50)[col][row]==doctest::Approx(col==row ? 1.f : 0.f).epsilon(.00001));
        }
        for (int axis=0;axis<3;++axis) CHECK(before[3][axis]==doctest::Approx(expected[axis]));
        first={}; CHECK(first.capture({4,5,6},0,0));
    }
}
TEST_CASE("tracer companion v1 accepts old messages and rejects malformed booleans") {
    namespace a=tacz::model::ammo;
    a::Message m; m.serial=1; m.runtime=2; m.life=20;
    for (bool tracer:{false,true}) {
        m.tracer=tracer;
        auto j=nlohmann::json::parse(a::encode(m));
        CHECK(j.at("v")==1); CHECK(j.at("tracer")==tracer);
        auto decoded=a::decode(j.dump()); REQUIRE(decoded); CHECK(decoded->tracer==tracer);
        j.erase("tracer"); decoded=a::decode(j.dump()); REQUIRE(decoded); CHECK_FALSE(decoded->tracer);
        for (auto bad:{nlohmann::json(1),nlohmann::json("true"),nlohmann::json(nullptr),nlohmann::json::array()}) {
            j["tracer"]=bad; CHECK_FALSE(a::decode(j.dump()));
        }
    }
}
TEST_CASE("tracer production mesh preserves closed unit box and valid tangent UVs") {
    auto vertices=tacz::model::packedRepeatUVQuads(tacz::pack::tracerVertices());
    REQUIRE(vertices.size()==24);
    glm::vec3 low(100),high(-100);
    for (size_t i=0;i<vertices.size();i+=4) {
        auto e1=vertices[i+1].pos-vertices[i].pos,e2=vertices[i+2].pos-vertices[i].pos;
        CHECK(glm::length(glm::cross(e1,e2))==doctest::Approx(1));
        auto uv1=vertices[i+1].uv-vertices[i].uv,uv2=vertices[i+2].uv-vertices[i].uv;
        CHECK(std::abs(uv1.x*uv2.y-uv2.x*uv1.y)==doctest::Approx(1));
        CHECK(glm::length(vertices[i].normal)==doctest::Approx(1));
    }
    for (auto const& vertex:vertices) { low=glm::min(low,vertex.pos); high=glm::max(high,vertex.pos); }
    CHECK(low==glm::vec3(-.5)); CHECK(high==glm::vec3(.5));
}

TEST_CASE("tracer back-to-front quad sorting orders halo back, core back, core front, halo front and tintTracerRgba preserves raw Java color") {
    auto base=tacz::model::ammo::buildJavaTracerVertices();
    REQUIRE(base.size()==48);

    std::vector<glm::vec3> cameras{
        {3, 3, 3}, {3, 3, -3}, {3, -3, 3}, {3, -3, -3},
        {-3, 3, 3}, {-3, 3, -3}, {-3, -3, 3}, {-3, -3, -3},
        {3, 0, 0}, {0, 3, 0}, {0, 0, -3}, {0.48f, 0, 0}
    };
    for (auto cam : cameras) {
        INFO("cam=(" << cam.x << ", " << cam.y << ", " << cam.z << ")");
        uint16_t key=tacz::model::ammo::tracerSortKey(cam);
        auto sorted=tacz::model::ammo::buildJavaTracerVertices(key);
        REQUIRE(sorted.size()==48);

        // Identify each quad by its geometric center and verify back-to-front layer bucket order.
        auto bucketOf=[&](glm::vec3 center) {
            bool isHalo=glm::dot(center, center) > 0.22f; // halo center^2 = 0.25, core center^2 = 0.1914
            bool isFront=glm::dot(center, cam) > glm::dot(center, center);
            if (isHalo && !isFront) return 0; // halo back
            if (!isHalo && !isFront) return 1; // core back
            if (!isHalo && isFront) return 2; // core front
            return 3; // halo front
        };
        int maxBucket=0;
        std::vector<int> centersSeen(12, 0);
        for (size_t q=0; q<12; ++q) {
            size_t i=q*4;
            glm::vec3 center=0.25f*(sorted[i].pos+sorted[i+1].pos+sorted[i+2].pos+sorted[i+3].pos);
            int bucket=bucketOf(center);
            CHECK(bucket>=maxBucket);
            maxBucket=bucket;
            for (size_t bq=0; bq<12; ++bq) {
                size_t bi=bq*4;
                glm::vec3 bcenter=0.25f*(base[bi].pos+base[bi+1].pos+base[bi+2].pos+base[bi+3].pos);
                if (glm::length(center-bcenter)<1e-5f) centersSeen[bq]++;
            }
        }
        for (int seen : centersSeen) CHECK(seen==1);
    }

    // Pure Java texture * tracerColor tinting with alpha preserved at 255.
    std::vector<uint8_t> paleRed{
        255, 255, 255, 255,  // core pixel
        179, 179, 179, 255   // halo pixel
    };
    tacz::model::ammo::tintTracerRgba(paleRed,{1.f, 136.f/255.f, 136.f/255.f});
    CHECK(paleRed[0]==255); CHECK(paleRed[1]==136); CHECK(paleRed[2]==136); CHECK(paleRed[3]==255);
    CHECK(paleRed[4]==179); CHECK(paleRed[5]==95); CHECK(paleRed[6]==95); CHECK(paleRed[7]==255);

    std::vector<uint8_t> tinted{
        255, 255, 255, 255,
        179, 179, 179, 255
    };
    tacz::model::ammo::tintTracerRgba(tinted,{1.f,.5f,.25f});
    CHECK(tinted[0]==255); CHECK(tinted[1]==128); CHECK(tinted[2]==64); CHECK(tinted[3]==255);
    CHECK(tinted[4]==179); CHECK(tinted[5]==90); CHECK(tinted[6]==45); CHECK(tinted[7]==255);

    // buildTransformedTracerVertices bakes relModel scale/translation cleanly with preserved sortKey order and normals.
    glm::mat4 const relModel = glm::translate(glm::mat4(1.0f), glm::vec3(2.0f, -1.0f, -20.0f))
        * glm::scale(glm::mat4(1.0f), glm::vec3(0.01f, 0.01f, 8.5f));
    uint16_t const  key   = tacz::model::ammo::tracerSortKey({3.f, 3.f, -3.f});
    auto const      untx  = tacz::model::ammo::buildJavaTracerVertices(key);
    auto const      baked = tacz::model::ammo::buildTransformedTracerVertices(key, relModel);
    REQUIRE(baked.size() == 48);
    for (size_t i = 0; i < baked.size(); ++i) {
        glm::vec3 const expected = glm::vec3(relModel * glm::vec4(untx[i].pos, 1.0f));
        CHECK(baked[i].pos.x == doctest::Approx(expected.x));
        CHECK(baked[i].pos.y == doctest::Approx(expected.y));
        CHECK(baked[i].pos.z == doctest::Approx(expected.z));
        CHECK(baked[i].uv == untx[i].uv);
        CHECK(baked[i].normal == glm::vec3(0.f, 1.f, 0.f));
    }
}
