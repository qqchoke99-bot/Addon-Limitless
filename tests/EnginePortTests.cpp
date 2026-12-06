// Engine call table resolution.
//
// The table is what stands between the session and a stripped binary: a slot is only
// used when it is anchored inside a readable mapping (vtable) or inside the executable
// image and below its size (RVA). Everything else must resolve to zero, because a wrong
// entry point is a crash in the game process.

#include <doctest/doctest.h>

#include <cstring>
#include <vector>

#include "android/EnginePorts.h"
#include "android/SessionInput.h"

using namespace tacz::android;

namespace {

// A fake vtable: readable slots, with the two anchored entries filled in.
struct FakeImage {
    std::vector<std::uintptr_t> slots = std::vector<std::uintptr_t>(64, 0);
    std::vector<MemoryRange>    ranges;
    EngineImage                 image;

    FakeImage() {
        slots[30] = 0x11110000;   // GetRegion
        slots[31] = 0x22220000;   // GetLocalPlayer
        image.base                 = 0x7000000000;
        image.executableSize       = 0x1000;
        image.hasExecutableMapping = true;
        image.vtableAddressPoint   = reinterpret_cast<std::uintptr_t>(slots.data());

        auto const start = reinterpret_cast<std::uintptr_t>(slots.data());
        ranges.push_back(MemoryRange{ start, start + slots.size() * sizeof(std::uintptr_t), 0,
            true, false, false, "libminecraftpe.so" });
        image.ranges     = ranges.data();
        image.rangeCount = ranges.size();
    }
};

} // namespace

TEST_CASE("an unmapped image resolves nothing") {
    EngineImage image;             // base == 0, no executable mapping, no vtable
    EngineCallTable table;
    auto const report = resolveEngineCalls(image, table);

    CHECK(report.resolved == 0);
    CHECK(report.total == static_cast<std::size_t>(EngineCall::Count));
    CHECK(report.missing.size() == report.total);
    CHECK_FALSE(table.available(EngineCall::GetLocalPlayer));
    CHECK_FALSE(table.available(EngineCall::GetRegion));
    CHECK(table.offset(EngineCall::GetRegion) == 0);
}

TEST_CASE("the vtable anchor resolves its slots") {
    FakeImage env;
    EngineCallTable table;
    auto const report = resolveEngineCalls(env.image, table);

    CHECK(report.resolved == 2);
    CHECK(table.get(EngineCall::GetLocalPlayer) == 0x22220000);
    CHECK(table.get(EngineCall::GetRegion) == 0x11110000);
    CHECK(table.available(EngineCall::GetLocalPlayer));
    // Everything without a verified anchor stays empty.
    CHECK_FALSE(table.available(EngineCall::GetHeldItem));
    CHECK_FALSE(table.available(EngineCall::ClipBlocks));
}

TEST_CASE("the anchored vtable also publishes the client-instance field offset") {
    FakeImage env;
    EngineCallTable table;
    (void)resolveEngineCalls(env.image, table);

    // Slots 30/31 were disassembled and both read `this + 0x240`; without the vtable the
    // offset would be a guess, so it must only appear together with the anchor.
    CHECK(table.offset(EngineCall::GetRegion) == 0x240);
    CHECK(table.offset(EngineCall::GetLocalPlayer) == 0x240);
}

TEST_CASE("an unreadable anchor is refused instead of dereferenced") {
    FakeImage env;
    // The anchor points outside every known mapping: no slot may be read from it.
    env.image.ranges     = nullptr;
    env.image.rangeCount = 0;

    EngineCallTable table;
    auto const report = resolveEngineCalls(env.image, table);

    CHECK_FALSE(env.image.hasVtable());
    CHECK(report.resolved == 0);
    CHECK(table.get(EngineCall::GetLocalPlayer) == 0);
    CHECK(table.offset(EngineCall::GetRegion) == 0);
}

TEST_CASE("an empty slot does not resolve") {
    FakeImage env;
    env.slots[31] = 0;
    EngineCallTable table;
    auto const report = resolveEngineCalls(env.image, table);

    CHECK(report.resolved == 1);
    CHECK(table.available(EngineCall::GetRegion));
    CHECK_FALSE(table.available(EngineCall::GetLocalPlayer));
}

TEST_CASE("a table describes itself without leaking addresses") {
    FakeImage env;
    EngineCallTable table;
    (void)resolveEngineCalls(env.image, table);

    auto const text = table.describe();
    CHECK(text.find("GetLocalPlayer=set") != std::string::npos);
    CHECK(text.find("GetHeldItem=?") != std::string::npos);
    CHECK(table.resolvedCount() == 2);
}

TEST_CASE("the call table survives a repeated resolve") {
    FakeImage env;
    EngineCallTable table;
    (void)resolveEngineCalls(env.image, table);
    // A second pass (the bridge can be initialised more than once) must not double count.
    auto const report = resolveEngineCalls(env.image, table);
    CHECK(report.resolved == 2);
    CHECK(table.resolvedCount() == 2);
}

TEST_CASE("a vtable anchor at the image base resolves nothing extra") {
    FakeImage env;
    // A plausible-looking but wrong anchor (the image base itself): the guard cannot tell
    // it is wrong, so it must at least not invent calls from unreadable memory.
    env.image.vtableAddressPoint = env.image.base;
    EngineCallTable table;
    auto const report = resolveEngineCalls(env.image, table);
    CHECK(report.resolved == 0);
}

TEST_CASE("the trigger state consumes each edge exactly once") {
    TriggerState trigger;
    CHECK_FALSE(trigger.takeReload());
    trigger.pressReload();
    CHECK(trigger.takeReload());
    CHECK_FALSE(trigger.takeReload());

    trigger.pressFireSelect();
    CHECK(trigger.takeFireSelect());
    CHECK_FALSE(trigger.takeFireSelect());

    trigger.setTrigger(true);
    CHECK(trigger.triggerHeld);
    trigger.setTrigger(false);
    CHECK_FALSE(trigger.triggerHeld);
}

TEST_CASE("the live input is one shared object") {
    // The buttons and the key handler must agree about the trigger; if this ever returns
    // a copy, one source would silently stop working.
    auto& first = liveInput();
    first.setTrigger(true);
    CHECK(liveInput().triggerHeld);
    first.setTrigger(false);
    CHECK_FALSE(liveInput().triggerHeld);
    CHECK(&first == &liveInput());
}
