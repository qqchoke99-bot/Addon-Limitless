#include <doctest/doctest.h>
#include <array>
#include <cstring>
#include <limits>
#include "android/VtableTable.h"
using namespace tacz::android;

namespace {
struct Fixture {
    std::array<std::uintptr_t, 8> words{};
    MemoryView::Range range{};
    Fixture() {
        auto base = reinterpret_cast<std::uintptr_t>(words.data());
        words[1] = base + 7 * sizeof(std::uintptr_t); // typeinfo
        words[2] = base; words[3] = base + sizeof(std::uintptr_t);
        range = {base, base + sizeof(words), true};
    }
    MemoryView view() const { return {&range, 1}; }
    PlainVtableSpec spec() const {
        return {reinterpret_cast<std::uintptr_t>(&words[1]), words[1], 8};
    }
};
}
TEST_CASE("plain table slots begin after the typeinfo word") {
    Fixture f;
    auto table = readPlainVtable(f.spec(), f.view());
    REQUIRE(table.valid());
    CHECK(table.slots.size() == 2);
    CHECK(table.addressPoint == reinterpret_cast<std::uintptr_t>(&f.words[2]));
    CHECK(slotAddress(table, 0) == f.words[2]);
    CHECK(slotAddress(table, 1) == f.words[3]);
    CHECK(slotAddress(table, 2) == 0);
}
TEST_CASE("plain table rejects incorrect typeinfo and nonprimary headers") {
    Fixture f;
    auto spec = f.spec(); spec.typeinfo++;
    CHECK_FALSE(readPlainVtable(spec, f.view()).valid());
    f.words[0] = static_cast<std::uintptr_t>(-48);
    CHECK_FALSE(readPlainVtable(f.spec(), f.view()).valid());
}
TEST_CASE("plain table rejects unreadable anchor and nonexecutable slots") {
    Fixture f;
    CHECK_FALSE(readPlainVtable(f.spec(), MemoryView{}).valid());
    f.words[2] = 0xdead;
    CHECK_FALSE(readPlainVtable(f.spec(), f.view()).valid());
}
TEST_CASE("memory view refuses overflow and honors bounds") {
    Fixture f;
    CHECK(f.view().readable(f.range.start, sizeof(f.words)));
    CHECK_FALSE(f.view().readable(f.range.start, sizeof(f.words) + 1));
    CHECK_FALSE(f.view().readable(std::numeric_limits<std::uintptr_t>::max() - 1, 8));
}
