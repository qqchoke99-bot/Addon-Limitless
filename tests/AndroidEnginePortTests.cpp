// The Android EnginePort.
//
// The port reaches the level and the local player only through the accessors the vtable
// reader resolved (records 14 and 15 of the ClientInstance table). There is no offset
// fallback: an earlier version read `this+0x240` by hand and ended up calling through a
// `.data.rel.ro` token. These tests drive the accessor path with a fake ClientInstance,
// which is the only way to check it without a device.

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

// A client instance is opaque to the port: it only ever hands the pointer to the
// resolved accessors, so a fake is just a stable address.
struct FakeClientInstance {
    int marker = 0;
};

} // namespace

TEST_CASE("the level comes from the resolved accessor, called with the client instance") {
    FakeClientInstance client;
    tacz::pack::GunPackRegistry packs;
    android::EngineCallTable calls;
    // Stand in for record client_slot::Region: return a fixed pointer.
    static void* const level = reinterpret_cast<void*>(0x1234);
    static auto const getRegion = +[](void*) -> void* { return level; };
    calls.set(android::EngineCall::GetRegion,
        reinterpret_cast<std::uintptr_t>(getRegion));

    android::AndroidEnginePort port(calls, &client, packs, logger());
    port.setClientInstance(&client);
    CHECK(port.clipBlocks({ 0, 0, 0 }, { 1, 0, 0 }) == std::nullopt);
    CHECK(port.resolvedLevel() == level);
}

TEST_CASE("an unanchored port resolves nothing and does not fabricate a level") {
    FakeClientInstance client;
    tacz::pack::GunPackRegistry packs;
    android::EngineCallTable calls;   // empty: nothing resolved

    android::AndroidEnginePort port(calls, &client, packs, logger());
    CHECK(port.heldGun() == std::nullopt);
    CHECK(port.entitiesAlong({ 0, 0, 0 }, { 1, 1, 1 }).empty());
    CHECK(port.clipBlocks({ 0, 0, 0 }, { 1, 0, 0 }) == std::nullopt);
    CHECK(port.eyePosition() == glm::dvec3{ 0, 0, 0 });
    CHECK(port.lookDirection() == glm::dvec3{ 0, 0, 1 });
    CHECK(port.resolvedLevel() == nullptr);
    CHECK(port.resolvedPlayer() == nullptr);
}

TEST_CASE("changing the client instance clears the cached level and player") {
    FakeClientInstance first;
    FakeClientInstance second;
    tacz::pack::GunPackRegistry packs;
    android::EngineCallTable calls;
    static int  firstLevel = 1;
    static int  secondLevel = 2;
    static auto const firstAddress = reinterpret_cast<void*>(&first);
    // The accessor returns a different level for each client instance.
    static auto const getRegion = +[](void* self) -> void* {
        return self == firstAddress ? static_cast<void*>(&firstLevel)
                                    : static_cast<void*>(&secondLevel);
    };
    calls.set(android::EngineCall::GetRegion, reinterpret_cast<std::uintptr_t>(getRegion));

    android::AndroidEnginePort port(calls, &first, packs, logger());
    port.setClientInstance(&first);
    (void)port.clipBlocks({ 0, 0, 0 }, { 1, 0, 0 });
    REQUIRE(port.resolvedLevel() == &firstLevel);

    // A world change hands us a different client instance; the old level must not linger.
    port.setClientInstance(&second);
    CHECK(port.resolvedLevel() == nullptr);
    (void)port.clipBlocks({ 0, 0, 0 }, { 1, 0, 0 });
    CHECK(port.resolvedLevel() == &secondLevel);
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
