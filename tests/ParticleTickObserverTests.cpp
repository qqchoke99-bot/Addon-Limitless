#include <doctest/doctest.h>
#include <stdexcept>
#include "model/ParticleTickObserver.h"

namespace b=tacz::model::particleboundary;
TEST_CASE("particle tick bool pause first clock and exception cannot become normal updates") {
    b::Tracker tracker; tracker.arm(1,2,3,4,100);
    auto first=tracker.enter(b::Kind::Tick,10,20,2,100,false,false);
    CHECK_FALSE(tracker.exit(first,true).normal);
    auto pause=tracker.enter(b::Kind::Tick,10,20,2,101,true,true);
    CHECK_FALSE(tracker.exit(pause,true).normal); // timestamp may still advance
    auto both=tracker.enter(b::Kind::Tick,10,20,2,102,false,true);
    CHECK_FALSE(tracker.exit(both,true).normal);
    auto error=tracker.enter(b::Kind::Tick,10,20,2,103,true,false);
    CHECK_FALSE(tracker.exit(error,false).normal);
    auto tick=tracker.enter(b::Kind::Tick,10,20,2,104,true,false);
    auto result=tracker.exit(tick,true); CHECK(result.normal); CHECK(result.sequence==1);
    CHECK_FALSE(tracker.exit(tick,true).accepted);
    tick=tracker.enter(b::Kind::Tick,10,20,2,105,true,false);
    CHECK(tracker.exit(tick,true).sequence==2);
    auto s=tracker.snapshot(); CHECK(s.counts[0].entered==6); CHECK(s.counts[0].exited==6);
    CHECK(s.counts[0].normal==2); CHECK(s.counts[0].firstClock==2);
    CHECK(s.counts[0].paused==2); CHECK(s.counts[0].errors==1); CHECK(s.active==0);
}
TEST_CASE("particle tick wrapper calls origin exactly once and preserves native exceptions") {
    struct Observation {
        unsigned completions=0; bool returned=false;
        void complete(bool value) noexcept { ++completions; returned=value; }
    } success,failure;
    int calls=0; float argument=0; bool paused=false;
    b::invoke(success,[&] { ++calls; argument=.25f; paused=true; });
    CHECK(calls==1); CHECK(argument==.25f); CHECK(paused);
    CHECK(success.completions==1); CHECK(success.returned);
    CHECK_THROWS_AS(b::invoke(failure,[&] { ++calls; throw std::runtime_error("native"); }),std::runtime_error);
    CHECK(calls==2); CHECK(failure.completions==1); CHECK_FALSE(failure.returned);
}
TEST_CASE("particle boundary overlap distinguishes nesting threads and unrelated engines") {
    b::Tracker t; t.arm(1,7,0,1,0);
    auto tick=t.enter(b::Kind::Tick,100,1,7,0,true,false);
    auto init=t.enter(b::Kind::Initializer,100,1,7,1,false,false,17);
    CHECK(init.overlap); CHECK_FALSE(init.crossThread); CHECK(init.token==17);
    auto render=t.enter(b::Kind::Render,100,2,7,2);
    CHECK(render.overlap); CHECK(render.crossThread);
    auto other=t.enter(b::Kind::Tick,200,2,7,2,true,false);
    CHECK_FALSE(other.overlap);
    CHECK(t.exit(init,true).accepted); CHECK(t.exit(render,true).accepted);
    CHECK(t.exit(other,true).sequence==1); CHECK(t.exit(tick,true).sequence==1);
    // Reverse order also sees an already active render when tick begins.
    render=t.enter(b::Kind::Render,100,2,7,3);
    tick=t.enter(b::Kind::Tick,100,1,7,4,true,false);
    CHECK(tick.crossThread); CHECK(t.exit(tick,true).sequence==2); t.exit(render,true);
}
TEST_CASE("particle boundary scope cancellation expiry and same address reuse never inherit sequence") {
    b::Tracker t; CHECK_FALSE(t.enter(b::Kind::Tick,1,1,1,0));
    t.arm(1,7,0,1,0);
    auto old=t.enter(b::Kind::Tick,100,1,7,0,true,false);
    CHECK_FALSE(t.enter(b::Kind::Tick,100,1,8,1));
    CHECK_FALSE(t.enter(b::Kind::Tick,100,1,0,1));
    CHECK_FALSE(t.enter(b::Kind::Tick,0,1,7,1));
    CHECK_FALSE(t.enter(b::Kind::Tick,100,1,7,b::WindowMs));
    CHECK(t.expired(b::WindowMs));
    auto closed=t.stop(); CHECK(closed.active==1); CHECK_FALSE(t.exit(old,true).accepted);
    t.arm(2,7,0,1,10001); // same world, same fingerprint; new observation epoch
    auto current=t.enter(b::Kind::Tick,100,1,7,10001,true,false);
    CHECK(current.epoch!=old.epoch); CHECK_FALSE(t.exit(old,true).accepted);
    CHECK(t.exit(current,true).sequence==1);
    t.stop(); CHECK_FALSE(t.enter(b::Kind::Tick,100,1,7,10002));
    // Within one epoch reuse is unknowable: API deliberately offers no valid
    // native generation or reclamation predicate, only fingerprint sequences.
}
TEST_CASE("particle boundary memory calls and log pairs remain bounded under flooding") {
    b::Tracker t; t.arm(1,7,0,1,0);
    for (unsigned i=0;i<b::EngineLimit;++i) {
        auto entry=t.enter(b::Kind::Tick,100+i,1,7,0,true,false); REQUIRE(entry); t.exit(entry,true);
    }
    CHECK_FALSE(t.enter(b::Kind::Tick,999,1,7,0,true,false));
    for (unsigned i=b::EngineLimit;i<b::CallLimit;++i) {
        auto entry=t.enter(static_cast<b::Kind>(i%3),100,1,7,i%9999,true,false);
        REQUIRE(entry); t.exit(entry,true);
    }
    CHECK_FALSE(t.enter(b::Kind::Tick,100,1,7,9999,true,false));
    auto s=t.snapshot(); CHECK(s.accepted==b::CallLimit); CHECK(s.pairs<=b::PairLimit); CHECK(s.dropped==2);
    t.arm(2,7,0,1,0);
    for (unsigned i=0;i<b::ActiveLimit;++i) REQUIRE(t.enter(b::Kind::Tick,100,1,7,0,true,false));
    CHECK_FALSE(t.enter(b::Kind::Tick,100,1,7,0,true,false));
    CHECK(t.snapshot().active==b::ActiveLimit);
}
TEST_CASE("particle boundary low frequency sampling reserves bounded enter exit pairs") {
    b::Tracker t; t.arm(1,7,0,1,0);
    unsigned samples=0;
    for (int64_t ms=0;ms<b::WindowMs;ms+=10) {
        for (unsigned kind=0;kind<3;++kind) {
            auto ticket=t.enter(static_cast<b::Kind>(kind),100,1,7,ms,true,false);
            if (ticket.sampled) ++samples;
            REQUIRE(t.exit(ticket,true).accepted);
        }
    }
    CHECK(samples==b::PairLimit); CHECK(t.snapshot().pairs==b::PairLimit);
}
