#include <doctest/doctest.h>
#include <fstream>
#include "model/TrailParticle.h"
#include "model/ParticleProbe.h"

namespace t=tacz::model::trailparticle;
namespace p=tacz::model::particleprobe;
namespace {
nlohmann::json readParticle(std::string const& file) {
    std::ifstream input(std::string(TACZ_PROJECT_DIR)+"/packs/resource_packs/tacz_rp/particles/tacz/"+file+".particle.json");
    REQUIRE(input.good()); return nlohmann::json::parse(input);
}
}
TEST_CASE("trail experiment is eight sequential bounded requests without production fallback") {
    auto c=p::trailConfig(); REQUIRE(p::valid(c)); CHECK(p::unfiltered(c)); CHECK(c.count==8);
    CHECK(c.life==5); CHECK(c.sizeScale==1); CHECK(c.spread==0); CHECK(p::spacing(c)==20);
    p::Window w; w.arm(10,500,8,p::spacing(c));
    for (unsigned i=0;i<8;++i) {
        CHECK(w.due(10+i*20,500+i*1000)); CHECK(p::offset(c,i)==glm::dvec3(0,1,4)); ++w.index;
    }
    CHECK_FALSE(w.due(170,8500)); c.count=4; CHECK_FALSE(p::valid(c));
    CHECK(t::experimentEffect("tacz:smoke_probe")); CHECK_FALSE(t::experimentEffect("minecraft:basic_smoke_particle"));
}
TEST_CASE("trail resource ladder changes one feature per stage from verified probe") {
    auto original=readParticle("smoke_probe");
    auto renamed=nlohmann::json::parse(original.dump());
    std::string text=renamed.dump();
    for (size_t pos=0;(pos=text.find("tacz_probe_",pos))!=std::string::npos;pos+=11) text.replace(pos,11,"tacz_trail_");
    auto expected=nlohmann::json::parse(text);
    auto production=readParticle("trail_campfire_signal_smoke");
    auto const& target=production["particle_effect"]["components"];
    for (unsigned i=0;i<6;++i) {
        auto j=readParticle("trail_exp_"+std::to_string(i));
        REQUIRE(t::validate(j,t::Effects[i+1]).empty());
        auto& c=expected["particle_effect"]["components"];
        if (i==1) c["minecraft:particle_lifetime_expression"]=target["minecraft:particle_lifetime_expression"];
        if (i==2) c["minecraft:particle_appearance_billboard"]["size"]=target["minecraft:particle_appearance_billboard"]["size"];
        if (i==3) c["minecraft:particle_motion_dynamic"]=target["minecraft:particle_motion_dynamic"];
        if (i==4) c["minecraft:particle_appearance_tinting"]=target["minecraft:particle_appearance_tinting"];
        if (i==5) c["minecraft:particle_motion_collision"]={{"enabled",true},{"collision_drag",0},{"coefficient_of_restitution",0},{"collision_radius",.125},{"expire_on_contact",false}};
        expected["particle_effect"]["description"]["identifier"]=t::Effects[i+1];
        CHECK(j==expected);
    }
    REQUIRE(t::validate(production,t::Effects.back()).empty());
    auto noCollision=readParticle("trail_exp_4");
    noCollision["particle_effect"]["description"]["identifier"]=t::Effects.back();
    CHECK(production==noCollision); // identifier control with identical components
}
TEST_CASE("trail structural preflight rejects malformed fields without claiming Molang compilation") {
    auto j=readParticle("trail_exp_5"); REQUIRE(t::validate(j,t::Effects[6]).empty());
    auto mutate=[&](auto change) { auto bad=j; change(bad["particle_effect"]["components"]); CHECK_FALSE(t::validate(bad,t::Effects[6]).empty()); };
    mutate([](auto& c) { c["minecraft:particle_motion_collision"]["collision_radius"]=.501; });
    mutate([](auto& c) { c["minecraft:particle_motion_collision"]["expire_on_contact"]="false"; });
    mutate([](auto& c) { c["minecraft:particle_motion_collision"]["collision_drag"]="0"; });
    mutate([](auto& c) { c["minecraft:particle_motion_collision"]["collision_radiuz"]=.1; });
    mutate([](auto& c) { c["minecraft:particle_motion_dynamic"]["linear_acceleration"]={0,1}; });
    mutate([](auto& c) { c.erase("minecraft:particle_lifetime_expression"); });
    CHECK_FALSE(t::validate(j,"wrong:identifier").empty());
    j["particle_effect"]["components"]["minecraft:particle_lifetime_expression"]["max_lifetime"]="not valid Molang()";
    CHECK(t::validate(j,t::Effects[6]).empty()); // explicitly outside this validator's remit
}
TEST_CASE("trail alpha matches Java last sixty tick decrements for a five second life") {
    CHECK(t::alpha(0,5)==doctest::Approx(.95)); CHECK(t::alpha(2,5)==doctest::Approx(.95));
    for (int tick=0;tick<=60;++tick) CHECK(t::alpha(2+tick*.05,5)==doctest::Approx(.95-tick*.015));
    CHECK(t::alpha(5,5)==doctest::Approx(.05)); CHECK(t::alpha(0,1)==doctest::Approx(.95));
    CHECK(t::alpha(1,1)==doctest::Approx(.65)); // short life intentionally not stretched
}
