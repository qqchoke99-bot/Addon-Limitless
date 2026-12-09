// Tests for the Android EnginePort using explicit fake accessors. These do not prove
// any production engine address, ABI, or object lifetime.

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
    // Stand in for an externally supplied region accessor.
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
    CHECK_FALSE(port.supportsHeldGunDetection());
    CHECK(port.heldGun() == std::nullopt);
    CHECK(port.warned(android::EngineCall::GetHeldItem));
    android::GunSession session(port, packs);
    CHECK(session.statusLine() == "held-gun detection unavailable on Android");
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

TEST_CASE("a new tick invalidates borrowed pointers even if the client address is unchanged") {
    FakeClientInstance client;
    tacz::pack::GunPackRegistry packs;
    android::EngineCallTable calls;
    static int firstLevel = 1, secondLevel = 2;
    static void* currentLevel = &firstLevel;
    auto getRegion = +[](void*) -> void* { return currentLevel; };
    calls.set(android::EngineCall::GetRegion, reinterpret_cast<std::uintptr_t>(getRegion));
    android::AndroidEnginePort port(calls, &client, packs, logger());

    port.setClientInstance(&client);
    (void)port.clipBlocks({0, 0, 0}, {1, 0, 0});
    REQUIRE(port.resolvedLevel() == &firstLevel);
    currentLevel = &secondLevel;
    port.setClientInstance(&client);
    CHECK(port.resolvedLevel() == nullptr);
    (void)port.clipBlocks({0, 0, 0}, {1, 0, 0});
    CHECK(port.resolvedLevel() == &secondLevel);
    currentLevel = &firstLevel;
}

TEST_CASE("held-gun fallback never calls an unverified supplied accessor") {
    FakeClientInstance client;
    tacz::pack::GunPackRegistry packs;
    android::EngineCallTable calls;
    static int attempted = 0;
    attempted = 0;
    auto getPlayer = +[](void*) -> void* { ++attempted; return nullptr; };
    auto getItem = +[](void*) -> void* { ++attempted; return nullptr; };
    calls.set(android::EngineCall::GetLocalPlayer, reinterpret_cast<std::uintptr_t>(getPlayer));
    calls.set(android::EngineCall::GetHeldItem, reinterpret_cast<std::uintptr_t>(getItem));
    android::AndroidEnginePort port(calls, &client, packs, logger());
    CHECK_FALSE(port.supportsHeldGunDetection());
    CHECK(port.heldGun() == std::nullopt);
    CHECK(attempted == 0);
}
