#include <doctest/doctest.h>
#include <climits>
#include <fstream>
#include "model/CampfireTrail.h"

namespace c=tacz::model::campfiretrail;
namespace a=tacz::model::ammo;
TEST_CASE("production campfire dispatch has one generic kind and an explicit native rollback") {
    for (auto name:{"campfire_signal_smoke","minecraft:campfire_signal_smoke"}) {
        CHECK(c::route(name,100)==c::Route::Named);
        CHECK(c::route(name,100,false)==c::Route::Native);
        CHECK(c::route(name,100,true,true)==c::Route::Native);
        for (int life:{INT_MIN,-1,0,1201,INT_MAX}) CHECK(c::route(name,life)==c::Route::Skip);
        for (int life:{1,4,5,100,101,1200}) CHECK(c::route(name,life)==c::Route::Named);
    }
    for (auto name:{"smoke","minecraft:smoke","mycelium","minecraft:mycelium","unknown:campfire_signal_smoke","unknown"}) {
        CHECK(c::route(name,100)==c::Route::Native);
        CHECK(c::route(name,0)==c::Route::Native); // do not change other kinds' lifetime policy
    }
}
TEST_CASE("production campfire converts existing Java candidates without resampling") {
    a::ParticleConfig p{"minecraft:campfire_signal_smoke",0,1,{1,-2,3},.1};
    auto candidate=a::zeroCandidate(p,{10,20,30});
    auto params=c::parameters(candidate.velocity,p.lifetime); REQUIRE(params);
    CHECK(params->velocity.x==doctest::Approx(2)); CHECK(params->velocity.y==doctest::Approx(-4));
    CHECK(params->velocity.z==doctest::Approx(6)); CHECK(params->life==doctest::Approx(.05));
    p.count=25; p.lifetime=100;
    candidate=a::randomCandidate(p,{10,20,30},{40,0,0},.5,{1,2,-1},{-2,3,4});
    CHECK(candidate.position==glm::dvec3(31,16,27));
    REQUIRE(a::outsideOwner(candidate,glm::dvec3(10,20,30)));
    params=c::parameters(candidate.velocity,p.lifetime); REQUIRE(params);
    CHECK(params->velocity.x==doctest::Approx(-4)); CHECK(params->velocity.y==doctest::Approx(6));
    CHECK(params->velocity.z==doctest::Approx(8)); CHECK(params->life==5);
    CHECK(c::parameters({},1200)->life==60);
    for (int life:{INT_MIN,-1,0,1201,INT_MAX}) CHECK_FALSE(c::parameters({},life));
    CHECK_FALSE(c::parameters({std::numeric_limits<double>::infinity(),0,0},100));
    CHECK_FALSE(c::parameters({std::numeric_limits<double>::max(),0,0},100));
    CHECK_FALSE(c::parameters({0,std::numeric_limits<double>::quiet_NaN(),0},100));
    CHECK(c::validPosition({1000,-64,-1000}));
    CHECK_FALSE(c::validPosition({0,std::numeric_limits<double>::infinity(),0}));
}
TEST_CASE("campfire local leases aggregate different lifetimes and never shorten them at cap") {
    c::Budget b;
    for (unsigned i=0;i<c::Maximum;++i) {
        auto token=b.reserve(100,5000,i%2 ? 100 : 1); REQUIRE(token!=0); REQUIRE(b.acknowledge(token));
    }
    CHECK(b.size()==c::Maximum); CHECK_FALSE(b.available()); CHECK(b.reserve(100,5000,100)==0);
    CHECK_FALSE(b.advance(102,10000)); CHECK(b.size()==c::Maximum); // short life plus two tick grace
    CHECK_FALSE(b.advance(103,5149)); CHECK(b.size()==c::Maximum); // AND wall clock
    CHECK_FALSE(b.advance(103,5150)); CHECK(b.size()==c::Maximum/2);
    CHECK_FALSE(b.advance(201,10100)); CHECK(b.size()==c::Maximum/2);
    CHECK_FALSE(b.advance(202,10099)); CHECK(b.size()==c::Maximum/2);
    CHECK_FALSE(b.advance(202,10100)); CHECK(b.size()==0);
    CHECK(b.reserve(202,10100,100)!=0); // reuse estimate, not proof of native cleanup
}
TEST_CASE("campfire asynchronous acknowledgments are bounded and late callbacks cannot replay") {
    c::Budget b;
    auto token=b.reserve(10,1000,1); REQUIRE(token);
    CHECK_FALSE(b.advance(13,1150)); CHECK(b.size()==1); // expired estimate, unresolved dispatch retained
    CHECK_FALSE(b.advance(29,2000)); CHECK_FALSE(b.advance(30,1999));
    CHECK(b.advance(30,2000)); CHECK(b.size()==0);
    CHECK_FALSE(b.acknowledge(token)); CHECK_FALSE(b.advance(31,2050));
    auto other=b.reserve(31,2050,100); REQUIRE(other!=token);
    b.settlePending(); CHECK_FALSE(b.acknowledge(other)); // world/reload cancels observation, not lease
    CHECK(b.size()==1); CHECK_FALSE(b.advance(131,7050)); CHECK(b.size()==1);
    CHECK_FALSE(b.advance(133,7150)); CHECK(b.size()==0);
    CHECK(b.reserve(200,10000,INT_MAX)==0); CHECK(b.size()==0);
    auto cancelled=b.reserve(200,10000,100); REQUIRE(cancelled);
    b.cancelBeforeDispatch(cancelled); CHECK(b.size()==0);
    CHECK_FALSE(b.acknowledge(cancelled));
}
TEST_CASE("native rollback appends share campfire capacity with outstanding named requests") {
    c::Budget b;
    for (unsigned i=0;i<c::Maximum/2;++i) REQUIRE(b.reserve(1,50,100)!=0);
    for (unsigned i=c::Maximum/2;i<c::Maximum;++i) REQUIRE(b.reserveNative(1,50,100));
    CHECK_FALSE(b.reserveNative(1,50,100)); CHECK_FALSE(b.available()); CHECK(b.size()==c::Maximum);
    b.settlePending(); // scope change retains both kinds of estimates
    CHECK_FALSE(b.advance(102,5150)); CHECK(b.size()==c::Maximum);
    CHECK_FALSE(b.advance(103,5150)); CHECK(b.size()==0);
}
TEST_CASE("campfire 6000 lease boundary drops new candidates without eviction and reopens after expiry") {
    REQUIRE(c::Maximum==6000); // intentional production policy, not native occupancy
    c::Budget b;
    auto first=b.reserve(1,50,100); REQUIRE(first);
    for (unsigned i=1;i<c::Maximum;++i) REQUIRE(b.reserveNative(1,50,100));
    CHECK(b.size()==c::Maximum); CHECK(b.peakLive()==c::Maximum);
    for (unsigned i=0;i<50;++i) {
        CHECK(b.reserve(2,100,1)==0); CHECK_FALSE(b.reserveNative(2,100,1));
    }
    CHECK(b.pendingToken(first)); REQUIRE(b.acknowledge(first)); // old request never evicted
    CHECK_FALSE(b.advance(102,5150)); CHECK_FALSE(b.available()); // tick grace not done
    CHECK_FALSE(b.advance(103,5149)); CHECK_FALSE(b.available()); // wall grace not done
    CHECK_FALSE(b.advance(103,5150)); CHECK(b.size()==0); CHECK(b.available());
    CHECK(b.peakLive()==c::Maximum); // expiry cannot hide this window's high-water mark
    b.resetPeak(); CHECK(b.peakLive()==0);
    auto next=b.reserve(103,5150,100); REQUIRE(next); CHECK(next>first);
    CHECK_FALSE(b.acknowledge(first)); CHECK(b.pendingToken(next)); CHECK(b.peakLive()==1);
    b.resetPeak(); CHECK(b.peakLive()==1); // carry existing leases into next window
    b.cancelBeforeDispatch(next); CHECK(b.size()==0); CHECK(b.peakLive()==1);
    b.resetPeak(); CHECK(b.peakLive()==0);
}
TEST_CASE("production campfire RP isolates collision only and retains Java motion and fade") {
    std::ifstream file(std::string(TACZ_PROJECT_DIR)+"/packs/resource_packs/tacz_rp/"+c::Resource);
    REQUIRE(file.good()); auto j=nlohmann::json::parse(file);
    auto const& e=j.at("particle_effect"); CHECK(e.at("description").at("identifier")==c::Effect);
    CHECK(e.at("description").at("basic_render_parameters").at("material")=="particles_blend");
    CHECK(e.at("description").at("basic_render_parameters").at("texture")=="textures/particle/campfire_smoke");
    auto const& components=e.at("components");
    CHECK(components.at("minecraft:emitter_rate_instant").at("num_particles")==1);
    CHECK(components.at("minecraft:emitter_lifetime_once").at("active_time")==.05);
    CHECK_FALSE(components.contains("minecraft:emitter_lifetime_looping"));
    CHECK_FALSE(components.contains("minecraft:emitter_rate_steady"));
    CHECK_FALSE(components.contains("minecraft:emitter_local_space"));
    CHECK(components.at("minecraft:particle_lifetime_expression").at("max_lifetime")=="variable.tacz_trail_life");
    auto const& motion=components.at("minecraft:particle_motion_dynamic");
    CHECK(motion.at("linear_drag_coefficient")==0);
    CHECK(motion.at("linear_acceleration")==nlohmann::json::array({"math.random(-0.08, 0.08)",-.0012,"math.random(-0.08, 0.08)"}));
    CHECK_FALSE(components.contains("minecraft:particle_motion_collision"));
    auto const& billboard=components.at("minecraft:particle_appearance_billboard");
    CHECK(billboard.at("size")[0]=="0.3 + 0.3 * variable.particle_random_1");
    CHECK(billboard.at("size")[0]==billboard.at("size")[1]);
    CHECK(components.at("minecraft:particle_appearance_tinting").at("color")[3]==
        "0.95 - 0.3 * math.max(0, variable.particle_age + variable.tacz_trail_age_offset - math.max(0, variable.particle_lifetime + variable.tacz_trail_age_offset - 3))");
    auto text=j.dump(); CHECK(text.find("probe")==std::string::npos); CHECK(text.find("clamp")==std::string::npos);
    // Resource contract only, not native parsing/Molang or in-game appearance acceptance.
}
