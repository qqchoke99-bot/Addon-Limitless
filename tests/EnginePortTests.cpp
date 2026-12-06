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

// An image whose two accessors are already resolved by the vtable reader.
struct FakeImage {
    EngineImage image;
    MemoryRange executable;

    FakeImage() {
        image.base                 = 0x7000000000;
        image.executableSize       = 0x100000;
        image.hasExecutableMapping = true;
        executable.start = image.base + 0x1000;
        executable.end = image.base + 0x3000;
        executable.executable = true;
        image.ranges = &executable;
        image.rangeCount = 1;
        // Both accessors sit inside base..base+executableSize.
        image.getRegion      = image.base + 0x1000;
        image.getLocalPlayer = image.base + 0x2000;
    }
};

} // namespace

TEST_CASE("an unmapped image resolves nothing") {
    EngineImage image;             // base == 0, no executable mapping, no accessors
    EngineCallTable table;
    auto const report = resolveEngineCalls(image, table);

    CHECK(report.resolved == 0);
    CHECK(report.total == static_cast<std::size_t>(EngineCall::Count));
    CHECK(report.missing.size() == report.total);
    CHECK_FALSE(table.available(EngineCall::GetLocalPlayer));
    CHECK_FALSE(table.available(EngineCall::GetRegion));
}

TEST_CASE("the resolved accessors are published") {
    FakeImage env;
    EngineCallTable table;
    auto const report = resolveEngineCalls(env.image, table);

    CHECK(report.resolved == 2);
    CHECK(table.get(EngineCall::GetLocalPlayer) == env.image.base + 0x2000);
    CHECK(table.get(EngineCall::GetRegion) == env.image.base + 0x1000);
    CHECK(table.available(EngineCall::GetLocalPlayer));
    // Everything without a verified anchor stays empty.
    CHECK_FALSE(table.available(EngineCall::GetHeldItem));
    CHECK_FALSE(table.available(EngineCall::ClipBlocks));
}

TEST_CASE("an accessor pointing outside the image is refused") {
    FakeImage env;
    // Exactly the failure that killed the process: an "accessor" that is really a data
    // address. It must never be published as callable.
    env.image.getLocalPlayer = 0x13890588;
    EngineCallTable table;
    auto const report = resolveEngineCalls(env.image, table);

    CHECK_FALSE(table.available(EngineCall::GetLocalPlayer));
    CHECK(table.available(EngineCall::GetRegion));
    CHECK(report.resolved == 1);
}

TEST_CASE("a missing accessor does not resolve") {
    FakeImage env;
    env.image.getLocalPlayer = 0;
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

TEST_CASE("accessors require an executable mapping, not merely a base-relative interval") {
    FakeImage env;
    env.image.getRegion = env.image.base + 0x800;
    EngineCallTable table;
    (void)resolveEngineCalls(env.image, table);
    CHECK_FALSE(table.available(EngineCall::GetRegion));
    CHECK(table.available(EngineCall::GetLocalPlayer));
    env.image.hasExecutableMapping = false;
    (void)resolveEngineCalls(env.image, table);
    CHECK(table.resolvedCount() == 0);
}
