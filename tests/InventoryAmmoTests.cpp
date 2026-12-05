#include <doctest/doctest.h>
#include <limits>
#include <vector>
#include "gun/InventoryAmmoRules.h"
#include "lua/GunLogic.h"
#include "model/GunHud.h"

using namespace tacz;

TEST_CASE("Inventory ammo sums matching IDs and drains native slot order across stacks") {
    struct Slot { std::string id; int count; };
    std::vector<Slot> slots{{"a", 2}, {"b", 40}, {"a", 0}, {"a", 60}, {"a", 7}};
    std::vector<std::pair<int,int>> removed;
    auto read = [&](int i) { return slots[i].id == "a" ? slots[i].count : 0; };
    auto remove = [&](int i, int n) { removed.emplace_back(i,n); slots[i].count -= n; };
    CHECK(gun::countInventoryAmmo(int(slots.size()), read) == 69);
    CHECK(gun::extractInventoryAmmo(int(slots.size()), 64, read, remove) == 64);
    CHECK(removed == std::vector<std::pair<int,int>>{{0,2},{3,60},{4,2}});
    CHECK(slots[1].count == 40);
    CHECK(gun::countInventoryAmmo(int(slots.size()), read) == 5);
    CHECK(gun::extractInventoryAmmo(int(slots.size()), 10, read, remove) == 5);
    CHECK(gun::extractInventoryAmmo(int(slots.size()), 1, read, remove) == 0);
    CHECK(gun::extractInventoryAmmo(int(slots.size()), -1, read, remove) == 0);
    CHECK(gun::countInventoryAmmo(0, read) == 0);
    CHECK(gun::countInventoryAmmo(2, [](int) { return std::numeric_limits<int>::max(); }) == std::numeric_limits<int>::max());
}

TEST_CASE("Dummy reserve overrides real ammo including zero and creative bypass preserves it") {
    CHECK(gun::reserveAmmoCount(true, {}, 37) == 37);
    CHECK(gun::reserveAmmoCount(true, 4, 37) == 4);
    CHECK(gun::reserveAmmoCount(true, 0, 37) == 0);
    CHECK(gun::reserveAmmoCount(true, -4, 37) == 0);
    CHECK(gun::reserveAmmoCount(false, 0, 0) == 9999);
    int dummy = 5;
    CHECK(gun::extractDummyAmmo(dummy, 2) == 2); CHECK(dummy == 3);
    CHECK(gun::extractDummyAmmo(dummy, 7) == 3); CHECK(dummy == 0);
    CHECK(gun::extractDummyAmmo(dummy, 1) == 0);
    dummy = 12; CHECK(gun::extractDummyAmmo(dummy, 1, 7) == 1); CHECK(dummy == 7);
    pack::GunData data; data.reload.type = pack::FeedType::Inventory;
    lua::ScriptApi api; api.data = &data; api.needCheckAmmo = false;
    api.extractAmmo = [&](int n) { return gun::extractDummyAmmo(dummy, n); };
    CHECK(api.consumeAmmoFromPlayer(1) == 1); CHECK(dummy == 7);
    CHECK(api.consumeAmmoFromPlayer(-1) == 0);
}

TEST_CASE("Open inventory bolt ignores fake magazine and raw chamber and consumes once per round") {
    gun::GunAmmo ammo{999, true}; int reserve = 2, used = 0;
    auto consume = [&](int n) { ++used; return gun::extractDummyAmmo(reserve,n); };
    CHECK(gun::prepareInventoryShot(pack::Bolt::OpenBolt, ammo, true, consume) == gun::ShotCheck::Ok);
    CHECK(used == 0);
    CHECK(gun::reduceInventoryAmmoOnce(pack::Bolt::OpenBolt, ammo, reserve > 0, consume));
    CHECK(gun::reduceInventoryAmmoOnce(pack::Bolt::OpenBolt, ammo, reserve > 0, consume));
    CHECK_FALSE(gun::reduceInventoryAmmoOnce(pack::Bolt::OpenBolt, ammo, reserve > 0, consume));
    CHECK(used == 2); CHECK(ammo.magazine == 999); CHECK(ammo.barrel);
    CHECK(gun::prepareInventoryShot(pack::Bolt::OpenBolt, ammo, false, consume) == gun::ShotCheck::NoAmmo);
}

TEST_CASE("Closed inventory bolt chambers first refills from reserve and fires last chamber") {
    gun::GunAmmo ammo{999, false}; int reserve = 2;
    auto consume = [&](int n) { return gun::extractDummyAmmo(reserve,n); };
    CHECK(gun::prepareInventoryShot(pack::Bolt::ClosedBolt, ammo, true, consume) == gun::ShotCheck::Ok);
    CHECK(reserve == 1); CHECK(ammo.barrel);
    CHECK(gun::reduceInventoryAmmoOnce(pack::Bolt::ClosedBolt, ammo, reserve > 0, consume));
    CHECK(reserve == 0); CHECK(ammo.barrel);
    CHECK(gun::prepareInventoryShot(pack::Bolt::ClosedBolt, ammo, false, consume) == gun::ShotCheck::Ok);
    CHECK(gun::reduceInventoryAmmoOnce(pack::Bolt::ClosedBolt, ammo, false, consume));
    CHECK_FALSE(ammo.barrel); CHECK(ammo.magazine == 999);
    CHECK(gun::prepareInventoryShot(pack::Bolt::ClosedBolt, ammo, false, consume) == gun::ShotCheck::NoAmmo);
}

TEST_CASE("Manual inventory bolt needs chamber then feeds reserve only during bolt") {
    pack::GunData data; data.bolt = pack::Bolt::ManualAction; data.reload.type = pack::FeedType::Inventory;
    data.boltActionTime = 0; data.boltFeedTime = 0;
    lua::ScriptApi api; api.data = &data; api.ammo = {999,false};
    int reserve = 1;
    api.inventoryHasAmmo = [&] { return reserve > 0; };
    api.extractAmmo = [&](int n) { return gun::extractDummyAmmo(reserve,n); };
    CHECK(gun::prepareInventoryShot(api.bolt(), api.ammo, true, api.extractAmmo) == gun::ShotCheck::NeedBolt);
    CHECK_FALSE(api.reduceAmmoOnce()); CHECK(reserve == 1);
    CHECK_FALSE(lua::defaultTickBolt(api)); CHECK(api.ammo.barrel); CHECK(reserve == 0);
    CHECK(api.reduceAmmoOnce()); CHECK_FALSE(api.ammo.barrel);
    CHECK_FALSE(api.reduceAmmoOnce()); CHECK(api.ammo.magazine == 999);
}

TEST_CASE("Inventory HUD uses reserve plus effective chamber and hides reserve column") {
    CHECK(model::hud::currentAmmo(12,true,pack::Bolt::OpenBolt) == 12);
    CHECK(model::hud::currentAmmo(12,true,pack::Bolt::ClosedBolt) == 13);
    CHECK(model::hud::currentAmmo(9999,true,pack::Bolt::ClosedBolt) == 9999);
    CHECK(model::hud::reserveText(12,false,false,true).empty());
}
