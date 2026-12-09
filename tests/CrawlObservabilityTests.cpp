#include <ostream>
#include <doctest/doctest.h>
#include "gun/CrawlObservability.h"
#include "debug/CrawlProbe.h"
#include "CrawlTrialOracle0463.h"
#include <bitset>
#include <random>

using namespace tacz::gun::crawltrial;
namespace d=tacz::gun::crawltrial::diagnostics;
namespace {
Scope valid() { return {1,2,3,4,5,0,0,true,true,false}; }
Trial ready() { Trial t; t.set(true); t.observe(valid()); t.key(true,true); return t; }
}
TEST_CASE("crawl diagnostics lists each invalid identity component") {
    for (int part=0;part<8;++part) {
        auto s=valid(); char const* expected="";
        switch(part) {
        case 0:s.world=0;expected="world";break; case 1:s.actor=0;expected="actor";break;
        case 2:s.client=0;expected="client";break; case 3:s.sender=0;expected="sender";break;
        case 4:s.subId=-1;expected="subId";break; case 5:s.gameplay=false;expected="gameplay";break;
        case 6:s.alive=false;expected="alive";break; case 7:s.spectator=true;expected="spectator";break;
        }
        CHECK(d::invalid(s)==expected); CHECK_FALSE(s.valid());
    }
    CHECK(d::invalid(valid())=="none");
}
TEST_CASE("crawl diagnostics preserves all key gate failures") {
    CHECK((d::Gates{false,0,false,true}.reason()=="none"));
    CHECK((d::Gates{true,3,true,false}.reason()=="conflict,modifiers,textboxFocused,inGameplay"));
}
TEST_CASE("crawl diagnostic skip reasons read pending before observation clears it") {
    auto t=ready(),before=t; auto s=valid(); s.world=0;
    CHECK(d::explain(t,s,4,0,false)==d::Skip::ScopeInvalid);
    s=valid(); ++s.dim; CHECK(d::explain(t,s,4,0,false)==d::Skip::ScopeMismatch);
    s=valid(); CHECK(d::explain(t,s,9,0,false)==d::Skip::Sender);
    CHECK(d::explain(t,s,4,2,false)==d::Skip::SubId);
    CHECK(d::explain(t,s,4,0,true)==d::Skip::NativeStop);
    CHECK(t.pending==before.pending); CHECK(t.scope==before.scope);
    CHECK(t.inject(s,4,0,false)==Request::Enter);
    CHECK(d::explain(t,s,4,0,false)==d::Skip::NoPending);
}
TEST_CASE("crawl diagnostic per second budget reserves summary") {
    d::LogBudget b;
    for (int i=0;i<19;++i) CHECK(b.take(1000));
    CHECK_FALSE(b.take(1999)); CHECK(b.suppressed==1);
    CHECK(b.finish()); CHECK(b.emitted==20); CHECK_FALSE(b.finish());
}
TEST_CASE("crawl diagnostic revision caps at 200 including suppression summary") {
    d::LogBudget b;
    for (int i=0;i<199;++i) CHECK(b.take(i*1000));
    for (int i=0;i<1000;++i) CHECK_FALSE(b.take(300000+i));
    CHECK(b.finish()); CHECK(b.emitted==200); CHECK(b.suppressed==1000);
    b={}; CHECK(b.take(1)); CHECK(b.suppressed==0);
}
TEST_CASE("crawl time window waits for first player and expires at 90 seconds") {
    d::ClockWindow w;
    CHECK_FALSE(w.origin); CHECK(w.remaining(900000)==90000);
    CHECK(w.advance(900000)); CHECK(w.remaining(900001)==89999);
    CHECK(w.advance(989999)); CHECK_FALSE(w.advance(990000));
    CHECK(w.remaining(990001)==0); CHECK_FALSE(w.advance(990001));
}
TEST_CASE("crawl time window is independent of client frame frequency") {
    for (unsigned fps:{20,60,600,1440}) {
        d::ClockWindow w;
        for (unsigned frame=0;frame<fps*90;++frame) CHECK(w.advance(1000+frame*1000/fps));
        CHECK_FALSE(w.advance(91000));
    }
}
TEST_CASE("crawl clock rejects backwards time until a new revision") {
    d::ClockWindow w; CHECK(w.advance(100)); CHECK_FALSE(w.advance(99));
    w={}; CHECK(w.advance(1)); CHECK(w.remaining(1)==90000);
}
TEST_CASE("crawl 90 second probe keeps input and state quotas across identity changes") {
    using namespace tacz::debug::crawlprobe;
    Window w; Rate rate; w.bind({1,2,3,4,5,0,0,true},1);
    for (unsigned i=0;i<StateLines;++i) CHECK(w.take(false,false,i,i*1000,rate));
    CHECK_FALSE(w.take(false,true,StateLines,StateLines*1000,rate));
    w.bind({2,2,3,4,5,0,0,true},2); CHECK(w.states==StateLines);
    CHECK_FALSE(w.take(false,true,StateLines+1,(StateLines+1)*1000,rate));
}
TEST_CASE("crawl diagnostics do not alter 0463 decisions across 100000 random operations") {
    // Frozen, verbatim 0.4.63 implementation from dev@d2701fd, namespace only renamed.
    Trial t; crawl_oracle_0463::Trial old;
    std::mt19937 rng(0x04630464);
    for (unsigned i=0;i<100000;++i) {
        auto s=valid();
        switch(rng()%14) {
        case 0:s.world=0;break;case 1:s.actor=0;break;case 2:s.client=0;break;
        case 3:s.sender=0;break;case 4:s.subId=-1;break;case 5:s.gameplay=false;break;
        case 6:s.alive=false;break;case 7:s.spectator=true;break;case 8:++s.dim;break;
        case 9:++s.runtime;break;case 10:++s.world;break;default:break;
        }
        crawl_oracle_0463::Scope os{s.world,s.actor,s.client,s.sender,s.runtime,s.dim,s.subId,s.gameplay,s.alive,s.spectator};
        bool a=(rng()%2)!=0,b=(rng()%2)!=0;
        switch(rng()%9) {
        case 0:t.set(a);old.set(a);break;
        case 1:t.setHold(a);old.setHold(a);break;
        case 2:t.clear();old.clear();break;
        case 3:t.observe(s);old.observe(os);break;
        case 4:case 5:t.key(a,b);old.key(a,b);break;
        default: {
            uint64_t sender=rng()%5 ? 4 : 9; int sub=rng()%5 ? 0 : 2;
            (void)d::explain(t,s,sender,sub,a); (void)d::invalid(s);
            auto r=t.inject(s,sender,sub,a); auto o=old.inject(os,sender,sub,a);
            CHECK(static_cast<int>(r)==static_cast<int>(o));
            std::bitset<66> bits(rng()); bits.set(41,a); auto oracleBits=bits;
            apply(bits,r); crawl_oracle_0463::apply(oracleBits,o); CHECK(bits==oracleBits);
            break;
        }
        }
        CHECK(t.enabled==old.enabled); CHECK(t.hold==old.hold); CHECK(t.desired==old.desired);
        CHECK(t.keyDown==old.keyDown); CHECK(t.revision==old.revision); CHECK(t.requestSequence==old.requestSequence);
        CHECK(static_cast<int>(t.pending)==static_cast<int>(old.pending));
        CHECK(t.scope.world==old.scope.world); CHECK(t.scope.actor==old.scope.actor);
        CHECK(t.scope.client==old.scope.client); CHECK(t.scope.sender==old.scope.sender);
        CHECK(t.scope.runtime==old.scope.runtime); CHECK(t.scope.dim==old.scope.dim); CHECK(t.scope.subId==old.scope.subId);
        CHECK(t.scope.gameplay==old.scope.gameplay); CHECK(t.scope.alive==old.scope.alive); CHECK(t.scope.spectator==old.scope.spectator);
    }
}
