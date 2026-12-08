#include <doctest/doctest.h>
#include "debug/CrawlProbe.h"
using namespace tacz::debug::crawlprobe;

TEST_CASE("crawlprobe disabled entry never invokes component reader") {
    std::atomic<bool> enabled{false};
    unsigned reads=0,locks=0,allocations=0;
    auto reader=[&] { ++reads; ++locks; ++allocations; };
    for (unsigned i=0;i<1000;++i) observe(enabled,reader);
    CHECK(reads==0); CHECK(locks==0); CHECK(allocations==0);
    enabled=true; observe(enabled,reader); CHECK(reads==1);
}
TEST_CASE("crawlprobe revision resets window budget and expires at exact boundaries") {
    Budget b; b.reset(true); auto revision=b.revision;
    CHECK(b.advance(100,ServerTicks)); CHECK(b.advance(499,ServerTicks));
    CHECK_FALSE(b.advance(500,ServerTicks)); CHECK_FALSE(b.advance(501,ServerTicks));
    b.reset(true); CHECK(b.revision==revision+1); CHECK_FALSE(b.origin);
    CHECK(b.advance(900,ClientFrames)); CHECK(b.advance(4899,ClientFrames)); CHECK_FALSE(b.advance(4900,ClientFrames));
    b.reset(false); CHECK_FALSE(b.advance(1,ServerTicks));
}
TEST_CASE("crawlprobe reserve protects transitions while global rate stays 128") {
    Rate rate;
    for (unsigned i=0;i<96;++i) CHECK(rate.take(1000,false));
    CHECK_FALSE(rate.take(1000,false));
    for (unsigned i=0;i<32;++i) CHECK(rate.take(1000,true));
    CHECK_FALSE(rate.take(1999,true)); CHECK(rate.take(2000,false));
}
TEST_CASE("crawlprobe bounded input rows and one state per completed tick") {
    Window w; w.bind({1,2,3,4,5,0,0,true},1); Rate rate;
    for (unsigned i=0;i<InputLines;++i) CHECK(w.take(true,true,i,i*1000,rate));
    CHECK_FALSE(w.take(true,true,1024,1024000,rate));
    CHECK(w.counts.attempted==1025); CHECK(w.counts.emitted==1024); CHECK(w.counts.dropped==1);
    CHECK(w.take(false,true,100,1025000,rate));
    CHECK_FALSE(w.take(false,true,100,1025000,rate));
    CHECK(w.take(false,false,101,1025000,rate));
}
TEST_CASE("crawlprobe scope retirement rejects dead samples and never replenishes input quotas") {
    Window w; Scope scope{1,2,3,4,5,0,0,true};
    CHECK(w.bind(scope,1)); Rate rate;
    CHECK(w.take(true,true,1,1000,rate));
    scope.alive=false; CHECK(w.bind(scope,2));
    CHECK_FALSE(w.take(true,true,2,2000,rate));
    scope.alive=true; scope.dim=1; CHECK(w.bind(scope,3)); CHECK(w.inputs==1); CHECK_FALSE(w.lastState);
    auto old=scope; scope.world=2; CHECK(w.bind(scope,4)); CHECK_FALSE(w.scope==old);
    CHECK(value(std::nullopt)=="unavailable"); CHECK(value(0)=="0");
}
TEST_CASE("crawlprobe input changes and four tick heartbeat preserve transient bit edges") {
    SampleGate gate;
    CHECK(gate.sample("000",1)); CHECK(gate.changed);
    CHECK_FALSE(gate.sample("000",2));
    CHECK(gate.sample("000",4)); CHECK_FALSE(gate.changed);
    CHECK_FALSE(gate.sample("000",4));
    CHECK(gate.sample("100",4)); CHECK(gate.changed);
    CHECK(gate.sample("000",4)); CHECK(gate.changed);
    gate={}; CHECK(gate.sample("000",5));
}
TEST_CASE("crawlprobe limited samples report precise suppressed dropped totals") {
    Rate rate; Window w; w.bind({1,2,3,4,5,0,0,true},1);
    for (unsigned i=0;i<96;++i) CHECK(w.take(false,false,i,1000,rate));
    CHECK_FALSE(w.take(false,false,96,1000,rate));
    CHECK(w.counts.attempted==97); CHECK(w.counts.emitted==96); CHECK(w.counts.suppressed==1);
    w.active=false; CHECK_FALSE(w.take(true,true,97,1001,rate)); CHECK(w.counts.dropped==1);
    CHECK(w.counts.attempted==w.counts.emitted+w.counts.suppressed+w.counts.dropped);
}
