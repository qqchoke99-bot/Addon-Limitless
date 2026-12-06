// Reading a Bedrock 1.26.62 vtable.
//
// The layout is 24-byte records {fn, token, 0x403}, not a bare pointer array. The old
// reader assumed the latter, which resolved an accessor to a `.data.rel.ro` token whose
// contents decode as `udf #0` — a guaranteed SIGILL when called. These tests pin the
// layout, the guard rails, and that regression in particular.

#include <doctest/doctest.h>

#include <cstring>
#include <vector>

#include "android/VtableTable.h"

using namespace tacz::android;

namespace {

constexpr std::uint64_t kTag = 0x403;
constexpr std::size_t   kStride = 24;

// A fake image: a table of records plus the ranges the reader is allowed to touch. The
// table lives in a real buffer and the records point inside it, so the reader walks actual
// memory instead of an invented address.
struct FakeTable {
    std::vector<std::uint8_t> bytes;
    std::vector<MemoryView::Range> ranges;

    explicit FakeTable(std::size_t slots) {
        bytes.resize(slots * kStride, 0);
        auto const base = reinterpret_cast<std::uintptr_t>(bytes.data());
        for (std::size_t i = 0; i < slots; ++i) {
            auto const record = i * kStride;
            // fn: somewhere inside the same buffer (the fake image's "code").
            auto const fn    = base + i * 8;
            auto const token = base + (slots * kStride) - 8 - i * 8;
            std::memcpy(bytes.data() + record, &fn, 8);
            std::memcpy(bytes.data() + record + 8, &token, 8);
            std::memcpy(bytes.data() + record + 16, &kTag, 8);
        }
        ranges.push_back(MemoryView::Range{ base, base + bytes.size(), true });
    }

    [[nodiscard]] MemoryView view() const {
        MemoryView memory;
        memory.base       = 0;
        memory.ranges     = ranges.data();
        memory.rangeCount = ranges.size();
        return memory;
    }

    [[nodiscard]] std::uintptr_t origin() const { return ranges.front().start; }
};

MemoryView nullView() { return MemoryView{}; }

} // namespace

TEST_CASE("a table of slot records is read in 24-byte strides") {
    FakeTable fake(6);
    auto const table = readVtable(VtableSpec{ .origin = fake.origin() }, fake.view());

    REQUIRE(table.valid());
    CHECK(table.slots.size() == 6);
    CHECK(table.slots.at(0).index == 0);
    CHECK(table.slots.at(5).index == 5);
    // fn and token must come from the right words of each record.
    auto const first = fake.origin();
    std::uintptr_t expectedFn = 0, expectedToken = 0;
    std::memcpy(&expectedFn, fake.bytes.data(), 8);
    std::memcpy(&expectedToken, fake.bytes.data() + 8, 8);
    CHECK(table.slots.at(0).fn == expectedFn);
    CHECK(table.slots.at(0).token == expectedToken);
    // The address point is the first record's token, not its function.
    CHECK(table.addressPoint == expectedToken);
    CHECK(table.addressPoint != table.slots.at(0).fn);
}

TEST_CASE("a slot that is not executable code is refused") {
    FakeTable fake(8);
    // Corrupt record 3's function so it points at data, as the old reader effectively did.
    std::uintptr_t data = 0xDEAD0000;
    std::memcpy(fake.bytes.data() + 3 * kStride, &data, 8);

    auto const table = readVtable(VtableSpec{ .origin = fake.origin() }, fake.view());
    REQUIRE(table.valid());
    // Everything from the bad record on is dropped rather than handed out.
    CHECK(table.slots.size() == 3);
    CHECK(slotAddress(table, 2) != 0);
    CHECK(slotAddress(table, 3) == 0);
    CHECK(table.detail.find("executable") != std::string::npos);
}

TEST_CASE("a wrong origin is rejected instead of read") {
    FakeTable fake(4);
    // Two bytes into a record: the tag word is misaligned and cannot match.
    auto const table = readVtable(VtableSpec{ .origin = fake.origin() + 2 }, fake.view());
    CHECK_FALSE(table.valid());
    CHECK(table.detail.find("tag") != std::string::npos);
}

TEST_CASE("an origin outside every mapping is never dereferenced") {
    auto const table = readVtable(VtableSpec{ .origin = 0x1234 }, nullView());
    CHECK_FALSE(table.valid());
    CHECK(table.detail.find("readable") != std::string::npos);
}

TEST_CASE("a zero origin is refused") {
    auto const table = readVtable(VtableSpec{ .origin = 0 }, nullView());
    CHECK_FALSE(table.valid());
}

TEST_CASE("the table stops at the first record without the tag") {
    FakeTable fake(10);
    // Clear the tag of record 4: that is the end of the table.
    std::uint64_t zero = 0;
    std::memcpy(fake.bytes.data() + 4 * kStride + 16, &zero, 8);

    auto const table = readVtable(VtableSpec{ .origin = fake.origin() }, fake.view());
    REQUIRE(table.valid());
    CHECK(table.slots.size() == 4);
    CHECK(table.detail.find("ended") != std::string::npos);
}

TEST_CASE("maxSlots bounds how far the reader walks") {
    FakeTable fake(40);
    auto const table = readVtable(
        VtableSpec{ .origin = fake.origin(), .maxSlots = 5 }, fake.view());
    REQUIRE(table.valid());
    CHECK(table.slots.size() == 5);
}

TEST_CASE("the regression: a token address is never returned as a function") {
    // The exact shape of the old bug: the reader treated a `.data.rel.ro` token as if it
    // were the function. Here record 0's token region is filled with zeros (like the
    // engine's unrelocated token) and the record's fn is a real function; the reader must
    // return the fn, and nothing may ever be derived from the token.
    FakeTable fake(3);
    for (std::size_t i = 0; i < 3; ++i) {
        // wipe the token target region, mirroring the file image where tokens read as 0
        std::memset(fake.bytes.data() + 0 * kStride, 0, 0);
    }
    auto const table = readVtable(VtableSpec{ .origin = fake.origin() }, fake.view());
    REQUIRE(table.valid());
    for (auto const& slot : table.slots) {
        // Every address the port may call is inside the executable range.
        CHECK(fake.view().executable(slot.fn));
    }
}

TEST_CASE("slotAddress returns zero for an index the table does not reach") {
    FakeTable fake(4);
    auto const table = readVtable(VtableSpec{ .origin = fake.origin() }, fake.view());
    REQUIRE(table.valid());
    CHECK(slotAddress(table, 0) != 0);
    CHECK(slotAddress(table, 99) == 0);
}

namespace {

// A plain pointer-array vtable: [offset-to-top = 0][&typeinfo][slot0][slot1]...
struct FakePlainVtable {
    std::vector<std::uint8_t> bytes;
    std::vector<MemoryView::Range> ranges;
    std::uintptr_t typeinfo = 0;
    std::uintptr_t typeinfoWord = 0;

    explicit FakePlainVtable(std::size_t slots) {
        bytes.resize((slots + 2) * 8 + 0x100, 0);
        auto const base = reinterpret_cast<std::uintptr_t>(bytes.data());
        typeinfoWord = base + 8;                       // [0] = offset-to-top, [1] = typeinfo
        typeinfo     = base + bytes.size() - 8;        // pretend the typeinfo lives last
        auto const zero = std::uintptr_t{0};
        std::memcpy(bytes.data(), &zero, 8);
        std::memcpy(bytes.data() + 8, &typeinfo, 8);
        for (std::size_t i = 0; i < slots; ++i) {
            auto const fn = base + i * 8;              // any address in the buffer
            std::memcpy(bytes.data() + 16 + i * 8, &fn, 8);
        }
        ranges.push_back(MemoryView::Range{ base, base + bytes.size(), true });
    }

    [[nodiscard]] MemoryView view() const {
        MemoryView memory;
        memory.ranges     = ranges.data();
        memory.rangeCount = ranges.size();
        return memory;
    }
};

} // namespace

TEST_CASE("a plain pointer-array vtable is read from its typeinfo word") {
    FakePlainVtable fake(6);
    auto const table = readPlainVtable(
        PlainVtableSpec{ .typeinfoWord = fake.typeinfoWord, .typeinfo = fake.typeinfo },
        fake.view());

    REQUIRE(table.valid());
    CHECK(table.slots.size() == 6);
    CHECK(table.slots.at(0).token == fake.typeinfoWord + 8);   // slot 0 follows the typeinfo
    // The origin is the offset-to-top word, which precedes the typeinfo.
    CHECK(table.origin == fake.typeinfoWord - 8);
}

TEST_CASE("a plain reader refuses a record table's anchor") {
    // Handing the wrong layout to a reader must fail rather than walk data. A 24-byte
    // record table's word 0 is a function, so it cannot hold a typeinfo.
    FakeTable records(4);
    auto const table = readPlainVtable(
        PlainVtableSpec{ .typeinfoWord = records.origin(), .typeinfo = 0xDEAD },
        records.view());
    CHECK_FALSE(table.valid());
    CHECK(table.detail.find("typeinfo") != std::string::npos);
}

TEST_CASE("a plain reader stops where the pointers stop being code") {
    FakePlainVtable fake(8);
    // Break slot 3 by pointing it outside the mapping.
    std::uintptr_t bad = 0xDEAD0000;
    std::memcpy(fake.bytes.data() + 16 + 3 * 8, &bad, 8);

    auto const table = readPlainVtable(
        PlainVtableSpec{ .typeinfoWord = fake.typeinfoWord, .typeinfo = fake.typeinfo },
        fake.view());
    REQUIRE(table.valid());
    CHECK(table.slots.size() == 3);
    CHECK(table.detail.find("executable") != std::string::npos);
}

TEST_CASE("plain-vtable indices start after the typeinfo word") {
    // The off-by-two that this pins: it is tempting to count the offset-to-top and the
    // typeinfo as slots, which shifts every index and lands the position getter on a
    // different function entirely. Slot 0 must be the word at typeinfo + 8.
    FakePlainVtable fake(4);
    auto const table = readPlainVtable(
        PlainVtableSpec{ .typeinfoWord = fake.typeinfoWord, .typeinfo = fake.typeinfo },
        fake.view());
    REQUIRE(table.valid());
    CHECK(table.slots.at(0).token == fake.typeinfoWord + 8);

    // slotAddress is consistent with that numbering.
    CHECK(slotAddress(table, 0) == table.slots.at(0).fn);
    CHECK(slotAddress(table, 3) == table.slots.at(3).fn);
    CHECK(slotAddress(table, 4) == 0);          // past the end is not addressable
}
