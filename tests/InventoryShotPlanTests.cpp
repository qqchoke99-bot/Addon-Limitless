#include <doctest/doctest.h>
#include "gun/InventoryShotPlan.h"
using namespace tacz;

TEST_CASE("inventory shot plans use reserve, never the gun magazine") {
    gun::InventoryShotRequest r{{pack::ItemKind::Gun, {"tacz", "test"}}, {999, true},
                                  pack::Bolt::OpenBolt, true};
    auto plan = gun::planInventoryShot(r, 2);
    REQUIRE(plan);
    CHECK(plan->check == gun::ShotCheck::Ok);
    CHECK(plan->reserveConsumed == 1);
    CHECK(plan->after.magazine == 999);
    CHECK(plan->after.barrel);
    plan = gun::planInventoryShot(r, 0);
    REQUIRE(plan);
    CHECK(plan->check == gun::ShotCheck::NoAmmo);
    CHECK(plan->reserveConsumed == 0);
    CHECK(plan->after == r.before);
    CHECK_FALSE(gun::planInventoryShot(r, -1));
}

TEST_CASE("inventory closed bolt chambers and fires with partial reserve") {
    gun::InventoryShotRequest r{{pack::ItemKind::Gun, {"tacz", "test"}}, {42, false},
                                  pack::Bolt::ClosedBolt, true};
    auto p = gun::planInventoryShot(r, 2);
    REQUIRE(p); CHECK(p->check == gun::ShotCheck::Ok);
    CHECK(p->reserveConsumed == 2); CHECK(p->after.barrel); CHECK(p->after.magazine == 42);
    p = gun::planInventoryShot(r, 1);
    REQUIRE(p); CHECK(p->check == gun::ShotCheck::Ok);
    CHECK(p->reserveConsumed == 1); CHECK_FALSE(p->after.barrel);
    r.before.barrel = true;
    p = gun::planInventoryShot(r, 0);
    REQUIRE(p); CHECK(p->check == gun::ShotCheck::Ok);
    CHECK(p->reserveConsumed == 0); CHECK_FALSE(p->after.barrel);
}

TEST_CASE("inventory manual bolt and burst follow-up honor chamber state") {
    gun::InventoryShotRequest r{{pack::ItemKind::Gun, {"tacz", "test"}}, {42, false},
                                  pack::Bolt::ManualAction, true};
    auto p = gun::planInventoryShot(r, 2);
    REQUIRE(p); CHECK(p->check == gun::ShotCheck::NeedBolt);
    CHECK(p->reserveConsumed == 0); CHECK(p->after == r.before);
    r.before.barrel = true; r.firstRound = false;
    p = gun::planInventoryShot(r, 2);
    REQUIRE(p); CHECK(p->check == gun::ShotCheck::Ok);
    CHECK(p->reserveConsumed == 0); CHECK_FALSE(p->after.barrel);
    r.before.barrel = false;
    p = gun::planInventoryShot(r, 2);
    REQUIRE(p); CHECK(p->check == gun::ShotCheck::NoAmmo);
}

TEST_CASE("inventory plans match shared ammo rules across bolt and reserve states") {
    for (auto bolt : {pack::Bolt::OpenBolt, pack::Bolt::ClosedBolt, pack::Bolt::ManualAction})
        for (bool chamber : {false, true}) for (bool first : {false, true})
            for (int reserve = 0; reserve < 5; ++reserve) {
                gun::InventoryShotRequest r{{pack::ItemKind::Gun, {"tacz", "test"}}, {13, chamber}, bolt, first};
                auto ammo = r.before;
                int available = reserve;
                auto consume = [&](int n) { auto used = std::min(n, available); available -= used; return used; };
                auto check = first ? gun::prepareInventoryShot(bolt, ammo, available > 0, consume)
                                   : gun::ShotCheck::Ok;
                if (check == gun::ShotCheck::Ok && !gun::reduceInventoryAmmoOnce(bolt, ammo, available > 0, consume))
                    check = gun::ShotCheck::NoAmmo;
                auto plan = gun::planInventoryShot(r, reserve);
                REQUIRE(plan);
                CHECK(plan->check == check);
                if (check == gun::ShotCheck::Ok) {
                    CHECK(plan->after == ammo);
                    CHECK(plan->reserveConsumed == reserve - available);
                } else {
                    CHECK(plan->after == r.before);
                    CHECK(plan->reserveConsumed == 0);
                }
            }
    gun::InventoryShotRequest invalid{{pack::ItemKind::Gun, {"tacz", "test"}}, {0, false},
                                      static_cast<pack::Bolt>(99), true};
    CHECK_FALSE(gun::planInventoryShot(invalid, 2));
}
