#include <doctest/doctest.h>
#include "model/AmmoVisual.h"
#include "model/AmmoDiagnostic.h"
#include "pack/AmmoVisualAssets.h"
#include "pack/GunPackParser.h"

namespace a=tacz::model::ammo;
namespace {
namespace pack=tacz::pack;
class AmmoSource final:public pack::PackSource {
public:
    std::map<std::string,std::string> files;
    std::string label="synthetic ammo visuals";
    std::string const& name() const override { return label; }
    std::vector<std::string> list(std::string_view prefix) const override {
        std::vector<std::string> result;
        for (auto const& [path,text]:files) if (path.starts_with(prefix)) result.push_back(path);
        return result;
    }
    std::optional<std::string> read(std::string_view path) const override {
        if (path=="gunpack.meta.json") return R"({"namespace":"fixture"})";
        auto it=files.find(std::string(path)); return it==files.end() ? std::nullopt : std::optional(it->second);
    }
};
pack::GunPackRegistry ammoAssets(nlohmann::json ammo,nlohmann::json gun=nlohmann::json::object(),bool geometry=true,bool texture=true,bool legacy=false) {
    auto source=std::make_unique<AmmoSource>();
    source->files={
        {"data/fixture/index/guns/tool.json",R"({"name":"tool","type":"rifle","display":"fixture:tool","data":"fixture:tool"})"},
        {"data/fixture/data/guns/tool.json",R"({"ammo":"fixture:round","ammo_amount":30,"bolt":"closed_bolt","rpm":600,"bullet":{"damage":1},"reload":{"type":"magazine"},"fire_mode":["semi"]})"},
        {"data/fixture/index/ammo/round.json",R"({"display":"fixture:round","stack_size":30})"},
        {"assets/fixture/display/guns/tool.json",gun.dump()},
        {"assets/fixture/display/ammo/round.json",ammo.dump()}
    };
    if (geometry) source->files["assets/fixture/geo_models/projectile.json"]=legacy
        ? R"({"format_version":"1.10.0","geometry.model":{"texturewidth":16,"textureheight":16,"bones":[{"name":"ground","pivot":[0,0,0],"cubes":[{"origin":[0,0,0],"size":[1,1,1],"uv":[0,0]}]}]}})"
        : R"({"format_version":"1.12.0","minecraft:geometry":[{"description":{"texture_width":16,"texture_height":16},"bones":[{"name":"ground","pivot":[0,0,0],"cubes":[{"origin":[0,0,0],"size":[1,1,1],"uv":[0,0]}]}]}]})";
    if (texture) source->files["assets/fixture/textures/projectile.png"]="synthetic image (native decoder is not a unit test dependency)";
    std::vector<std::unique_ptr<pack::PackSource>> sources; sources.push_back(std::move(source));
    pack::GunPackRegistry result; result.load(std::move(sources),[](auto const&){},[](auto const&){}); return result;
}
a::Message visualIdentity() {
    a::Message m; m.ammo="fixture:round"; m.gun="fixture:tool"; m.display="fixture:tool"; return m;
}
nlohmann::json entity() { return {{"model","fixture:projectile"},{"texture","fixture:projectile"}}; }
}
TEST_CASE("ammo companion is versioned independently of bullet drive") {
    a::Message m; m.serial=7; m.runtime=9; m.unique=-12; m.owner=-13; m.dimension=2;
    m.age=4; m.life=80; m.ammo="synthetic:round"; m.gun="synthetic:launcher";
    m.display="other:variant"; m.velocity={1,-2,3};
    auto encoded=a::encode(m); auto decoded=a::decode(encoded); REQUIRE(decoded);
    CHECK(decoded->serial==7); CHECK(decoded->owner==-13); CHECK(decoded->ammo==m.ammo);
    CHECK(decoded->gun==m.gun); CHECK(decoded->display==m.display); CHECK(decoded->velocity==m.velocity);
    auto j=nlohmann::json::parse(encoded); j["v"]=2; CHECK_FALSE(a::decode(j.dump()));
    j["v"]=1; j["velocity"]={1,2}; CHECK_FALSE(a::decode(j.dump()));
    CHECK_FALSE(a::decode("")); CHECK_FALSE(a::decode(std::string(16385,'x')));
    CHECK_FALSE(a::decode("{\"v\":1}"));
}
TEST_CASE("ammo tracer size defaults to one and is read from messages and gun data") {
    auto message = visualIdentity();
    CHECK(message.tracerSize == 1.f);
    message.serial = 7;
    message.runtime = 9;
    message.life = 80;
    message.tracerSize = 2.5f;

    auto const encoded = a::encode(message);
    auto json = nlohmann::json::parse(encoded);
    REQUIRE(json.contains("tracer_size"));
    CHECK(json["tracer_size"] == 2.5f);
    auto const decoded = a::decode(encoded);
    REQUIRE(decoded);
    CHECK(decoded->tracerSize == 2.5f);

    json.erase("tracer_size");
    auto const legacy = a::decode(json.dump());
    REQUIRE(legacy);
    CHECK(legacy->tracerSize == 1.f);

    auto const bullet = pack::parseGunData(pack::parseJsonText(R"({"bullet": {"tracer_size": 2.5}})"));
    CHECK(bullet.bullet.tracerSize == 2.5f);
    auto const extraDamage = pack::parseGunData(pack::parseJsonText(R"({"bullet": {"extra_damage": {"tracer_size": 1.5}}})"));
    CHECK(extraDamage.bullet.tracerSize == 1.5f);
}
TEST_CASE("ammo Java rotation and pose") {
    CHECK(a::lightProbe({1,2,3}).y==doctest::Approx(2.+double(.0625f*.85f)));
    a::Rotation r; r.launch({1,0,0}); CHECK(r.yaw==doctest::Approx(90)); CHECK(r.pitch==0);
    r.launch({0,1,0}); CHECK(r.pitch==doctest::Approx(90));
    r.launch({0,-1,0}); CHECK(r.pitch==doctest::Approx(-90));
    r.launch({0,0,1}); auto p=a::pose(r,.5f)*glm::vec4(1,0,0,1);
    CHECK(p.x==doctest::Approx(1)); CHECK(p.y==doctest::Approx(1.5)); CHECK(p.z==doctest::Approx(0).epsilon(.000001));
    CHECK(a::smoothRotation(179,-179)==doctest::Approx(-180.6));
    r.launch({1,0,0}); r.tick({0,0,1}); CHECK(r.yaw==doctest::Approx(72)); CHECK(r.previousYaw==90);
}
TEST_CASE("ammo particles preserve the two Java branches and units") {
    a::ParticleConfig p; p.count=0; p.delta={1,2,3}; p.speed=.5; p.lifetime=50;
    auto zero=a::zeroCandidate(p,{0,0,0}); CHECK(zero.position==glm::dvec3(0));
    CHECK(zero.velocity==glm::dvec3(.5,1,1.5)); CHECK(a::bulletBudget(p)==50);
    p.count=4; auto c=a::randomCandidate(p,{1,2,3},{10,20,30},.25,{1,-1,2},{-2,0,3});
    CHECK(c.position==glm::dvec3(4.5,5,16.5)); CHECK(c.velocity==glm::dvec3(-1,0,1.5));
    CHECK(a::bulletBudget(p)==200);
    CHECK_FALSE(a::outsideOwner({{3,0,0},{}},glm::dvec3(0)));
    CHECK(a::outsideOwner({{3.001,0,0},{}},glm::dvec3(0)));
    CHECK(a::outsideOwner({{},{}},std::nullopt));
    CHECK(a::bedrockParticle("unknown:example").empty());
    CHECK(a::bedrockParticle("smoke")=="minecraft:basic_smoke_particle");
    CHECK(a::bedrockParticle("large_smoke")=="minecraft:basic_smoke_particle");
    CHECK(a::bedrockParticle("mycelium")=="minecraft:mycelium_dust_particle");
    CHECK(a::bedrockParticle("campfire_signal_smoke")=="minecraft:campfire_tall_smoke_particle");
    CHECK(a::bedrockParticle("minecraft:campfire_cosy_smoke")=="minecraft:campfire_smoke_particle");
    CHECK(a::bedrockParticle("minecraft:end_rod")=="minecraft:endrod");
    CHECK(a::bedrockParticle("crit")=="minecraft:basic_crit_particle");
    CHECK(a::bedrockParticle("flame")=="minecraft:basic_flame_particle");
    CHECK(a::bedrockParticle("lava")=="minecraft:lava_particle");
    CHECK(a::bedrockParticle("minecraft:cloud")=="minecraft:explosion_manual");
    CHECK(a::bedrockParticle("portal")=="minecraft:basic_portal_particle");
    CHECK(a::bedrockParticle("dragon_breath")=="minecraft:dragon_breath_trail");
}
TEST_CASE("ammo reservation bounds are explicit and clear on lifecycle") {
    a::Reservations r; CHECK(r.available(1,2)); r.added(1,0,20); r.added(1,0,20);
    CHECK_FALSE(r.available(1,2)); CHECK(r.available(2,2));
    r.retire(20); CHECK(r.size()==2); r.retire(21); CHECK(r.size()==0);
    for (uint64_t i=0;i<a::GlobalMaximum;++i) r.added(i,0,10);
    CHECK_FALSE(r.available(123456,100)); r.clear(); CHECK(r.size()==0); CHECK(r.available(1,2));
}
TEST_CASE("ammo rejection diagnostics separate reservation distance and native stages") {
    a::EmissionCounts c; c.appended=29; c.reservation=2;
    c.rejected(false,true); c.rejected(false,false); c.rejected(true,false);
    c.rejected(true,true); // observed initializer entry takes priority over the distance probe
    CHECK(c.appended==29); CHECK(c.distance==1); CHECK(c.upstream==1);
    CHECK(c.initializer==2); CHECK(c.reservation==2); CHECK(c.rejected()==6);
}
TEST_CASE("ammo distance diagnostic mirrors native radius without changing candidates") {
    CHECK(a::particleRadius(2,0)==32.f); CHECK(a::particleRadius(2,1)==40.f);
    CHECK(a::particleRadius(6,.5f)==40.f); CHECK(a::particleRadius(32,1)==64.f);
    a::ParticleConfig p; p.count=10;
    auto c=a::randomCandidate(p,{24,0,0},{8,0,0},.99,{0,0,0},{0,0,0});
    CHECK(c.position.x==doctest::Approx(31.92));
    // A camera behind the launch origin can reject a candidate in the age-three segment.
    auto distance=glm::length(c.position-glm::dvec3(-1,0,0));
    CHECK(distance>a::particleRadius(8,0));
    CHECK(a::outsideOwner(c,glm::dvec3(0)));
}
TEST_CASE("ammo diagnostic correlates either arrival order with bounded identities and lines") {
    a::DiagnosticShots d;
    CHECK_FALSE(d.observe(1,2,3,0));
    d.arm(99,10);
    auto* shot=d.observe(1,2,3,10); REQUIRE(shot);
    shot->driverAge=0; shot->driverTick=10;
    CHECK(d.observe(1,2,3,11)==shot); // metadata after driver consumes no second slot
    shot->metadataAge=2; shot->metadataTick=11;
    CHECK(shot->actor(1,10)); CHECK_FALSE(shot->actor(2,11));
    CHECK(shot->eligible(2,11)); CHECK_FALSE(shot->eligible(3,12));
    CHECK(shot->actorAge==1); CHECK(shot->eligibleAge==2);
    CHECK_FALSE(d.observe(1,200,3,12)); CHECK_FALSE(d.find(1,2,300));
    for (unsigned i=0;i<64;++i) REQUIRE(shot->line());
    CHECK_FALSE(shot->line()); CHECK(shot->lines==64);
    for (uint64_t serial=2;serial<=16;++serial) REQUIRE(d.observe(serial,serial+1,3,12));
    CHECK_FALSE(d.observe(17,18,3,12)); CHECK(d.shots.size()==16);
    shot->finished=true;
    CHECK_FALSE(d.find(1,2,3)); CHECK_FALSE(d.observe(1,2,3,13));
    CHECK_FALSE(d.expired(409)); CHECK(d.expired(410));
    d.arm(1,500); CHECK(d.shots.empty());
    shot=d.observe(20,21,22,500); REQUIRE(shot);
    shot->metadataAge=4; // metadata may precede driver, or driver may never arrive
    CHECK(shot->driverAge==-1); CHECK(shot->eligibleAge==-1);
    CHECK(shot->eligible(90,501)); CHECK(shot->line()); // late first age still gets sampled
    CHECK(d.observe(20,21,22,501)==shot);
    d.clear(); CHECK(d.shots.empty()); CHECK_FALSE(d.observe(21,22,23,501));
    d.arm(1,600); CHECK_FALSE(d.observe(30,31,32,1000)); // exact window boundary
    d.arm(0,1000); CHECK_FALSE(d.observe(30,31,32,1000));
}
TEST_CASE("ammo synthetic fast segment can miss near camera candidates after one tick") {
    a::ParticleConfig p{"mycelium",25,50,{0,0,0},0};
    // Deterministic fractions illustrate the hypothesis; this is not live-shot evidence.
    for (double speed:{55.,60.}) {
        a::EmissionCounts first,late;
        first.candidates=late.candidates=25;
        for (unsigned i=0;i<25;++i) {
            auto fraction=(double(i)+.5)/25.;
            auto c=a::randomCandidate(p,{0,0,0},{speed,0,0},fraction,{99,99,99},{99,99,99});
            CHECK(c.velocity==glm::dvec3(0));
            if (!a::outsideOwner(c,glm::dvec3(0))) ++first.owner;
            else if (glm::dot(c.position,c.position)>32.*32.) first.rejected(false,true);
            else ++first.appended;
            c=a::randomCandidate(p,{speed,0,0},{speed,0,0},fraction,{0,0,0},{0,0,0});
            CHECK(a::outsideOwner(c,glm::dvec3(0)));
            CHECK(glm::dot(c.position,c.position)>32.*32.); late.rejected(false,true);
        }
        CHECK(first.owner>0); CHECK(first.appended>0); CHECK(first.distance>0);
        CHECK(first.accounted()==first.candidates); CHECK(late.accounted()==late.candidates);
        CHECK(late.distance==25); CHECK(late.appended==0);
    }
    p.count=0;
    CHECK(a::zeroCandidate(p,{0,0,0}).position==glm::dvec3(0));
    a::EmissionCounts c; c.candidates=25; c.owner=2; c.appended=10; c.reservation=4;
    c.distance=3; c.upstream=2; c.initializer=4; c.initializerFull=3;
    CHECK(c.accounted()==25); CHECK(c.rejected()==13); // full is a subset, never double-counted
}
TEST_CASE("ammo entity selection is optional and supports shared legacy geometry") {
    auto m=visualIdentity();
    for (bool legacy:{false,true}) {
        auto packs=ammoAssets({{"entity",entity()}},nlohmann::json::object(),true,true,legacy);
        auto selected=tacz::pack::ammoVisualAssets(packs,m);
        REQUIRE(selected.gunResolved); REQUIRE(selected.model); REQUIRE(selected.texture);
        auto loaded=tacz::pack::loadAmmoModel(packs,selected); CHECK(loaded.vertices.size()==24); CHECK_FALSE(loaded.png.empty());
    }
    auto absent=ammoAssets(nlohmann::json::object());
    auto selected=tacz::pack::ammoVisualAssets(absent,m); CHECK_FALSE(selected.entityDeclared); CHECK_FALSE(selected.model);
    auto missingModel=ammoAssets({{"entity",entity()}},nlohmann::json::object(),false,true);
    CHECK_THROWS(tacz::pack::loadAmmoModel(missingModel,tacz::pack::ammoVisualAssets(missingModel,m)));
    auto missingTexture=ammoAssets({{"entity",entity()}},nlohmann::json::object(),true,false);
    CHECK_THROWS(tacz::pack::loadAmmoModel(missingTexture,tacz::pack::ammoVisualAssets(missingTexture,m)));
    m.gun="fixture:absent"; m.display="fixture:absent";
    CHECK_FALSE(tacz::pack::ammoVisualAssets(absent,m).gunResolved);
}
TEST_CASE("ammo gun particle overrides even when unsupported and without suppressing entity") {
    auto m=visualIdentity();
    auto ammo=nlohmann::json{{"entity",entity()},{"particle",{{"name","smoke"},{"count",0}}}};
    auto packs=ammoAssets(ammo,{{"ammo",{{"particle",{{"name","unknown:unsupported"},{"life_time",50}}}}}});
    auto selected=tacz::pack::ammoVisualAssets(packs,m); REQUIRE(selected.particle); CHECK(selected.model);
    CHECK(selected.particle->name=="unknown:unsupported"); CHECK(a::bedrockParticle(selected.particle->name).empty());
    auto invalid=ammoAssets(ammo,{{"ammo",{{"particle",{{"name",42}}}}}});
    auto broken=tacz::pack::ammoVisualAssets(invalid,m); CHECK(broken.particleDeclared); CHECK_FALSE(broken.particle); CHECK(broken.model);
    auto fallback=ammoAssets(ammo); auto f=tacz::pack::ammoVisualAssets(fallback,m);
    REQUIRE(f.particle); CHECK(f.particle->count==0); CHECK(f.particle->name=="smoke");
}
TEST_CASE("ammo tracer shares hole colour precedence and white fallback") {
    auto m=visualIdentity();
    auto packs=ammoAssets({{"tracer_color","#00FF00"}},{{"ammo",{{"tracer_color","#FF0000"}}}});
    CHECK(pack::ammoTracerColour(packs,m)==glm::vec3(1,0,0));
    packs=ammoAssets({{"tracer_color","#00FF00"}});
    CHECK(pack::ammoTracerColour(packs,m)==glm::vec3(0,1,0));
    packs=ammoAssets(nlohmann::json::object());
    CHECK(pack::ammoTracerColour(packs,m)==glm::vec3(1));
    packs=ammoAssets({{"tracer_color","#00FF00"}},{{"ammo",{{"tracer_color","bad"}}}});
    CHECK(pack::ammoTracerColour(packs,m)==glm::vec3(1));
}
TEST_CASE("java tracer vertices have uniform up normals and preserve face UVs") {
    auto base=a::buildJavaTracerVertices();
    REQUIRE(base.size()==48);
    for (auto const& v:base) {
        CHECK(v.normal==glm::vec3{0.f,1.f,0.f});
        CHECK(glm::length(v.normal)==doctest::Approx(1.f));
    }
    // Top/bottom quads (quads 2 and 3 in halo/core) retain flipped UV.y orientation.
    CHECK(base[8].uv!=base[0].uv);
    for (glm::vec3 cam:{glm::vec3{3,3,3},glm::vec3{-3,-3,-3},glm::vec3{0,3,0}}) {
        auto sorted=a::buildJavaTracerVertices(a::tracerSortKey(cam));
        REQUIRE(sorted.size()==48);
        for (auto const& v:sorted) CHECK(v.normal==glm::vec3{0.f,1.f,0.f});
    }
}
TEST_CASE("tracer terminal segment interpolates and discards zero-length hits") {
    auto sameTick=a::makeTerminalSegment(false,{99,99,99},{10,20,30},{2,0,0});
    REQUIRE(sameTick.active);
    CHECK(sameTick.from==glm::dvec3{8,20,30});
    CHECK(sameTick.to==glm::dvec3{10,20,30});
    CHECK(a::interpolateTerminal(sameTick.from,sameTick.to,0.f)==glm::dvec3{8,20,30});
    CHECK(a::interpolateTerminal(sameTick.from,sameTick.to,0.5f)==glm::dvec3{9,20,30});
    CHECK(a::interpolateTerminal(sameTick.from,sameTick.to,1.f)==glm::dvec3{10,20,30});

    auto multiTick=a::makeTerminalSegment(true,{100,64,-12},{105,64,-12},{20,0,0});
    REQUIRE(multiTick.active);
    CHECK(multiTick.from==glm::dvec3{100,64,-12});
    CHECK(multiTick.to==glm::dvec3{105,64,-12});
    CHECK(a::interpolateTerminal(multiTick.from,multiTick.to,0.25f)==glm::dvec3{101.25,64,-12});

    CHECK_FALSE(a::makeTerminalSegment(true,{10,20,30},{10,20,30},{5,0,0}).active);
    CHECK_FALSE(a::makeTerminalSegment(false,{},{10,20,30},{0,0,0}).active);
    CHECK_FALSE(a::makeTerminalSegment(false,{},{10,20,30},{1e-5,0,0}).active);
    CHECK_FALSE(a::makeTerminalSegment(false,{},{std::numeric_limits<double>::quiet_NaN(),0,0},{1,0,0}).active);
}
TEST_CASE("tracer actor rotation interpolation handles wraparound and alpha clamping") {
    auto wrapped=a::interpolateActorRotation({10.f,179.f},{20.f,-179.f},0.5f);
    CHECK(wrapped.x==doctest::Approx(15.f));
    CHECK(wrapped.y==doctest::Approx(180.f));
    auto negWrapped=a::interpolateActorRotation({-5.f,-170.f},{5.f,170.f},0.5f);
    CHECK(negWrapped.x==doctest::Approx(0.f));
    CHECK(negWrapped.y==doctest::Approx(-180.f));
    CHECK(a::interpolateActorRotation({1.f,2.f},{3.f,4.f},-0.5f)==glm::vec2{1.f,2.f});
    CHECK(a::interpolateActorRotation({1.f,2.f},{3.f,4.f},1.5f)==glm::vec2{3.f,4.f});
}
