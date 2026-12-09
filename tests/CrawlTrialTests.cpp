#include <ostream>
#include <doctest/doctest.h>
#include "gun/CrawlTrial.h"
#include <bitset>

using namespace tacz::gun::crawltrial;
namespace {
Scope scope() { return {1,2,3,4,5,0,0,true,true,false}; }
Trial ready(bool hold=false) { Trial t; t.set(true); t.setHold(hold); t.observe(scope()); return t; }
Request send(Trial& t,bool stop=false) { return t.inject(scope(),4,0,stop); }
}
TEST_CASE("crawl trial is inert by default and while disabled") {
    Trial t;
    t.observe(scope()); t.key(true,true);
    CHECK(send(t)==Request::None);
    CHECK(t.revision==0);
    CHECK_FALSE(t.desired);
    std::bitset<66> bits; bits.set(); auto before=bits;
    apply(bits,send(t)); CHECK(bits==before);
    t.set(true); t.observe(scope()); t.key(true,true); t.set(false);
    CHECK(send(t)==Request::None); CHECK_FALSE(t.scope.valid());
}
TEST_CASE("crawl trial single enter and exit consume exactly one packet") {
    auto t=ready(); t.key(true,true);
    CHECK(send(t)==Request::Enter); CHECK(send(t)==Request::None); CHECK(t.desired);
    t.key(false,true); t.key(true,true);
    CHECK(send(t)==Request::Exit); CHECK(send(t)==Request::None); CHECK_FALSE(t.desired);
    CHECK(t.requestSequence==2);
}
TEST_CASE("crawl trial repeated down does not toggle or enqueue stale enters") {
    auto t=ready(); t.key(true,true);
    for (int i=0;i<10;++i) t.key(true,true);
    CHECK(send(t)==Request::Enter); CHECK(t.requestSequence==1);
    t.key(false,true); t.key(true,true); t.key(false,true); t.key(true,true);
    CHECK(send(t)==Request::Enter); CHECK(send(t)==Request::None);
}
TEST_CASE("crawl trial sustained mode ends on explicit exit") {
    auto t=ready(true); t.key(true,true);
    for (int i=0;i<30;++i) CHECK(send(t)==Request::Enter);
    t.key(false,true); t.key(true,true);
    CHECK(send(t)==Request::Exit); CHECK(send(t)==Request::None);
    t.setHold(false); CHECK_FALSE(t.desired); CHECK_FALSE(t.scope.valid());
}
TEST_CASE("crawl trial never swallows native Stop and changes only bits 40 and 41") {
    for (bool hold:{false,true}) {
        auto t=ready(hold); t.key(true,true);
        CHECK(send(t,true)==Request::None); CHECK(t.pending==Request::Enter);
        CHECK(send(t)==Request::Enter);
        std::bitset<66> bits; bits.set(); auto before=bits;
        apply(bits,Request::Enter); CHECK(bits.test(40)); CHECK_FALSE(bits.test(41));
        apply(bits,Request::Exit); CHECK_FALSE(bits.test(40)); CHECK(bits.test(41));
        for (size_t i=0;i<bits.size();++i) if (i!=40 && i!=41) CHECK(bits.test(i)==before.test(i));
    }
}
TEST_CASE("crawl trial rejects foreign sender and subclient without consuming request") {
    auto t=ready(); t.key(true,true);
    CHECK(t.inject(scope(),9,0,false)==Request::None);
    CHECK(t.inject(scope(),4,1,false)==Request::None);
    CHECK(send(t)==Request::Enter);
}
TEST_CASE("crawl trial focus death spectator dimension and world invalidate intentions") {
    for (int event=0;event<9;++event) {
        auto t=ready(true); t.key(true,true); auto next=scope();
        switch(event) {
        case 0: next.gameplay=false; break; case 1: next.alive=false; break;
        case 2: next.spectator=true; break; case 3: ++next.dim; break;
        case 4: ++next.world; break; case 5: ++next.actor; break;
        case 6: ++next.runtime; break; case 7: ++next.client; break; case 8: next={}; break;
        }
        t.observe(next); CHECK_FALSE(t.desired); CHECK(t.pending==Request::None);
        CHECK(t.inject(next,next.sender,next.subId,false)==Request::None);
    }
}
TEST_CASE("crawl trial repeated enable revisions clear pending and reset mode") {
    auto t=ready(true); t.key(true,true); auto revision=t.revision;
    t.set(true); CHECK(t.revision==revision+1); CHECK_FALSE(t.hold);
    CHECK_FALSE(t.desired); CHECK(send(t)==Request::None); CHECK(t.requestSequence==0);
    t.observe(scope()); t.key(true,false); CHECK(send(t)==Request::None);
    t.clear(); CHECK_FALSE(t.scope.valid()); CHECK_FALSE(t.keyDown);
}
