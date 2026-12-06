#include <doctest/doctest.h>
#include "gun/ReloadFeedPlan.h"

using namespace tacz;
TEST_CASE("reload feed plan limits reserve and chambers only on empty closed-bolt reload") {
    gun::ReloadFeedRequest r{{pack::ItemKind::Gun, {"tacz", "test"}}, {0, false}, 10,
                              pack::Bolt::ClosedBolt, pack::FeedType::Magazine, true, false};
    auto plan = gun::planReloadFeed(r, 3);
    REQUIRE(plan);
    CHECK(plan->reserveConsumed == 3);
    CHECK(plan->after.magazine == 2);
    CHECK(plan->after.barrel);
    plan = gun::planReloadFeed(r, 0);
    REQUIRE(plan);
    CHECK(plan->after.magazine == 0);
    CHECK_FALSE(plan->after.barrel);
    r.before = {4, true}; r.empty = false;
    plan = gun::planReloadFeed(r, 2);
    REQUIRE(plan);
    CHECK(plan->reserveConsumed == 2);
    CHECK(plan->after.magazine == 6);
    CHECK(plan->after.barrel);
}
TEST_CASE("reload feed plan handles fuel and infinite reserves without overconsumption") {
    gun::ReloadFeedRequest r{{pack::ItemKind::Gun, {"tacz", "test"}}, {0, false}, 10,
                              pack::Bolt::OpenBolt, pack::FeedType::Fuel, true, false};
    auto plan = gun::planReloadFeed(r, 1);
    REQUIRE(plan);
    CHECK(plan->reserveConsumed == 1);
    CHECK(plan->after.magazine == 10);
    CHECK_FALSE(plan->after.barrel);
    r.infinite = true;
    plan = gun::planReloadFeed(r, 0);
    REQUIRE(plan);
    CHECK(plan->after.magazine == 10);
    CHECK(plan->reserveConsumed == 0);
    r.capacity = -1;
    CHECK_FALSE(gun::planReloadFeed(r, 1));
    r.capacity = 10;
    CHECK_FALSE(gun::planReloadFeed(r, -1));
}
