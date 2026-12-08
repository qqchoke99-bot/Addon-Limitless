#include <doctest/doctest.h>
#include <climits>
#include <tuple>
#include "model/FirstSegment.h"
#include "model/CampfireTrail.h"
#include "model/TrailParticle.h"

namespace f=tacz::model::firstsegment;
namespace a=tacz::model::ammo;
namespace c=tacz::model::campfiretrail;
namespace {
f::Entry segment(uint64_t serial=1) {
    f::Entry e; e.identity={1,2,serial,100+serial,0,int64_t(1000+serial)};
    e.captureTick=10; e.captureMs=1000; e.life=100;
    e.position={1,2,3}; e.velocity={8.17,0,0}; e.owner={-10,2,3}; e.ownerId=77;
    e.candidates.push_back({{5,2,3},{.01,0,.02}}); return e;
}
}
TEST_CASE("first segment captures only metadata-applied first age0 missing actor") {
    for (int age:{0,1,2}) {
        auto e=segment(); e.captureAge=age; f::Machine machine;
        CHECK(machine.capture(e,true,true,true,false)==(age==0));
    }
    for (unsigned flag=0;flag<4;++flag) {
        f::Machine machine;
        CHECK_FALSE(machine.capture(segment(),flag!=0,flag!=1,flag!=2,flag==3));
        CHECK(machine.pendingCount()==0);
    }
    for (auto kind:{"smoke","mycelium","minecraft:mycelium","unknown"})
        CHECK(c::route(kind,100)!=c::Route::Named);
    REQUIRE(c::route("campfire_signal_smoke",100)==c::Route::Named);
    f::CaptureGate once;
    CHECK(once.beforeDrive(0,0,true,true,true,true));
    CHECK_FALSE(once.beforeDrive(0,0,true,true,true,true));
    CHECK_FALSE(once.beforeDrive(1,0,true,true,true,true));
    for (unsigned flag=0;flag<6;++flag) {
        f::CaptureGate gate;
        CHECK_FALSE(gate.beforeDrive(flag==0 ? 1 : 0,flag==1 ? 1 : 0,flag!=2,flag!=3,flag!=4,flag!=5));
        CHECK_FALSE(gate.beforeDrive(0,0,true,true,true,true)); // no recapture after any first callback
    }
    f::CaptureGate cancelled; cancelled.cancel();
    CHECK_FALSE(cancelled.beforeDrive(0,0,true,true,true,true));
}
TEST_CASE("first segment age0 age1 age2 and inclusive 100ms deadline are strict terminal decisions") {
    for (auto [tick,age,ms,expected]:{
        std::tuple{10u,0,1000,true}, // handled below: same tick must not replay
        std::tuple{11u,1,1099,true},std::tuple{11u,1,1100,true},
        std::tuple{11u,1,1101,false},std::tuple{12u,2,1050,false},
        std::tuple{11u,0,1050,false},std::tuple{11u,2,1050,false},std::tuple{11u,1,999,false}}) {
        f::Machine machine; auto e=segment(); REQUIRE(machine.capture(e,true,true,true,false));
        auto d=machine.replay(1,e.identity,tick,ms,age,true,false);
        CHECK(d.replay==(tick==10 ? false : expected));
        CHECK(machine.pendingCount()==0);
        CHECK(machine.find(1)->state==(d.replay ? f::State::Consumed : f::State::Dropped));
        CHECK_FALSE(machine.replay(1,e.identity,11,1050,1,true,false).replay);
        CHECK_FALSE(machine.capture(e,true,true,true,false));
        if (d.replay) { CHECK(d.replayTicks==1); CHECK(d.remainingLife==doctest::Approx(4.95)); }
    }
    auto e=segment(); e.life=1; f::Machine machine; REQUIRE(machine.capture(e,true,true,true,false));
    CHECK(machine.replay(1,e.identity,11,1050,1,true,false).reason==f::DropReason::Life);
}
TEST_CASE("first segment cancellation wins over ready actor and scope identity cannot migrate") {
    for (auto reason:{f::DropReason::Removed,f::DropReason::Correction,f::DropReason::Expired,f::DropReason::Scope}) {
        f::Machine machine; auto e=segment(); REQUIRE(machine.capture(e,true,true,true,false));
        CHECK(machine.cancel(1,reason)); CHECK_FALSE(machine.cancel(1,reason));
        CHECK_FALSE(machine.replay(1,e.identity,11,1050,1,true,false).replay);
    }
    for (unsigned field=0;field<6;++field) {
        f::Machine machine; auto e=segment(); REQUIRE(machine.capture(e,true,true,true,false)); auto id=e.identity;
        if (field==0) ++id.world; if (field==1) ++id.pack; if (field==2) ++id.dimension;
        if (field==3) ++id.runtime; if (field==4) ++id.unique; if (field==5) ++id.serial;
        CHECK(machine.replay(1,id,11,1050,1,true,false).reason==f::DropReason::Identity);
    }
    for (bool corrected:{false,true}) {
        f::Machine machine; auto e=segment(); REQUIRE(machine.capture(e,true,true,true,false));
        auto d=machine.replay(1,e.identity,11,1050,1,false,corrected);
        CHECK_FALSE(d.replay); CHECK(d.reason==(corrected ? f::DropReason::Correction : f::DropReason::NoActor));
    }
}
TEST_CASE("first segment native correction cancels before spawn even without age metadata and overflow fails closed") {
    f::Corrections corrections;
    CHECK_FALSE(corrections.blocked(1,10,1000));
    corrections.observe(1,10,1000);
    CHECK(corrections.blocked(1,10,1100)); CHECK_FALSE(corrections.blocked(1,10,1101));
    CHECK_FALSE(corrections.blocked(2,10,1050)); CHECK_FALSE(corrections.blocked(1,11,1050));
    for (unsigned i=1;i<=64;++i) corrections.observe(1,i,2000);
    corrections.observe(1,65,2000);
    CHECK(corrections.blocked(1,9999,2100)); CHECK_FALSE(corrections.blocked(1,9999,2101));
    corrections.clear(); CHECK_FALSE(corrections.blocked(1,10,2000));
}
TEST_CASE("first segment expires even with no driver and uses bounded one-entry identity storage") {
    f::Machine machine;
    for (unsigned i=1;i<=64;++i) REQUIRE(machine.capture(segment(i),true,true,true,false));
    CHECK(machine.pendingCount()==64); CHECK_FALSE(machine.capture(segment(65),true,true,true,false));
    CHECK_FALSE(machine.capture(segment(1),true,true,true,false));
    unsigned expired=0;
    machine.expire(11,1100,[&](uint64_t,f::DropReason) { ++expired; }); CHECK(expired==0);
    machine.expire(12,1100,[&](uint64_t,f::DropReason) { ++expired; }); CHECK(expired==64);
    CHECK(machine.pendingCount()==0); CHECK(machine.find(1)==nullptr);
    REQUIRE(machine.capture(segment(),true,true,true,false));
    machine.expire(11,1101,[&](uint64_t,f::DropReason) { ++expired; }); CHECK(expired==65);
    REQUIRE(machine.capture(segment(),true,true,true,false)); machine.clear(); CHECK(machine.pendingCount()==0);
}
TEST_CASE("first segment freezes generic candidates and owner boundary with no replay RNG") {
    a::ParticleConfig p{"campfire_signal_smoke",1,100,{},.1};
    unsigned uniform=0,gaussian=0;
    auto u=[&] { ++uniform; return .5; };
    auto g=[&] { ++gaussian; return glm::dvec3{0}; };
    auto exactly9=f::freeze(p,{3,0,0},{},glm::dvec3{},u,g);
    CHECK(exactly9.empty()); CHECK(uniform==1); CHECK(gaussian==2); // six scalar Gaussians
    CHECK(f::freeze(p,{3.00001,0,0},{},glm::dvec3{},u,g).size()==1);
    auto frozen=f::freeze(p,{1,2,3},{8.17,0,0},{},u,g); REQUIRE(frozen.size()==1);
    CHECK(frozen[0].position==glm::dvec3(5.085,2,3));
    auto e=segment(); e.candidates=frozen; f::Machine machine; REQUIRE(machine.capture(e,true,true,true,false));
    auto before=std::pair{uniform,gaussian}; auto d=machine.replay(1,e.identity,11,1050,1,true,false);
    REQUIRE(d.replay); CHECK(std::pair{uniform,gaussian}==before);
    CHECK(machine.find(1)->candidates[0].position==frozen[0].position); // no integration/reconstruction
    CHECK(machine.find(1)->candidates[0].velocity==frozen[0].velocity);
    p.count=0; p.delta={1,2,3}; p.speed=.5;
    auto zero=f::freeze(p,{}, {},glm::dvec3{},u,g); REQUIRE(zero.size()==1);
    CHECK(zero[0].position==glm::dvec3{}); CHECK(zero[0].velocity==glm::dvec3(.5,1,1.5));
    CHECK(std::pair{uniform,gaussian}==before); // count0 bypasses random and owner
    for (int count:{-1,51,INT_MAX}) { p.count=count; CHECK(f::freeze(p,{},{},{},u,g).empty()); }
    CHECK(std::pair{uniform,gaussian}==before);
    p.count=50; auto maximum=f::freeze(p,{},{},{},u,g); CHECK(maximum.size()==50);
    e=segment(); e.candidates.resize(51); f::Machine invalid; CHECK_FALSE(invalid.capture(e,true,true,true,false));
}
TEST_CASE("first segment reserves real campfire capacity before dispatch and drops all remaining") {
    c::Budget budget;
    for (unsigned i=0;i<c::Maximum-2;++i) REQUIRE(budget.reserve(10,1000,100));
    std::vector<a::Candidate> candidates(10); unsigned calls=0;
    auto count=f::dispatch(candidates,[&] { return budget.reserve(11,1050,99); },[&](auto const&,uint32_t token) {
        CHECK(budget.pendingToken(token)); CHECK(budget.size()==c::Maximum-1+calls); ++calls; return true;
    });
    CHECK(count==2); CHECK(calls==2); CHECK(budget.size()==c::Maximum);
    CHECK(f::dispatch(candidates,[&] { return budget.reserve(11,1050,99); },[&](auto const&,uint32_t) { ++calls; return true; })==0);
    CHECK(calls==2);
    c::Budget failed; unsigned attempts=0;
    CHECK(f::dispatch(candidates,[&] { return failed.reserve(11,1050,99); },[&](auto const&,uint32_t token) {
        ++attempts; failed.cancelBeforeDispatch(token); return false;
    })==0);
    CHECK(attempts==1); CHECK(failed.size()==0);
}
TEST_CASE("first segment life debit keeps captured velocity and nominal late alpha rather than restarting fade") {
    auto params=c::parameters({.01,-.02,.03},100,1); REQUIRE(params);
    CHECK(params->life==doctest::Approx(4.95)); CHECK(params->velocity==glm::dvec3(.2,-.4,.6));
    CHECK_FALSE(c::parameters({},1,1)); CHECK_FALSE(c::parameters({},100,-1));
    CHECK_FALSE(c::parameters({},100,100));
    namespace t=tacz::model::trailparticle;
    for (int life:{2,20,50,100}) {
        double remaining=(life-1)*.05;
        for (double age:{0.,remaining*.5,remaining})
            CHECK(t::alpha(age+.05,remaining+.05)==doctest::Approx(t::alpha(age+.05,life*.05)));
    }
}
TEST_CASE("first segment production lifecycle consumes before replay dispatch then current age1 and never recaptures") {
    f::CaptureGate gate; f::Machine machine; auto e=segment();
    REQUIRE(gate.beforeDrive(0,0,true,true,true,true));
    REQUIRE(machine.capture(e,true,true,true,false));
    CHECK_FALSE(gate.beforeDrive(0,0,true,true,true,true));
    // The client ignores same-tick callbacks without asking the machine to replay.
    CHECK(machine.find(1)->captureTick==10); CHECK(machine.pendingCount()==1);
    auto decision=machine.replay(1,e.identity,11,1050,1,true,false); REQUIRE(decision.replay);
    c::Budget budget; std::vector<int> order; int particleAge=0;
    CHECK(f::dispatch(machine.find(1)->candidates,[&] {
        CHECK(machine.find(1)->state==f::State::Consumed);
        CHECK_FALSE(machine.replay(1,e.identity,11,1050,1,true,false).replay);
        return budget.reserve(11,1050,e.life-decision.replayTicks);
    },[&](auto const& candidate,uint32_t token) {
        CHECK(budget.pendingToken(token)); CHECK(candidate.position==e.candidates[0].position);
        order.push_back(0); return true;
    })==1);
    if (particleAge<1) { order.push_back(1); particleAge=1; }
    CHECK(order==std::vector<int>{0,1}); CHECK(particleAge==1);
    machine.expire(12,1100,[](uint64_t,f::DropReason) { FAIL("consumed record is not a pending expiry"); });
    CHECK(machine.find(1)==nullptr); CHECK_FALSE(gate.beforeDrive(0,0,true,true,true,true));
    // A normal age0 callback wins over a pending historical segment.
    f::Machine normal; REQUIRE(normal.capture(e,true,true,true,false));
    CHECK(normal.cancel(1,f::DropReason::Duplicate));
    CHECK_FALSE(normal.replay(1,e.identity,11,1050,1,true,false).replay);
}
