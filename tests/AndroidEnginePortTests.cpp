// The Android EnginePort's offset path.
//
// The port has two ways to reach the level and the local player: the resolved vtable
// entry points, and — when those are not anchored yet — the exact field offsets the
// engine's own slot-30/31 helpers read. This test drives the second path with a fake
// ClientInstance, which is the only way to check the arithmetic without a device.

#include <doctest/doctest.h>

#include <array>
#include <cstring>
#include <string>

#include "android/AndroidEnginePort.h"
#include "android/EnginePorts.h"
#include "pack/GunPackLoader.h"

namespace {

namespace android = tacz::android;

pl::log::Logger& logger() {
    static auto& instance = pl::log::Logger::getOrCreate("tacz-test");
    return instance;
}

// A client instance whose only meaningful field is the one the engine's accessors read.
struct FakeClientInstance {
    std::array<std::uint8_t, 0x260> bytes{};
    void*                           level = nullptr;

    FakeClientInstance() {
        level = reinterpret_cast<void*>(0x1234);
        std::memcpy(bytes.data() + android::AndroidEnginePort::kClientInstanceToLevel,
            &level, sizeof(level));
    }
};

} // namespace

TEST_CASE("the port reads the level through the verified client-instance offset") {
    FakeClientInstance client;
    tacz::pack::GunPackRegistry packs;
    android::EngineCallTable calls;
    calls.setOffset(android::EngineCall::GetRegion, 0x240);

    android::AndroidEnginePort port(calls, &client, packs, logger());
    // No vtable entry point is available, so this exercises the offset fallback alone.
    port.setClientInstance(&client);
    CHECK(port.clipBlocks({ 0, 0, 0 }, { 1, 0, 0 }) == std::nullopt);
    CHECK(port.resolvedLevel() == client.level);
}

TEST_CASE("an unanchored port resolves nothing and does not fabricate a level") {
    FakeClientInstance client;
    tacz::pack::GunPackRegistry packs;
    android::EngineCallTable calls;   // empty: nothing resolved, no offsets

    android::AndroidEnginePort port(calls, &client, packs, logger());
    CHECK(port.heldGun() == std::nullopt);
    CHECK(port.entitiesAlong({ 0, 0, 0 }, { 1, 1, 1 }).empty());
    CHECK(port.clipBlocks({ 0, 0, 0 }, { 1, 0, 0 }) == std::nullopt);
    CHECK(port.eyePosition() == glm::dvec3{ 0, 0, 0 });
    CHECK(port.lookDirection() == glm::dvec3{ 0, 0, 1 });
    CHECK(port.resolvedLevel() == nullptr);
}

TEST_CASE("changing the client instance clears the cached level and player") {
    FakeClientInstance first;
    FakeClientInstance second;
    tacz::pack::GunPackRegistry packs;
    android::EngineCallTable calls;
    calls.setOffset(android::EngineCall::GetRegion, 0x240);

    android::AndroidEnginePort port(calls, &first, packs, logger());
    port.setClientInstance(&first);
    (void)port.clipBlocks({ 0, 0, 0 }, { 1, 0, 0 });
    REQUIRE(port.resolvedLevel() == first.level);

    // A world change hands us a different client instance; the old level must not linger.
    port.setClientInstance(&second);
    CHECK(port.resolvedLevel() == nullptr);
    (void)port.clipBlocks({ 0, 0, 0 }, { 1, 0, 0 });
    CHECK(port.resolvedLevel() == second.level);
}

TEST_CASE("each missing call is reported once") {
    FakeClientInstance client;
    tacz::pack::GunPackRegistry packs;
    android::EngineCallTable calls;

    android::AndroidEnginePort port(calls, &client, packs, logger());
    CHECK_FALSE(port.warned(android::EngineCall::SpawnProjectile));
    port.spawnProjectile(tacz::gun::ProjectileSpec{}, 0);
    CHECK(port.warned(android::EngineCall::SpawnProjectile));
}

TEST_CASE("the NBT the session stores is handed straight back") {
    FakeClientInstance client;
    tacz::pack::GunPackRegistry packs;
    android::EngineCallTable calls;
    android::AndroidEnginePort port(calls, &client, packs, logger());

    CHECK(port.heldGunNbt().is_object());
    nlohmann::json stored = { { "magazine", 17 }, { "fireMode", "AUTO" } };
    port.storeHeldGunNbt(stored);
    CHECK(port.heldGunNbt().at("magazine") == 17);
    CHECK(port.heldGunNbt().at("fireMode") == "AUTO");
}
