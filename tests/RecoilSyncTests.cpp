#include <doctest/doctest.h>
#include "debug/RecoilSync.h"

namespace d=tacz::debug::recoilsync;
namespace {
constexpr d::Scope a{1,11,0,true}, b{1,22,0,true};
}
TEST_CASE("recoil sync first push arms a bounded window and players stay independent") {
    d::State s; s.reset(true,7);
    CHECK(s.current(1,a,10)==nullptr);
    auto w=s.arm(1,a,10); REQUIRE(w);
    CHECK(w->start==10); CHECK(w->shot==1); CHECK(w->revision==7);
    REQUIRE(s.arm(2,b,12));
    CHECK(s.current(1,a,12)->shot==1);
    CHECK(s.current(2,b,12)->shot==2);
    REQUIRE(s.arm(1,a,15)); CHECK(s.current(1,a,15)->start==10);
    for (unsigned i=2;i<d::State::Pushes;++i) REQUIRE(s.arm(1,a,15));
    CHECK(s.arm(1,a,15)==nullptr);
    CHECK(s.arm(1,a,500)==nullptr); // lifetime quota requires explicit rearm
    CHECK(s.arm(2,b,16)!=nullptr);
}
TEST_CASE("recoil sync packet limits count observed packets and retain suppression evidence") {
    d::State s; s.reset(true,1); auto w=s.arm(1,a,0); REQUIRE(w);
    for (unsigned i=0;i<256;++i) CHECK(s.take(*w,d::Kind::Motion,1,i*1000));
    CHECK_FALSE(s.take(*w,d::Kind::Motion,1,300000));
    CHECK(w->counts[0]==257); CHECK(w->lines[0]==256); CHECK(w->suppressed==1);
    CHECK(s.take(*w,d::Kind::Inventory,1,301000));
    CHECK(w->counts[3]==1);
    CHECK(s.take(*w,d::Kind::Correct,1,302000));
    CHECK(s.take(*w,d::Kind::Move,1,303000));
}
TEST_CASE("recoil sync expiration revision scope and disabled paths invalidate old samples") {
    d::State s; s.reset(true,1); REQUIRE(s.arm(1,a,100));
    CHECK(s.current(1,a,499)); CHECK_FALSE(s.current(1,a,500));
    CHECK_FALSE(s.current(1,b,101)); CHECK_FALSE(s.current(1,a,99));
    auto stale=s.players.at(1).window;
    s.reset(true,2); CHECK(s.players.empty()); CHECK_FALSE(s.take(stale,d::Kind::Motion,101,0));
    REQUIRE(s.arm(1,a,200)); s.reset(false,3);
    CHECK(s.players.empty()); CHECK_FALSE(s.arm(1,a,201)); CHECK_FALSE(s.current(1,a,201));
    // Runtime adapters use this exact atomic guard before mutex/native work.
    d::enabled=false; unsigned observed=0;
    auto adapter=[&] { if (!d::enabled.load(std::memory_order_relaxed)) return; ++observed; };
    adapter(); CHECK(observed==0); CHECK_FALSE(d::enabled.load());
}
TEST_CASE("recoil sync auth samples once per tick and global limiter is bounded") {
    d::State s; s.reset(true,1); auto w=s.arm(1,a,0); REQUIRE(w);
    CHECK(s.take(*w,d::Kind::Auth,0,0)); CHECK_FALSE(s.take(*w,d::Kind::Auth,0,0));
    for (unsigned i=1;i<128;++i) CHECK(s.take(*w,d::Kind::Auth,i,0));
    CHECK_FALSE(s.take(*w,d::Kind::Auth,128,0));
    CHECK(w->suppressed==1); CHECK(w->counts[4]==129);
    CHECK(s.take(*w,d::Kind::Auth,129,1000));
    CHECK_FALSE(s.take(*w,d::Kind::Auth,400,2000));
    d::Queue<unsigned,2> q; q.push(1); q.push(2); q.push(3);
    CHECK(q.entries.size()==2); CHECK(q.dropped==1); CHECK(q.entries.front()==1);
}
TEST_CASE("recoil sync new window renews line caps without renewing push allowance") {
    d::State s; s.reset(true,1);
    auto first=s.arm(1,a,5); REQUIRE(first);
    CHECK(s.take(*first,d::Kind::Motion,5,0));
    CHECK(s.take(*first,d::Kind::Inventory,5,0));
    auto old=*first;
    CHECK_FALSE(s.current(1,a,405));
    auto second=s.arm(1,a,405); REQUIRE(second);
    CHECK(second->start==405); CHECK(second->shot==2);
    CHECK(second->counts[0]==0); CHECK(second->counts[3]==0);
    CHECK(s.players.at(1).pushes==2);
    d::Queue<d::Window,2> summaries; summaries.push(old);
    CHECK(summaries.entries.front().counts[0]==1);
    CHECK(summaries.entries.front().counts[3]==1);
    for (int64_t i=2;i<=64;++i) REQUIRE(s.arm(i,{1,uint64_t(i+100),0,true},405));
    CHECK_FALSE(s.arm(65,b,405)); CHECK(s.players.size()==64);
}
TEST_CASE("recoil sync existing send hook has two references including failure retry") {
    d::SendOwners owners; unsigned installs=0,removes=0;
    auto install=[&] { ++installs; return true; }; auto remove=[&] { ++removes; };
    CHECK_FALSE(owners.set(false,true,[] { return false; },remove));
    CHECK(owners.references()==0); CHECK_FALSE(owners.installed);
    CHECK(owners.set(false,true,install,remove)); CHECK(owners.set(false,true,install,remove));
    CHECK(owners.set(true,true,install,remove)); CHECK(installs==1); CHECK(owners.references()==2);
    CHECK(owners.set(false,false,install,remove)); CHECK(removes==0); CHECK(owners.installed);
    CHECK(owners.set(true,false,install,remove)); CHECK(removes==1); CHECK_FALSE(owners.installed);
    CHECK(owners.set(true,true,install,remove)); CHECK(owners.set(false,true,install,remove));
    CHECK(owners.set(true,false,install,remove)); CHECK(removes==1);
    CHECK(owners.set(false,false,install,remove)); CHECK(removes==2);
}
TEST_CASE("recoil sync client zero-displacement heartbeat cadence and finite budget") {
    d::ClientBudget c; c.set(true); c.bind(a);
    for (unsigned i=1;i<=16000;++i) CHECK(c.sample(i*1000)==(i%4==0));
    CHECK(c.remaining==0);
    for (unsigned i=0;i<100;++i) CHECK_FALSE(c.sample(17000000+i));
    c.set(false); CHECK(c.remaining==0); auto frame=c.frame;
    CHECK_FALSE(c.sample(0)); CHECK(c.frame==frame);
}
TEST_CASE("recoil sync client world life revisions reset budget and rate suppression") {
    d::ClientBudget c; c.set(true); c.bind(a);
    for (unsigned i=0;i<132;++i) c.sample(0);
    CHECK(c.remaining==4000-32); CHECK(c.suppressed==1);
    auto life=c.life; CHECK_FALSE(c.bind(a)); CHECK(c.life==life);
    CHECK(c.bind({1,11,0,false})); CHECK_FALSE(c.sample(2000));
    CHECK(c.bind(a)); CHECK(c.remaining==4000); CHECK(c.life==life+2);
    CHECK(c.bind({2,11,1,true})); CHECK(c.remaining==4000); CHECK(c.frame==0);
    c.bind({}); CHECK_FALSE(c.sample(2000));
    auto revision=c.revision; c.set(true); CHECK(c.revision==revision+1);
    c.set(false); CHECK(c.revision==revision+2); CHECK(c.remaining==0);
}
