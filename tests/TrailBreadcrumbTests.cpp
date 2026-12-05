#include <doctest/doctest.h>
#include <algorithm>
#include <fstream>
#include "model/CampfireTrail.h"
#include "model/TrailBreadcrumb.h"
#include "client/render/TrailBreadcrumb.h"

namespace c=tacz::model::campfiretrail;
namespace b=tacz::model::trailbreadcrumb;
TEST_CASE("resource preflight clears successful and partial reads at each native boundary") {
    std::string bytes="stale previous read";
    unsigned calls=0;
    auto json=[&](std::string& output) { ++calls; REQUIRE(output.empty()); output="{\"particle_effect\":{}}"; return true; };
    auto texture=[&](std::string& output) { ++calls; REQUIRE(output.empty()); output.assign("\x89PNG\r\n",6); return true; };
    REQUIRE(c::readResource(bytes,json)); CHECK(bytes=="{\"particle_effect\":{}}");
    REQUIRE(c::readResource(bytes,texture)); CHECK(bytes.size()==6); CHECK(calls==2);
    CHECK_FALSE(c::readResource(bytes,[&](std::string& output) { REQUIRE(output.empty()); output="partial"; return false; }));
    REQUIRE(c::readResource(bytes,texture)); CHECK(bytes.size()==6); CHECK(calls==3);
    CHECK_FALSE(c::readResource(bytes,[](std::string& output) { REQUIRE(output.empty()); return false; }));
    CHECK(bytes.empty());
}
TEST_CASE("breadcrumb process window bounds submissions routes and duplicate asynchronous observations") {
    b::Window w;
    for (unsigned i=1;i<=12;++i) { CHECK(w.route()==i); CHECK(w.captureAttempt()==i); }
    for (unsigned i=0;i<100;++i) { CHECK(w.route()==0); CHECK(w.captureAttempt()==0); }
    for (unsigned i=1;i<=12;++i) { CHECK(w.submit()==i); w.bind(i,1000+i); }
    CHECK(w.submit()==0); w.bind(13,99999); w.bind(0,99999);
    CHECK(w.claim(0,b::Phase::Capture)==0); CHECK(w.claim(99999,b::Phase::Capture)==0);
    CHECK(w.claim(1001,b::Phase::Capture)==1); CHECK(w.claim(1001,b::Phase::Capture)==0);
    CHECK(w.claim(1001,b::Phase::Observed)==1); CHECK(w.claim(1001,b::Phase::Observed)==0);
    CHECK(w.claim(1012,b::Phase::Observed)==12); CHECK(w.claim(1012,b::Phase::Capture)==12);
    c::Budget budget; CHECK_FALSE(budget.pending());
    auto token=budget.reserve(1,50,100); REQUIRE(token); CHECK(budget.pending());
    CHECK(budget.acknowledge(token)); CHECK_FALSE(budget.pending());
    REQUIRE(budget.reserve(1,50,100)); budget.settlePending(); CHECK_FALSE(budget.pending());
    REQUIRE(budget.reserveNative(1,50,100)); CHECK_FALSE(budget.pending());
    auto first=budget.reserve(1,50,100),second=budget.reserve(1,50,100);
    REQUIRE(first); REQUIRE(second); CHECK(budget.pending());
    budget.cancelBeforeDispatch(first); CHECK(budget.pending());
    CHECK_FALSE(budget.advance(21,1049)); CHECK(budget.pending());
    CHECK(budget.advance(21,1050)); CHECK_FALSE(budget.pending());
    CHECK_FALSE(budget.acknowledge(second));
    for (unsigned i=1;i<=12;++i) {
        auto name="effect:"+std::to_string(i); CHECK(w.effectName(name)==i); CHECK(w.effectName(name)==0);
    }
    CHECK(w.effectName("effect:13")==0);
}
TEST_CASE("production breadcrumb writer makes complete bounded records immediately readable without closing") {
    namespace d=tacz::client::trailbreadcrumb;
    auto dir=std::filesystem::path(TACZ_PROJECT_DIR)/"build/trail-breadcrumb-test";
    REQUIRE(d::initialize(dir));
    d::enabled::write(0,"must-not-write");
    unsigned constructed=0;
    unsigned samples=0,tokens=0;
    auto format=[&] { ++constructed; return std::string("must-not-write"); };
    auto beforeSize=std::filesystem::file_size(dir/"campfire-trail-breadcrumb.log");
    for (int i=0;i<100;++i) {
        TACZ_TRAIL_WRITE(++samples,"disabled-step",++tokens,format());
        CHECK(d::route()==0); CHECK(d::submit()==0); CHECK(d::captureAttempt()==0);
        d::bind(1,1); d::effectName("disabled-name"); CHECK(d::claim(1,b::Phase::Capture)==0);
    }
    CHECK(constructed==0);
    CHECK(samples==0); CHECK(tokens==0);
    CHECK(std::filesystem::file_size(dir/"campfire-trail-breadcrumb.log")==beforeSize);
    // Explicit enabled writer exercises the same forensics implementation even
    // though the production default compiles all detailed call sites away.
    for (unsigned i=1;i<=12;++i) {
        auto sample=d::enabled::submit(); REQUIRE(sample==i); d::enabled::bind(sample,500+i);
        d::enabled::write(sample,"test.before",500+i,"detail=line1\nline2");
        d::enabled::write(sample,"test.after",500+i);
    }
    CHECK(d::enabled::submit()==0); d::enabled::write(d::enabled::submit(),"must-not-write");
    std::ifstream file(dir/"campfire-trail-breadcrumb.log",std::ios::binary); REQUIRE(file.good());
    std::string text{std::istreambuf_iterator<char>(file),{}};
    auto session=text.rfind("stage=session.begin"); REQUIRE(session!=std::string::npos);
    auto tail=text.substr(session);
    CHECK(tail.find("must-not-write")==std::string::npos);
    CHECK(tail.find("sample=12 token=512 stage=test.after")!=std::string::npos);
    CHECK(tail.find("detail=line1 line2\r\n")!=std::string::npos);
    CHECK(std::count(tail.begin(),tail.end(),'\n')==25); // session + 24 flushed records
    CHECK(tail.ends_with("stage=test.after\r\n"));
    for (unsigned i=1;i<=12;++i) {
        auto name="test:effect_"+std::to_string(i);
        d::enabled::effectName(name); d::enabled::effectName(name);
    }
    d::enabled::effectName("test:effect_over_limit");
    REQUIRE(d::armExperiment()); CHECK_FALSE(d::armExperiment());
    for (unsigned i=0;i<8;++i) d::experiment(0,"resource.structural-ok","test:effect");
    for (unsigned i=1;i<=8;++i) {
        d::experiment(i,"api.before","test:effect"); d::experiment(i,"api.after","test:effect");
        d::experiment(i,"capture","test:effect",true); d::experiment(i,"append","test:effect",true,true);
    }
    for (unsigned i=1;i<=8;++i) d::experiment(i,"result","test:effect",true,true);
    d::experiment(99,"over-limit","test:effect");
    std::ifstream updated(dir/"campfire-trail-breadcrumb.log",std::ios::binary); REQUIRE(updated.good());
    text.assign(std::istreambuf_iterator<char>(updated),{});
    tail=text.substr(text.rfind("stage=session.begin"));
    CHECK(std::count(tail.begin(),tail.end(),'\n')==86); // 25 + 12 names + begin + 48 experiment records
    CHECK(tail.find("effect_over_limit")==std::string::npos);
    CHECK(tail.find("phase=over-limit")==std::string::npos);
    CHECK(tail.find("token=8 stage=experiment phase=result effect=test:effect captured=1 appended=1\r\n")!=std::string::npos);
    CHECK(tail.find("nativeRegistry=unverified MolangCompile=unverified")!=std::string::npos);
    d::prepared(10,25,75,100); d::prepared(10,25,75,100); d::prepared(9,25,75,100);
    d::prepared(11,1,2,3);
    std::ifstream warmed(dir/"campfire-trail-breadcrumb.log",std::ios::binary); REQUIRE(warmed.good());
    text.assign(std::istreambuf_iterator<char>(warmed),{});
    tail=text.substr(text.rfind("stage=session.begin"));
    CHECK(std::count(tail.begin(),tail.end(),'\n')==88); // once per epoch, no submit samples consumed
    CHECK(tail.find("stage=warmup.complete epoch=10 resourcesMs=25 mapMs=75 totalMs=100 particleAPICalls=0\r\n")!=std::string::npos);
    CHECK(tail.ends_with("stage=warmup.complete epoch=11 resourcesMs=1 mapMs=2 totalMs=3 particleAPICalls=0\r\n"));
    d::failure(10,"first\nreason"); d::failure(10,"duplicate"); d::failure(9,"stale"); d::failure(11,"next");
    std::ifstream failed(dir/"campfire-trail-breadcrumb.log",std::ios::binary); REQUIRE(failed.good());
    text.assign(std::istreambuf_iterator<char>(failed),{});
    tail=text.substr(text.rfind("stage=session.begin"));
    CHECK(std::count(tail.begin(),tail.end(),'\n')==90);
    CHECK(tail.find("stage=scope.failure epoch=10 reason=first reason\r\n")!=std::string::npos);
    CHECK(tail.find("reason=duplicate")==std::string::npos); CHECK(tail.find("reason=stale")==std::string::npos);
}
TEST_CASE("detailed breadcrumb lazy gate eliminates construction and writer work but enabled mode executes once") {
    CHECK_FALSE(b::Detailed);
    unsigned strings=0,writes=0,locks=0;
    auto construct=[&] { ++strings; return std::string("expensive"); };
    auto writer=[&](auto const&) { ++locks; ++writes; };
    b::detail([&] { writer(construct()); });
    CHECK(strings==0); CHECK(writes==0); CHECK(locks==0);
    b::detail<true>([&] { writer(construct()); });
    CHECK(strings==1); CHECK(writes==1); CHECK(locks==1);
}
TEST_CASE("campfire full submit timer covers early return exceptions destruction and peak tick aggregation") {
    c::SubmitCosts costs; uint64_t ns=100;
    auto run=[&](bool throws) {
        c::SubmitTimer timer([&] { return ns; },[&](uint64_t elapsed) { costs.add(elapsed); });
        struct Cleanup { uint64_t& clock; ~Cleanup() { clock+=7; } } cleanup{ns};
        ns+=13;
        if (throws) throw 1;
        return; // both paths include cleanup before timer is destroyed
    };
    run(false); CHECK(costs.calls==1); CHECK(costs.totalNs==20); CHECK(costs.maxNs==20);
    CHECK_THROWS(run(true)); CHECK(costs.calls==2); CHECK(costs.totalNs==40); CHECK(costs.peakTickNs==40);
    costs.finishTick(); CHECK(costs.tickNs==0);
    { c::SubmitTimer timer([&] { return ns; },[&](uint64_t elapsed) { costs.add(elapsed); }); ns+=30; }
    CHECK(costs.totalNs==70); CHECK(costs.maxNs==30); CHECK(costs.peakTickNs==40);
    costs={}; CHECK(costs.calls==0); CHECK(costs.totalNs==0); CHECK(costs.peakTickNs==0);
}
