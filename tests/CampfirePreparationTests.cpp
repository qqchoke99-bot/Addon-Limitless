#include <doctest/doctest.h>
#include "model/CampfireTrail.h"
#include "model/FirstSegment.h"

namespace c=tacz::model::campfiretrail;
namespace f=tacz::model::firstsegment;
namespace {
c::PreparationScope scope() { return {1,2,3,4,0}; }
}
TEST_CASE("campfire preparation is once per owning scope and consumes no particle budget") {
    c::Preparation preparation; c::Budget budget;
    CHECK_FALSE(preparation.ready());
    CHECK_FALSE(preparation.begin({},true));
    CHECK_FALSE(preparation.begin(scope(),false));
    auto ticket=preparation.begin(scope()); REQUIRE(ticket);
    CHECK_FALSE(preparation.begin(scope())); // no duplicate/reentrant work
    CHECK_FALSE(preparation.ready()); CHECK(budget.size()==0);
    REQUIRE(preparation.finish(*ticket,scope(),true));
    CHECK(preparation.ready()); CHECK_FALSE(preparation.failed());
    for (int i=0;i<100;++i) CHECK_FALSE(preparation.begin(scope()));
    CHECK_FALSE(preparation.finish(*ticket,scope(),true));
    // Preparation never allocates a request token; first real reserve is still 1.
    CHECK(budget.reserve(1,1000,99)==1);
}
TEST_CASE("campfire preparation clear rejects stale success and failure and preserves reload exclusion") {
    for (bool staleSuccess:{false,true}) {
        c::Preparation p; auto old=p.begin(scope()); REQUIRE(old);
        p.clear(); auto current=p.begin(scope()); REQUIRE(current); CHECK(*current>*old);
        CHECK_FALSE(p.finish(*old,scope(),staleSuccess));
        CHECK_FALSE(p.ready()); CHECK_FALSE(p.failed());
        CHECK(p.finish(*current,scope(),true)); CHECK(p.ready());
        p.reload(true); CHECK(p.reloading()); CHECK_FALSE(p.ready());
        p.clear(); CHECK(p.reloading()); // ammo clear inside existing reload hook
        CHECK_FALSE(p.begin(scope()));
        p.reload(false); CHECK_FALSE(p.reloading());
        auto after=p.begin(scope()); REQUIRE(after);
        CHECK(p.finish(*after,scope(),true)); CHECK(p.ready());
    }
}
TEST_CASE("campfire preparation reload invalidates in-flight completion and failure latches until reset") {
    c::Preparation p; auto first=p.begin(scope()); REQUIRE(first);
    p.reload(true); CHECK_FALSE(p.finish(*first,scope(),true));
    p.reload(false); CHECK_FALSE(p.finish(*first,scope(),false));
    auto ticket=p.begin(scope()); REQUIRE(ticket);
    REQUIRE(p.finish(*ticket,scope(),false)); CHECK(p.failed()); CHECK_FALSE(p.ready());
    CHECK_FALSE(p.begin(scope())); // fail/fallback, no repeated per-tick work
    p.clear(); ticket=p.begin(scope()); REQUIRE(ticket);
    CHECK(p.finish(*ticket,scope(),true)); CHECK(p.ready());
}
TEST_CASE("campfire preparation publication requires matching world pack client level and dimension") {
    for (int field=0;field<5;++field) {
        c::Preparation p; auto ticket=p.begin(scope()); REQUIRE(ticket); auto changed=scope();
        if (field==0) ++changed.world;
        if (field==1) ++changed.pack;
        if (field==2) ++changed.client;
        if (field==3) ++changed.level;
        if (field==4) ++changed.dimension;
        CHECK_FALSE(p.finish(*ticket,changed,true)); CHECK_FALSE(p.ready());
        auto next=p.begin(changed); REQUIRE(next); CHECK(*next>*ticket);
        CHECK(p.finish(*next,changed,true)); CHECK(p.ready());
        next=p.begin(scope()); REQUIRE(next); CHECK_FALSE(p.ready());
        CHECK(p.finish(*next,scope(),true));
    }
}
TEST_CASE("campfire cold preparation precedes capture without resetting the strict replay deadline") {
    c::Preparation p; int64_t now=1000; unsigned resources=0,maps=0;
    auto tick=[&] {
        if (auto ticket=p.begin(scope())) {
            ++resources; now+=25; ++maps; now+=75; // cold work may take the full window
            REQUIRE(p.finish(*ticket,scope(),true));
        }
    };
    tick(); CHECK(now==1100); CHECK(p.ready());
    f::Entry entry; entry.identity={1,2,1,4,0,5}; entry.captureTick=10;
    entry.captureMs=now; entry.life=100; entry.candidates.push_back({{}, {}});
    f::Machine cache; REQUIRE(cache.capture(entry,true,true,true,false));
    now+=50; tick(); CHECK(resources==1); CHECK(maps==1);
    CHECK(cache.replay(1,entry.identity,11,now,1,true,false).replay);
    // Cold preparation is not a permit to extend/rebase a captured deadline.
    for (int delay:{100,101}) {
        f::Machine test; REQUIRE(test.capture(entry,true,true,true,false));
        CHECK(test.replay(1,entry.identity,11,entry.captureMs+delay,1,true,false).replay==(delay==100));
    }
}
