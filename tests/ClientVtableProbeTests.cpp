#include <doctest/doctest.h>
#include <array>
#include <cstdint>
#include <cstring>
#include <vector>

#include "android/ClientVtableProbe.h"
using namespace tacz::android;

namespace {
struct Fixture {
    // All regions use real storage so no fabricated address is dereferenced.
    std::array<std::uintptr_t, 34> table{};
    std::array<std::uintptr_t, 34> second{};
    std::array<std::uintptr_t, 2> typeinfo{};
    char name[32] = "14ClientInstance";
    std::array<unsigned char, 256> code{};
    std::vector<MemoryView::Range> ranges;
    std::uintptr_t update() const { return reinterpret_cast<std::uintptr_t>(code.data()) + 40; }
    explicit Fixture(bool two = false) {
        auto codeBase = reinterpret_cast<std::uintptr_t>(code.data());
        typeinfo[1] = reinterpret_cast<std::uintptr_t>(name);
        auto init = [&](auto& words) {
            words[0] = 0;
            words[1] = reinterpret_cast<std::uintptr_t>(typeinfo.data());
            for (std::size_t i = 0; i < 32; ++i) words[2 + i] = codeBase + i;
            words[2 + kClientUpdateSlot] = update();
        };
        init(table);
        auto add = [&](void const* p, std::size_t size, bool executable = false) {
            auto start = reinterpret_cast<std::uintptr_t>(p);
            ranges.push_back({start, start + size, executable});
        };
        add(table.data(), sizeof(table));
        if (two) { init(second); add(second.data(), sizeof(second)); }
        add(typeinfo.data(), sizeof(typeinfo));
        add(name, sizeof(name));
        add(code.data(), sizeof(code), true);
    }
    MemoryView view() const { return {ranges.data(), ranges.size()}; }
};
}

TEST_CASE("client primary vtable probe anchors update and candidate slots") {
    Fixture f;
    auto const found = probeClientVtables(f.view(), f.update());
    REQUIRE(found.size() == 1);
    CHECK(found[0].addressPoint == reinterpret_cast<std::uintptr_t>(&f.table[2]));
    CHECK(found[0].typeinfo == reinterpret_cast<std::uintptr_t>(f.typeinfo.data()));
    CHECK(found[0].update == f.update());
    CHECK(found[0].slot30 == f.table[32]);
    CHECK(found[0].slot31 == f.table[33]);
}
TEST_CASE("client probe rejects wrong primary header and typeinfo") {
    Fixture f;
    f.table[0] = 1;
    CHECK(probeClientVtables(f.view(), f.update()).empty());
    f.table[0] = 0;
    f.name[0] = 'X';
    CHECK(probeClientVtables(f.view(), f.update()).empty());
    f.name[0] = '1';
    f.typeinfo[1] = 0x1234;
    CHECK(probeClientVtables(f.view(), f.update()).empty());
}
TEST_CASE("client probe refuses unmapped update and non-executable candidate") {
    Fixture f;
    CHECK(probeClientVtables(f.view(), 0x1234).empty());
    f.table[33] = reinterpret_cast<std::uintptr_t>(f.name);
    CHECK(probeClientVtables(f.view(), f.update()).empty());
}
TEST_CASE("client probe refuses truncated vtable and name") {
    Fixture f;
    f.ranges[0].end -= sizeof(std::uintptr_t);
    CHECK(probeClientVtables(f.view(), f.update()).empty());
    f.ranges[0].end += sizeof(std::uintptr_t);
    f.ranges[2].end = f.ranges[2].start + 5;
    CHECK(probeClientVtables(f.view(), f.update()).empty());
}
TEST_CASE("client probe exposes multiple candidates instead of picking one") {
    Fixture f(true);
    CHECK(probeClientVtables(f.view(), f.update()).size() == 2);
}
TEST_CASE("client probe de-duplicates overlapping mappings") {
    Fixture f;
    f.ranges.push_back(f.ranges[0]);
    CHECK(probeClientVtables(f.view(), f.update()).size() == 1);
}

TEST_CASE("live receiver vptr diagnostic compares only the primary pointer") {
    Fixture f;
    auto found = probeClientVtables(f.view(), f.update());
    REQUIRE(found.size() == 1);
    std::uintptr_t receiver[2] = {found[0].addressPoint, 0x1234};
    CHECK(clientVptrMatches(receiver, found[0].addressPoint));
    CHECK_FALSE(clientVptrMatches(receiver, found[0].addressPoint + sizeof(std::uintptr_t)));
    CHECK_FALSE(clientVptrMatches(nullptr, found[0].addressPoint));
    CHECK_FALSE(clientVptrMatches(receiver, 0));
}

TEST_CASE("client accessors require unique signatures agreeing with vtable") {
    Fixture f;
    auto found = probeClientVtables(f.view(), f.update());
    REQUIRE(found.size() == 1);
    std::array<std::uintptr_t, 1> region{found[0].slot30};
    std::array<std::uintptr_t, 1> player{found[0].slot31};
    CHECK(clientAccessorAnchorsAgree(found[0], region, player));
    std::array<std::uintptr_t, 2> duplicate{player[0], player[0] + 4};
    CHECK_FALSE(clientAccessorAnchorsAgree(found[0], region, duplicate));
    CHECK_FALSE(clientAccessorAnchorsAgree(found[0], {}, player));
    player[0]++;
    CHECK_FALSE(clientAccessorAnchorsAgree(found[0], region, player));
}

TEST_CASE("LocalPlayer probe anchors the carried-item signature to primary RTTI") {
    std::array<std::uintptr_t, 81> table{};
    std::array<std::uintptr_t, 2> typeinfo{};
    char name[] = "11LocalPlayer";
    std::array<unsigned char, 256> code{};
    auto base = reinterpret_cast<std::uintptr_t>(code.data());
    typeinfo[1] = reinterpret_cast<std::uintptr_t>(name);
    table[1] = reinterpret_cast<std::uintptr_t>(typeinfo.data());
    for (std::size_t i = 0; i <= kPlayerCarriedItemSlot; ++i) table[i + 2] = base + i;
    auto target = table[2 + kPlayerCarriedItemSlot];
    auto range = [](void const* data, std::size_t size, bool executable = false) {
        auto start = reinterpret_cast<std::uintptr_t>(data);
        return MemoryView::Range{start, start + size, executable};
    };
    std::array ranges{range(table.data(), sizeof(table)), range(typeinfo.data(), sizeof(typeinfo)),
                      range(name, sizeof(name)), range(code.data(), sizeof(code), true)};
    MemoryView view{ranges.data(), ranges.size()};
    auto found = probePlayerVtables(view, target);
    REQUIRE(found.size() == 1);
    CHECK(found[0].addressPoint == reinterpret_cast<std::uintptr_t>(&table[2]));
    CHECK(found[0].carriedItem == target);
    table[0] = 1;
    CHECK(probePlayerVtables(view, target).empty());
    table[0] = 0;
    name[0] = 'X';
    CHECK(probePlayerVtables(view, target).empty());
    name[0] = '1';
    table[80] = reinterpret_cast<std::uintptr_t>(name);
    CHECK(probePlayerVtables(view, target).empty());
    table[80] = target;
    ranges[0].end -= sizeof(std::uintptr_t);
    CHECK(probePlayerVtables(view, target).empty());
}
