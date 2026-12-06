#include <doctest/doctest.h>
#include "model/BulletHole.h"
#include "model/HitSurfaceParticles.h"
#include "pack/HoleAssets.h"
#include "model/PackedUV.h"
using namespace tacz::model::hole;

TEST_CASE("hole recipients use impact dimension and player block centre, not shooter trackers") {
    Message m; m.dimension=2; m.hit={100.5,20.5,-90.5};
    CHECK(recipient(2,{100,20,-91},m));
    CHECK(recipient(2,{131,20,-91},m));
    CHECK_FALSE(recipient(2,{132,20,-91},m)); // strict vanilla closerToCenterThan
    CHECK_FALSE(recipient(0,{100,20,-91},m));
    CHECK(recipient(2,{131.99,20.99,-90.01},m));
    CHECK_FALSE(recipient(2,{68,20,-91},m));
}
TEST_CASE("hole bounded versioned payload round trips coordinates face and shot-time ids") {
    Message m; m.dimension=-1; m.block={-120,74,42}; m.hit={-119.75,75,42.125}; m.face=1;
    m.ammo="synthetic:ammo"; m.gun="other:gun"; m.display="another:display";
    auto bytes=encode(m); auto d=decode(bytes); REQUIRE(d);
    CHECK(d->dimension==m.dimension); CHECK(d->block==m.block); CHECK(d->hit==m.hit);
    CHECK(d->face==m.face); CHECK(d->ammo==m.ammo); CHECK(d->gun==m.gun); CHECK(d->display==m.display);
    for (size_t n=0;n<bytes.size();++n) CHECK_FALSE(decode(std::string_view(bytes).substr(0,n)));
    CHECK_FALSE(decode(bytes+"x")); bytes[0]=2; CHECK_FALSE(decode(bytes));
    bytes=encode(m); bytes[5]=6; CHECK_FALSE(decode(bytes));
    m.hit.x=std::numeric_limits<double>::quiet_NaN(); CHECK_FALSE(decode(encode(m)));
    m.ammo=std::string(257,'a'); CHECK(encode(m).empty());
}
TEST_CASE("hole all six faces have Java width lift winding and UV density") {
    for (uint8_t f=0;f<6;++f) {
        auto p=vertices(f); auto n=normals[f];
        for (auto v:p) CHECK(glm::dot(v,n)==doctest::Approx(0.0));
        CHECK(glm::length(p[1]-p[0])==doctest::Approx(.1));
        CHECK(glm::length(p[2]-p[1])==doctest::Approx(.1));
        CHECK(glm::dot(glm::normalize(glm::cross(p[1]-p[0],p[2]-p[0])),n)>.999f);
        CHECK(glm::dot(randomOffset(f,0.f),n)==doctest::Approx(0.005));
        CHECK(glm::dot(randomOffset(f,1.f),n)==doctest::Approx(0.010));
        CHECK(glm::dot(randomOffset(f,-5.f),n)==doctest::Approx(0.005));
        CHECK(glm::dot(randomOffset(f,9.f),n)==doctest::Approx(0.010));
        CHECK(glm::dot(randomOffset(f,std::numeric_limits<float>::quiet_NaN()),n)==doctest::Approx(0.005));
    }
    for (unsigned u=0;u<16;++u) for (unsigned v=0;v<16;++v) {
        auto p=patch({.25,.5,.375,.625},u,v);
        CHECK(p.x>=.25f); CHECK(p.y>=.5f); CHECK(p.z<=.375f); CHECK(p.w<=.625f);
        CHECK(p.z-p.x==doctest::Approx(.125/16)); CHECK(p.w-p.y==doctest::Approx(.125/16));
    }
}
TEST_CASE("hole colour patches use independent Bedrock destruction sprite extents") {
    // Synthetic colour-atlas layouts, NOT measurements of the installed pack.
    // Square texels on non-square atlases, a non-square source, and the native
    // 14x16 destruction crop must all retain their returned sprite bounds.
    for (auto sprite:{glm::vec4{.25f,.5f,.25f+16.f/1024,.5f+16.f/2048},
                     glm::vec4{.25f,.5f,.25f+16.f/2048,.5f+16.f/1024},
                     glm::vec4{.25f,.5f,.25f+32.f/1024,.5f+16.f/1024},
                     glm::vec4{.25f,.5f,.25f+14.f/1024,.5f+16.f/1024}}) {
        for (unsigned u=0;u<16;++u) for (unsigned v=0;v<16;++v) {
            auto rect=patch(sprite,u,v);
            for (int axis=0;axis<2;++axis) {
                float step=(sprite[axis+2]-sprite[axis])/16.f;
                CHECK(rect[axis]==doctest::Approx(sprite[axis]+float(axis ? v : u)*step));
                CHECK(rect[axis+2]-rect[axis]==doctest::Approx(step));
                CHECK(rect[axis]>=sprite[axis]); CHECK(rect[axis+2]<=sprite[axis+2]);
                auto lo=decodeSingleBlockUV(nativeBiasUVWord(rect[axis],rect[axis]));
                auto hi=decodeSingleBlockUV(nativeBiasUVWord(rect[axis+2],rect[axis]));
                CHECK(lo>=sprite[axis]); CHECK(hi<=sprite[axis+2]); CHECK(lo<hi);
            }
            CHECK(patch(sprite,u+16,v+32)==rect);
        }
    }
    // The former U-for-V rule demonstrably leaves this colour sprite at v=15.
    glm::vec4 wide{.25f,.5f,.265625f,.5078125f};
    float oldV=wide.y+16.f*(wide.z-wide.x)/16.f;
    CHECK(oldV>wide.w);
    CHECK(patch(wide,15,15).w==wide.w);
}
TEST_CASE("hole Java cooling colour light lifetime fade including config endpoints") {
    for (uint32_t r=0;r<600;++r) {
        CHECK(lifetime(400,r)>=400); CHECK(lifetime(400,r)<600);
    }
    CHECK(lifetime(400,0)==400); CHECK(lifetime(400,199)==599);
    CHECK(lifetime(0,8)==0); CHECK(lifetime(1,8)==1);
    CHECK(lifetime(INT32_MAX,UINT32_MAX)>0); // defined wide arithmetic, not signed overflow
    for (int l=0;l<=15;++l) {
        auto lt=javaLightTexture(l);
        if (l==0) CHECK(lt==glm::vec3(0));
        else if (l==15) CHECK(lt==glm::vec3(1));
        else {
            float f=float(l)/15.f;
            CHECK(lt.r==doctest::Approx(f/(4.f-3.f*f)));
            CHECK(lt.r>lt.g); CHECK(lt.g>lt.b); CHECK(lt.b>0);
        }
    }
    CHECK(javaLightTexture(-3)==glm::vec3(0));
    CHECK(javaLightTexture(20)==glm::vec3(1));
    for (int age=0;age<650;++age) {
        int l=std::max(15-age/2,0);
        CHECK(light(age)==l);
        CHECK(tint({.2f,.4f,.8f},age)==glm::vec3(.2f,.4f,.8f)*(float(l)/15.f)*javaLightTexture(l));
        auto packed=int(std::round(lightUV(age).y*65535));
        CHECK((packed&15)==l); CHECK(((packed>>4)&15)==l); CHECK((packed&256)==0);
        CHECK(lightUV(age).x==0);
    }
    CHECK(alpha(392,400,.98)==doctest::Approx(.9)); CHECK(alpha(396,400,.98)==doctest::Approx(.45));
    CHECK(alpha(400,400,.98)==0); CHECK(alpha(1,0,.98)==0);
    CHECK(alpha(399,400,1)==doctest::Approx(.9)); CHECK(alpha(200,400,0)==doctest::Approx(.45));
    CHECK(colour("#FF8000")==glm::vec3(1,128.f/255,0)); CHECK(colour("#aBcDeF")==colour("#ABCDEF"));
    CHECK(colour("0xFF8000")==glm::vec3(1)); CHECK(colour("#xyzxyz")==glm::vec3(1));
}
TEST_CASE("hole attachment uses current shape bounds not block identity and excludes non-block hits") {
    glm::dvec3 min{10,20,30}, max{11,20.5,31}, hit{10.5,20.5,30.5};
    CHECK(removal(false,min,max,hit)==Removal::Keep);
    CHECK(removal(false,min,max,hit)==Removal::Keep); // replacement: identity not an input
    CHECK(removal(true,min,max,hit)==Removal::Air);
    CHECK(removal(false,min,min,hit)==Removal::Empty);
    CHECK(removal(false,min,{11,20.25,31},hit)==Removal::Bounds);
    CHECK(removal(false,min,{11,21,31},hit)==Removal::Keep); // Java checks enclosing bounds, not stair cavities
    for (bool block:{false,true}) for (bool explosive:{false,true}) for (bool cancel:{false,true}) for (bool target:{false,true})
        CHECK(eligible(block,explosive,cancel,target)==(block&&!explosive&&!cancel&&!target));
}
TEST_CASE("hole pool is bounded oldest-first and invalidates world dimension resources") {
    CHECK(Capacity==16384); CHECK(Capacity==JavaLayerCapacity);
    Pool<int> p; CHECK(p.sync({1,1,0}));
    for (size_t i=0;i<Capacity;++i) CHECK_FALSE(p.push(int(i)));
    CHECK(p.push(9999)); CHECK(p.values.size()==Capacity); CHECK(p.values.front()==1);
    CHECK(p.values.back()==9999);
    CHECK_FALSE(p.sync({1,1,0})); CHECK(p.values.size()==Capacity);
    CHECK(p.sync({1,1,1})); CHECK(p.values.empty());
    p.push(1); CHECK(p.sync({1,2,1})); CHECK(p.values.empty());
    p.push(1); CHECK(p.sync({2,2,1})); CHECK(p.values.empty());
    p.push(1); CHECK(p.sync({})); CHECK(p.values.empty());
}
TEST_CASE("hole native UVBias packs per-quad minima flags and keeps sampled patch inside sprite") {
    using tacz::model::packUV16;
    for (unsigned i=0;i<=65536;++i) {
        float intended=float(i)/65536;
        auto minimum=nativeBiasUVWord(intended,intended),maximum=nativeBiasUVWord(intended,0.f);
        CHECK((minimum&32768)!=0);
        CHECK(((maximum&32768)!=0)==(intended==0));
        CHECK((minimum&32767)==(uint16_t(std::lround(intended*65535.f))>>1));
        CHECK(std::abs(decodeSingleBlockUV(minimum)-intended)<1./16384.);
    }
    // Exact live diagnostic atlas rectangles: sprite=1/64, patch=1/1024.
    for (auto origin:{glm::vec2{.546875f,.1875f},glm::vec2{.34375f,.5625f}})
        for (unsigned u=0;u<16;++u) for (unsigned v=0;v<16;++v) {
            auto rect=patch({origin.x,origin.y,origin.x+1.f/64,origin.y+1.f/64},u,v);
            for (int axis=0;axis<2;++axis) {
                auto lo=rect[axis],hi=rect[axis+2];
                auto decodedLo=decodeSingleBlockUV(nativeBiasUVWord(lo,lo));
                auto decodedHi=decodeSingleBlockUV(nativeBiasUVWord(hi,lo));
                CHECK(decodedLo>=lo); CHECK(decodedHi<=hi); CHECK(decodedLo<decodedHi);
                CHECK(decodedHi-decodedLo<=1./1024.);
            }
        }
    CHECK(decodeSingleBlockUV(packUV16(.25f))==doctest::Approx(.5).epsilon(.0001));
    CHECK((nativeBiasUVWord(.25f,.25f)^nativeBiasUVWord(.25f,0.f))==32768);
}
TEST_CASE("hole SingleBlock flags restore prior values including exceptions") {
    for (bool a:{false,true}) for (bool b:{false,true}) {
        bool m=a,t=b;
        { SingleBlockScope scope(m,t); CHECK(m); CHECK_FALSE(t); }
        CHECK(m==a); CHECK(t==b);
        try { SingleBlockScope scope(m,t); CHECK(m); CHECK_FALSE(t); throw 1; } catch(int) {}
        CHECK(m==a); CHECK(t==b);
    }
}
namespace {
class HoleSource final:public tacz::pack::PackSource {
public:
    std::string label="synthetic-hole";
    std::map<std::string,std::string> files;
    explicit HoleSource(std::string gunColour,std::string ammoDisplay=R"({"tracer_color":"#80FF40"})") {
        files={
            {"gunpack.meta.json",R"({"namespace":"synthetic"})"},
            {"data/synthetic/index/guns/rifle.json",R"({"name":"rifle","type":"modern_kinetic","data":"synthetic:rifle","display":"synthetic:base"})"},
            {"data/synthetic/data/guns/rifle.json",R"({"ammo":"synthetic:round","rpm":600,"fire_mode":["semi"],"bullet":{"damage":5,"speed":100}})"},
            {"data/synthetic/index/ammo/round.json",R"({"name":"round","display":"synthetic:round"})"},
            {"assets/synthetic/display/guns/base.json",R"({"ammo":{"tracer_color":"#112233"}})"},
            {"assets/synthetic/display/guns/alternate.json",std::move(gunColour)},
            {"assets/synthetic/display/ammo/round.json",std::move(ammoDisplay)}
        };
    }
    std::string const& name() const override { return label; }
    std::vector<std::string> list(std::string_view prefix) const override {
        std::vector<std::string> out; for (auto const& [p,_]:files) if (p.starts_with(prefix)) out.push_back(p); return out;
    }
    bool contains(std::string_view path) const override { return files.contains(std::string(path)); }
    std::optional<std::string> read(std::string_view path) const override {
        auto it=files.find(std::string(path)); return it==files.end() ? std::nullopt : std::optional(it->second);
    }
};
}
TEST_CASE("hole tracer resolves captured display then ammo then white using synthetic sources only") {
    using namespace tacz;
    auto load=[](std::string display) {
        pack::GunPackRegistry p; std::vector<std::unique_ptr<pack::PackSource>> sources;
        sources.push_back(std::make_unique<HoleSource>(std::move(display)));
        p.load(std::move(sources),[](auto const&){},[](auto const&){}); return p;
    };
    auto p=load(R"({"ammo":{"tracer_color":"#FF0000"}})");
    REQUIRE(p.gun({"synthetic","rifle"}));
    Message m; m.gun="synthetic:rifle"; m.ammo="synthetic:round"; m.display="synthetic:alternate";
    CHECK(pack::holeTracer(p,m)==colour("#FF0000"));
    m.display=""; CHECK(pack::holeTracer(p,m)==colour("#112233"));
    m.display="missing:display"; CHECK(pack::holeTracer(p,m)==colour("#112233"));
    m.display="tacz:default"; CHECK(pack::holeTracer(p,m)==colour("#112233"));
    m.display="synthetic:alternate";
    p=load(R"({"ammo":{"tracer_color":" "}})"); CHECK(pack::holeTracer(p,m)==colour("#80FF40"));
    p=load(R"({"ammo":{"tracer_color":"0xFF0000"}})"); CHECK(pack::holeTracer(p,m)==glm::vec3(1));
    p=load(R"({})"); CHECK(pack::holeTracer(p,m)==colour("#80FF40"));
    m.ammo="missing:ammo"; CHECK(pack::holeTracer(p,m)==glm::vec3(1));
}
TEST_CASE("hole enable_bullet_hole follows gun display then ammo display then true default") {
    using namespace tacz;
    auto load=[](std::string gunDisplay,std::string ammoDisplay) {
        pack::GunPackRegistry p; std::vector<std::unique_ptr<pack::PackSource>> sources;
        sources.push_back(std::make_unique<HoleSource>(std::move(gunDisplay),std::move(ammoDisplay)));
        p.load(std::move(sources),[](auto const&){},[](auto const&){}); return p;
    };
    Message m; m.gun="synthetic:rifle"; m.ammo="synthetic:round"; m.display="synthetic:alternate";
    auto p=load(R"({"ammo":{"enable_bullet_hole":false}})",R"({"enable_bullet_hole":true})");
    CHECK_FALSE(pack::holeEnabled(p,m));
    p=load(R"({"ammo":{"enable_bullet_hole":true}})",R"({"enable_bullet_hole":false})");
    CHECK(pack::holeEnabled(p,m));
    p=load(R"({"ammo":{}})",R"({"enable_bullet_hole":false})");
    CHECK_FALSE(pack::holeEnabled(p,m));
    m.display="tacz:default"; CHECK_FALSE(pack::holeEnabled(p,m));
    m.display="synthetic:alternate";
    p=load(R"({"ammo":{"enable_bullet_hole":"false"}})",R"({"enable_bullet_hole":false})");
    CHECK_FALSE(pack::holeEnabled(p,m));
    p=load(R"({})",R"({})");
    CHECK(pack::holeEnabled(p,m));
    m.ammo="missing:ammo"; CHECK(pack::holeEnabled(p,m));
}
TEST_CASE("hole incendiary round trips without altering non-incendiary v1 bytes and rejects invalid faces") {
    Message plain; plain.dimension=1; plain.block={10,20,30}; plain.hit={10.5,20.0,30.5}; plain.face=4;
    plain.ammo="a:b"; plain.gun="c:d"; plain.display="e:f";
    auto const plainBytes=encode(plain);
    REQUIRE(!plainBytes.empty());
    CHECK(uint8_t(plainBytes[5])==4);

    Message inc=plain; inc.incendiary=true;
    auto incBytes=encode(inc);
    REQUIRE(incBytes.size()==plainBytes.size());
    CHECK(uint8_t(incBytes[5])==(4u|0x80u));
    auto decodedInc=decode(incBytes);
    REQUIRE(decodedInc);
    CHECK(decodedInc->face==4);
    CHECK(decodedInc->incendiary);

    incBytes[5]=char(6u|0x80u);
    CHECK_FALSE(decode(incBytes));
    plain.face=7;
    CHECK(encode(plain).empty());
}
TEST_CASE("hit surface particles parse clamp count precedence color classification and cone math") {
    using namespace tacz::model::hitparticle;
    auto parsed=parseEntry(nlohmann::json::parse(R"({
        "name": "  minecraft:DUST ",
        "count": 50,
        "count_min": 4,
        "count_max": 2,
        "count_range": [3, 99],
        "life_time": 500,
        "color": " 0x112233 ",
        "scale": 1.5,
        "surface_offset": 2.0,
        "random_offset": -1.0,
        "normal_speed": 9.0,
        "random_speed": 0.05,
        "spread_angle": 120.0
    })"));
    REQUIRE(parsed);
    CHECK(parsed->clampedCount()==MaxCount);
    CHECK(parsed->clampedCountMin()==3);
    CHECK(parsed->clampedCountMax()==MaxCount);
    CHECK(parsed->clampedLifeTime()==MaxLifeTime);
    CHECK(parsed->clampedSurfaceOffset()==doctest::Approx(MaxOffset));
    CHECK(parsed->clampedRandomOffset()==doctest::Approx(0.0));
    CHECK(parsed->clampedNormalSpeed()==doctest::Approx(MaxSpeed));
    CHECK(parsed->clampedRandomSpeed()==doctest::Approx(0.05));
    CHECK(parsed->clampedSpreadAngle()==doctest::Approx(MaxSpreadAngle));

    HitSurfaceParticle swapped;
    swapped.name="smoke";
    swapped.countMin=9;
    swapped.countMax=3;
    CHECK(randomCount(swapped,[](int bound){ CHECK(bound==7); return 2; })==5);

    auto colHash=parseColorHex("#FF8000");
    auto col0x=parseColorHex("0x112233");
    REQUIRE(colHash);
    REQUIRE(col0x);
    CHECK(colHash->x==doctest::Approx(1.0));
    CHECK(colHash->y==doctest::Approx(128.0/255.0));
    CHECK(col0x->z==doctest::Approx(0x33/255.0));
    CHECK_FALSE(parseColorHex("nothex"));

    CHECK(classifyParticle("block").kind==Kind::Block);
    CHECK(classifyParticle("minecraft:falling_dust").kind==Kind::FallingDust);
    CHECK(classifyParticle("dust").kind==Kind::Dust);
    CHECK(classifyParticle("dust_color_transition").kind==Kind::DustColorTransition);
    CHECK(usesScaleInParticleOptions("minecraft:dust"));
    CHECK_FALSE(usesScaleInParticleOptions("minecraft:smoke"));
    CHECK(classifyParticle("minecraft:item").kind==Kind::Unsupported);
    CHECK(classifyParticle("crit").standard==StandardId::Crit);
    CHECK(classifyParticle("minecraft:campfire_cosy_smoke").standard==StandardId::CampfireSmoke);

    auto posZero=randomPosition({1.0,2.0,3.0},1,0.03f,0.0f,{5.0,6.0,7.0});
    CHECK(posZero.x==doctest::Approx(1.0));
    CHECK(posZero.y==doctest::Approx(2.03));
    CHECK(posZero.z==doctest::Approx(3.0));
    auto posRand=randomPosition({1.0,2.0,3.0},5,0.03f,0.1f,{1.0,-2.0,0.5});
    CHECK(posRand.x==doctest::Approx(1.13));
    CHECK(posRand.y==doctest::Approx(1.8));
    CHECK(posRand.z==doctest::Approx(3.05));

    for (uint8_t f=0;f<6;++f) {
        auto v=randomVelocity(f,0.5f,0.0f,30.0f,0.0,0.0,{0.0,0.0,0.0});
        glm::dvec3 expected=glm::dvec3(normals[f])*0.5;
        CHECK(v.x==doctest::Approx(expected.x));
        CHECK(v.y==doctest::Approx(expected.y));
        CHECK(v.z==doctest::Approx(expected.z));
    }
    auto spreadV=randomVelocity(1,0.5f,0.0f,45.0f,0.2,-0.1,{0.0,0.0,0.0});
    CHECK(glm::length(spreadV)==doctest::Approx(0.5));
    CHECK(spreadV.y>0.0);

    CHECK(isCloseEnough({1000.0,0.0,0.0},{0.0,0.0,0.0},0));
    CHECK(isCloseEnough({64.0,0.0,0.0},{0.0,0.0,0.0},64));
    CHECK_FALSE(isCloseEnough({64.01,0.0,0.0},{0.0,0.0,0.0},64));
}
TEST_CASE("hole block particle count and hit_surface_particles follow gun display then ammo override") {
    using namespace tacz;
    auto load=[](std::string gunDisplay,std::string ammoDisplay) {
        pack::GunPackRegistry p; std::vector<std::unique_ptr<pack::PackSource>> sources;
        sources.push_back(std::make_unique<HoleSource>(std::move(gunDisplay),std::move(ammoDisplay)));
        p.load(std::move(sources),[](auto const&){},[](auto const&){}); return p;
    };
    Message m; m.gun="synthetic:rifle"; m.ammo="synthetic:round"; m.display="synthetic:alternate";

    {
        auto p=load(R"({})",R"({"hit_block_particle_count":12,"hit_surface_particles":[{"name":"smoke","count":2}]})");
        CHECK(pack::holeBlockParticleCount(p,m)==12);
        auto list=pack::holeSurfaceParticles(p,m);
        REQUIRE(list);
        REQUIRE(list->size()==1);
        CHECK(list->front().name=="smoke");
        CHECK(list->front().count==2);
    }
    {
        auto p=load(R"({"ammo":{"hit_surface_particles":[]}})",
                    R"({"hit_block_particle_count":-5,"hit_surface_particles":[{"name":"flame","count":3}]})");
        CHECK(pack::holeBlockParticleCount(p,m)==0);
        auto list=pack::holeSurfaceParticles(p,m);
        REQUIRE(list);
        CHECK(list->empty()); // gun display empty array intentionally overrides ammo display
    }
    {
        auto p=load(R"({"ammo":{"hit_surface_particles":[{"name":"crit"}]}})",
                    R"({"hit_surface_particles":[{"name":"lava"}]})");
        m.display="tacz:default";
        auto list=pack::holeSurfaceParticles(p,m);
        REQUIRE(list);
        REQUIRE(list->size()==1);
        CHECK(list->front().name=="lava");
    }
}
TEST_CASE("bullet hole maxDistance <= 0 broadcasts within the same dimension at any distance") {
    Message m; m.dimension=0; m.hit={0.0,64.0,0.0};
    CHECK(recipient(0,{5000,64,5000},m,0.0));
    CHECK(recipient(0,{-9999,64,9999},m,-5.0));
    CHECK_FALSE(recipient(1,{0,64,0},m,0.0));
    CHECK_FALSE(recipient(0,{5000,64,5000},m,128.0));
}
