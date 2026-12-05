#include <doctest/doctest.h>

#include <limits>
#include <string>

#include "model/AmmoBox.h"
#include "model/AmmoStorage.h"

namespace {
namespace as = tacz::model::ammostorage;
namespace ab = tacz::model::ammobox;
} // namespace

TEST_CASE("AmmoStorage capacity math, partial-stack headroom, and tier capacities") {
    CHECK(as::IronCapacityStacks == 216);
    CHECK(as::GoldCapacityStacks == 432);
    CHECK(as::DiamondCapacityStacks == 864);
    CHECK(as::MaxAmmoTypes == 27);

    CHECK(as::AmmoStorageState::stacksFor(0, 64) == 0);
    CHECK(as::AmmoStorageState::stacksFor(1, 64) == 1);
    CHECK(as::AmmoStorageState::stacksFor(64, 64) == 1);
    CHECK(as::AmmoStorageState::stacksFor(65, 64) == 2);
    CHECK(as::AmmoStorageState::stacksFor(1, 0) == 1);

    as::AmmoStorageState state;
    state.capacityStacks = 2; // 2 stacks = 128 items at stackSize=64

    as::AmmoVariantKey const a{"tacz:9mm", ""};
    as::AmmoVariantKey const b{"tacz:556x45", ""};

    CHECK(state.remainingCapacity(a, 64) == 128);
    CHECK(state.insert(a, 10, 64, 1) == 10);
    CHECK(state.usedStacks() == 1);
    // Partial stack still has 54 free slots + 1 empty stack (64) = 118.
    CHECK(state.remainingCapacity(a, 64) == 118);
    // Different type cannot share the partial stack of 'a', so only 1 empty stack = 64.
    CHECK(state.remainingCapacity(b, 64) == 64);

    CHECK(state.insert(b, 64, 64, 2) == 64);
    CHECK(state.usedStacks() == 2);
    CHECK(state.remainingCapacity(b, 64) == 0);
    // 'a' still has 54 items of partial-stack headroom!
    CHECK(state.remainingCapacity(a, 64) == 54);
    CHECK(state.insert(a, 100, 64, 1) == 54);
    CHECK(state.usedStacks() == 2);
    CHECK(state.remainingCapacity(a, 64) == 0);
}

TEST_CASE("AmmoStorage enforces 27 ammo-type limit and differentiates userDataJson") {
    as::AmmoStorageState state;
    state.capacityStacks = as::IronCapacityStacks;

    for (int i = 0; i < as::MaxAmmoTypes; ++i) {
        as::AmmoVariantKey k{"tacz:9mm", "{\"v\":" + std::to_string(i) + "}"};
        CHECK(state.insert(k, 1, 64, i) == 1);
    }
    CHECK(state.usedTypes() == 27);
    CHECK(state.usedStacks() == 27);

    as::AmmoVariantKey const extra{"tacz:762x39", ""};
    CHECK(state.remainingCapacity(extra, 64) == 0);
    CHECK(state.insert(extra, 10, 64, 100) == 0);
    CHECK(state.usedTypes() == 27);

    // Existing variant can still receive more ammo.
    as::AmmoVariantKey const existing{"tacz:9mm", "{\"v\":0}"};
    CHECK(state.remainingCapacity(existing, 64) > 0);
    CHECK(state.insert(existing, 10, 64, 0) == 10);
}

TEST_CASE("AmmoStorage comparator signal scales 0..15 and progress bar classifies fill levels") {
    as::AmmoStorageState state;
    state.capacityStacks = 100;
    CHECK(state.comparatorSignal() == 0);
    CHECK(as::classifyFillLevel(0, 100) == as::FillLevel::Normal);
    CHECK(as::fillColorRgb(0, 100) == as::FillGreenRgb);

    state.insert({"tacz:9mm", ""}, 64, 64, 0); // 1 stack -> 14*1/100 + 1 = 1
    CHECK(state.comparatorSignal() == 1);
    CHECK(as::fillColorRgb(74, 100) == as::FillGreenRgb);
    CHECK(as::classifyFillLevel(75, 100) == as::FillLevel::Warning);
    CHECK(as::fillColorRgb(75, 100) == as::FillAmberRgb);
    CHECK(as::fillColorRgb(99, 100) == as::FillAmberRgb);
    CHECK(as::classifyFillLevel(100, 100) == as::FillLevel::Full);
    CHECK(as::fillColorRgb(100, 100) == as::FillRedRgb);

    state.insert({"tacz:9mm", ""}, 49 * 64, 64, 0); // 50 stacks -> 14*50/100 + 1 = 8
    CHECK(state.comparatorSignal() == 8);

    state.insert({"tacz:9mm", ""}, 50 * 64, 64, 0); // 100 stacks -> 14*100/100 + 1 = 15
    CHECK(state.comparatorSignal() == 15);
}

TEST_CASE("AmmoStorage maintains sort order, monotonic IDs, and extraction") {
    as::AmmoStorageState state;
    state.insert({"tacz:762x39", ""}, 32, 64, 20);
    state.insert({"tacz:9mm", "{\"b\":2}"}, 16, 64, 10);
    state.insert({"tacz:9mm", "{\"a\":1}"}, 24, 64, 10);
    state.insert({"tacz:556x45", ""}, 40, 64, 10);

    REQUIRE(state.entries.size() == 4);
    CHECK(state.entries[0].key.ammoId == "tacz:556x45");
    CHECK(state.entries[1].key.ammoId == "tacz:9mm");
    CHECK(state.entries[1].key.userDataJson == "{\"a\":1}");
    CHECK(state.entries[2].key.ammoId == "tacz:9mm");
    CHECK(state.entries[2].key.userDataJson == "{\"b\":2}");
    CHECK(state.entries[3].key.ammoId == "tacz:762x39");

    int const removedId = state.entries[0].id;
    CHECK(state.extractEntry(removedId, 40) == 40);
    CHECK(state.entries.size() == 3);
    CHECK(state.extractEntry(removedId, 1) == 0);

    // Re-inserting the same key must yield a fresh ID (> previous max ID).
    int const maxBefore = std::max({state.entries[0].id, state.entries[1].id, state.entries[2].id, removedId});
    state.insert({"tacz:556x45", ""}, 5, 64, 10);
    CHECK(state.entries[0].id > maxBefore);

    auto const ext = state.extractByAmmoId("tacz:9mm", 20);
    CHECK(ext.count == 20);
    CHECK(ext.userDataJson == "{\"a\":1}");
    CHECK(state.entries[1].count == 4);
}

TEST_CASE("AmmoStorage formats compact counts matching Java AmmoStorageScreen") {
    CHECK(as::AmmoStorageState::formatCompactCount(0) == "0");
    CHECK(as::AmmoStorageState::formatCompactCount(999) == "999");
    CHECK(as::AmmoStorageState::formatCompactCount(1000) == "1k");
    CHECK(as::AmmoStorageState::formatCompactCount(1099) == "1k");
    CHECK(as::AmmoStorageState::formatCompactCount(1500) == "1.5k");
    CHECK(as::AmmoStorageState::formatCompactCount(9999) == "9.9k");
    CHECK(as::AmmoStorageState::formatCompactCount(10000) == "10k");
    CHECK(as::AmmoStorageState::formatCompactCount(125400) == "125k");
    CHECK(as::AmmoStorageState::formatCompactCount(1'000'000) == "1m");
    CHECK(as::AmmoStorageState::formatCompactCount(1'250'000) == "1.2m");
    CHECK(as::AmmoStorageState::formatCompactCount(10'500'000) == "10m");
    CHECK(as::AmmoStorageState::formatCompactCount(1'000'000'000) == "1b");
    CHECK(as::AmmoStorageState::formatCompactCount(2'500'000'000) == "2.5b");
    CHECK(as::AmmoStorageState::formatCompactCount(12'300'000'000) == "12b");
}

TEST_CASE("AmmoStorage JSON round-trip preserves stock even when over reduced capacity") {
    as::AmmoStorageState state;
    state.capacityStacks = as::DiamondCapacityStacks;
    state.insert({"tacz:9mm", ""}, 500LL * 64LL, 64, 1);
    state.insert({"tacz:12g", "{\"slug\":true}"}, 123, 32, 5);
    int const idToRemove = state.entries[1].id;
    state.extractEntry(idToRemove, 123);
    state.insert({"tacz:45acp", ""}, 90, 64, 2);

    std::string const encoded = as::encodeJson(state);
    auto const        decoded = as::decodeJson(encoded);
    REQUIRE(decoded.has_value());
    CHECK(decoded->capacityStacks == state.capacityStacks);
    CHECK(decoded->entries == state.entries);
    CHECK(decoded->nextEntryId >= state.nextEntryId);

    // Reducing capacity preserves stock but blocks new insertions.
    auto overCap = as::decodeJson(encoded, as::IronCapacityStacks);
    REQUIRE(overCap.has_value());
    CHECK(overCap->usedStacks() == 502);
    CHECK(overCap->remainingCapacity({"tacz:9mm", ""}, 64) == 0);
    CHECK(overCap->insert({"tacz:9mm", ""}, 1, 64, 1) == 0);
    CHECK(overCap->comparatorSignal() == 15);
}

TEST_CASE("AmmoStorage hopper 1-item push/pull, ceiling half-stack, and AmmoBox transfer invariants") {
    as::AmmoStorageState state;
    state.capacityStacks = as::IronCapacityStacks;

    // 1-item hopper pushes preserve sort order & update comparator immediately.
    CHECK(state.insert({"tacz:9mm", ""}, 1, 64, 1) == 1);
    CHECK(state.insert({"tacz:9mm", ""}, 1, 64, 1) == 1);
    CHECK(state.insert({"tacz:9mm", ""}, 1, 64, 1) == 1);
    REQUIRE(state.entries.size() == 1);
    CHECK(state.entries[0].count == 3);
    CHECK(state.comparatorSignal() == 1);

    // Ceiling half-stack formula: maxOneStack / 2 + maxOneStack % 2
    auto ceilingHalf = [](int64_t n) { return n / 2 + n % 2; };
    CHECK(ceilingHalf(1) == 1);
    CHECK(ceilingHalf(2) == 1);
    CHECK(ceilingHalf(3) == 2);
    CHECK(ceilingHalf(63) == 32);
    CHECK(ceilingHalf(64) == 32);

    // 1-item hopper pull decrements entry and removes it at 0.
    int const entryId = state.entries[0].id;
    CHECK(state.extractEntry(entryId, 1) == 1);
    CHECK(state.entries[0].count == 2);
    CHECK(state.extractEntry(entryId, ceilingHalf(state.entries[0].count)) == 1);
    CHECK(state.extractEntry(entryId, 1) == 1);
    CHECK(state.entries.empty());
    CHECK(state.comparatorSignal() == 0);

    // AmmoBox fill & unload interoperability with AmmoStorage.
    state.insert({"tacz:556x45", ""}, 100, 64, 2);
    ab::AmmoBoxState box;
    box.ammoId    = "tacz:556x45";
    box.ammoCount = 150;
    box.level     = ab::IronLevel; // maxCapacity(64, 0) = 192 -> need 42

    int32_t const need = std::max<int32_t>(0, ab::maxCapacity(64, box.level) - box.ammoCount);
    CHECK(need == 42);
    auto const pulled = state.extractByAmmoId(box.ammoId, need);
    CHECK(pulled.count == 42);
    box.ammoCount += static_cast<int32_t>(pulled.count);
    CHECK(box.ammoCount == 192);
    CHECK(state.entries[0].count == 58);

    // Sneak-unload returns box contents to storage and empties box.
    int64_t const unloaded = state.insert({box.ammoId, ""}, box.ammoCount, 64, 2);
    CHECK(unloaded == 192);
    box.ammoCount -= static_cast<int32_t>(unloaded);
    if (box.ammoCount <= 0) {
        box.ammoId.clear();
    }
    CHECK(box.ammoCount == 0);
    CHECK(box.ammoId.empty());
    CHECK(state.entries[0].count == 250);
}
