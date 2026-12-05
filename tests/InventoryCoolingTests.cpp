#include <doctest/doctest.h>
#include <array>
#include <cmath>
#include <limits>
#include <string>
#include "gun/HeatRules.h"
#include "pack/GunPackParser.h"

using namespace tacz;
namespace {
pack::GunHeatData coolingData(float cooling = 3.25f) {
    pack::GunHeatData data;
    data.max = 500;
    data.inventoryCoolingPerTick = cooling;
    return data;
}
// Independent, literal translation of ModernKineticGunItem.java:79-90.
void javaInventoryTick(float cooling, float& heat, bool& locked) {
    if (!std::isfinite(cooling) || cooling <= 0) return;
    if (heat > 0) heat = std::max(0.f, heat - cooling);
    if (heat <= 0 && locked) locked = false;
}
}

TEST_CASE("Inventory heat is linear per tick without held cooling delays or elapsed catch-up") {
    auto data = coolingData();
    data.coolingDelay = data.overHeatTime = std::numeric_limits<int64_t>::max();
    data.coolingMultiplier = 0;
    gun::HeatState state{20, true};
    for (int tick = 1; tick <= 6; ++tick) {
        REQUIRE(gun::coolInventoryHeat(data, state, false));
        CHECK(state.amount == 20.f - tick * 3.25f);
        CHECK(state.locked);
    }
    CHECK(gun::coolInventoryHeat(data, state, false));
    CHECK(state.amount == 0);
    CHECK_FALSE(state.locked);
    CHECK_FALSE(gun::coolInventoryHeat(data, state, false));
}

TEST_CASE("Inventory heat unlocks at zero including preexisting zero and negative locked states") {
    auto data = coolingData();
    for (float amount : {0.f, -1.f, 3.25f, 1.f}) {
        gun::HeatState state{amount, true};
        CHECK(gun::coolInventoryHeat(data, state, false));
        CHECK(state.amount == (amount < 0 ? amount : 0));
        CHECK_FALSE(state.locked);
    }
    gun::HeatState state{3.5f, true};
    CHECK(gun::coolInventoryHeat(data, state, false));
    CHECK(state.amount == .25f);
    CHECK(state.locked);
}

TEST_CASE("Inventory Minigun 500 heat 3.25 timeline matches Java at every point through unlock") {
    auto data = coolingData();
    gun::HeatState state{500, true};
    float javaHeat = 500;
    bool javaLocked = true;
    for (int tick = 1; tick <= 160; ++tick) {
        javaInventoryTick(3.25f, javaHeat, javaLocked);
        bool changed = gun::coolInventoryHeat(data, state, false);
        CAPTURE(tick);
        CHECK(state.amount == javaHeat);
        CHECK(state.locked == javaLocked);
        CHECK(state.amount == std::max(0.f, 500.f - tick * 3.25f));
        CHECK(state.locked == (tick < 154));
        CHECK(changed == (tick <= 154));
        if (tick == 1) CHECK(state.amount == 496.75f);
        if (tick == 20) CHECK(state.amount == 435.f);
        if (tick == 100) CHECK(state.amount == 175.f);
        if (tick == 153) CHECK(state.amount == 2.75f);
        if (tick == 154) CHECK(state.amount == 0.f);
    }
    CHECK(154.f / 20.f == doctest::Approx(7.7));
}

TEST_CASE("Inventory invalid cooling preserves heat and lock including zero lock") {
    for (float cooling : {0.f, -1.f, -std::numeric_limits<float>::infinity(),
             std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN()}) {
        auto data = coolingData(cooling);
        for (auto original : {gun::HeatState{500, true}, gun::HeatState{0, true}, gun::HeatState{20, false}}) {
            auto state = original;
            CHECK_FALSE(gun::coolInventoryHeat(data, state, false));
            CHECK(state == original);
        }
    }
}

TEST_CASE("Inventory cooling parser retains Java values and old heat packs default disabled") {
    auto old = pack::parseGunData(pack::parseJsonText(R"({"heat":{"max":500,"per_shot":2}})"));
    REQUIRE(old.heat);
    CHECK(old.heat->inventoryCoolingPerTick == 0);
    gun::HeatState oldState{500, true};
    CHECK_FALSE(gun::coolInventoryHeat(*old.heat, oldState, false));
    CHECK(oldState == gun::HeatState{500, true});
    CHECK_FALSE(pack::parseGunData(pack::parseJsonText("{}")).heat);
    for (auto token : {"null", "0", "-3.25", "3.25", "\"NaN\"", "\"Infinity\"", "\"-Infinity\"", "1e100"}) {
        auto data = pack::parseGunData(pack::parseJsonText(
            std::string("{\"heat\":{\"inventory_cooling_per_tick\":") + token + "}}"));
        REQUIRE(data.heat);
        float value = data.heat->inventoryCoolingPerTick;
        std::string text = token;
        if (text == "\"NaN\"") CHECK(std::isnan(value));
        else if (text == "\"Infinity\"" || text == "1e100") CHECK(value == std::numeric_limits<float>::infinity());
        else if (text == "\"-Infinity\"") CHECK(value == -std::numeric_limits<float>::infinity());
        else CHECK(value == (text == "3.25" ? 3.25f : text == "-3.25" ? -3.25f : 0.f));
        gun::HeatState state{500, true};
        CHECK(gun::coolInventoryHeat(*data.heat, state, false) == (text == "3.25"));
        CHECK(state.amount == (text == "3.25" ? 496.75f : 500.f));
        CHECK(state.locked);
    }
}

TEST_CASE("Inventory current main-hand identity excludes only selected gun and cools offhand") {
    auto data = coolingData();
    std::array<gun::HeatState, 36> slots;
    slots.fill({500, true}); // same GunId / NBT in every slot is still a distinct stack
    gun::HeatState offhand{500, true};
    std::array<int, 36> calls{};
    gun::forEachInventoryCoolingSlot(36, 4, [&](int slot) {
        ++calls[slot];
        gun::coolInventoryHeat(data, slots[slot], false);
    });
    gun::coolInventoryHeat(data, offhand, false);
    for (int slot = 0; slot < 36; ++slot) {
        CHECK(calls[slot] == (slot == 4 ? 0 : 1));
        CHECK(slots[slot].amount == (slot == 4 ? 500.f : 496.75f));
    }
    CHECK(offhand.amount == 496.75f);
    CHECK_FALSE(gun::coolInventoryHeat(data, slots[4], true));
    // Held cooling remains the original total-elapsed rule and is called once.
    data.overHeatTime = 0;
    gun::coolHeat(data, slots[4], 5000, 0);
    CHECK(slots[4].amount == 499.5f);
}

TEST_CASE("Inventory slot switch drop replacement and absent player ticks retain no cooling clock") {
    auto data = coolingData();
    std::array<gun::HeatState, 2> slots{{{500, true}, {500, true}}};
    auto tick = [&](int selected) {
        gun::forEachInventoryCoolingSlot(2, selected, [&](int slot) {
            gun::coolInventoryHeat(data, slots[slot], false);
        });
    };
    tick(0);
    CHECK(slots[0].amount == 500);
    CHECK(slots[1].amount == 496.75f);
    tick(1);
    CHECK(slots[0].amount == 496.75f);
    CHECK(slots[1].amount == 496.75f);
    auto dropped = slots[0];
    slots[0] = {30, false};
    tick(1);
    CHECK(slots[0].amount == 26.75f);
    CHECK(dropped.amount == 496.75f);
    // No calls while dead/offline/in a menu world = no wall-clock catch-up.
    auto saved = slots;
    tick(0); // first tick of rejoin/respawn/new dimension uses current stacks only
    CHECK(slots[0] == saved[0]);
    CHECK(slots[1].amount == saved[1].amount - 3.25f);
}
