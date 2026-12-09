#include <doctest/doctest.h>
#include <atomic>
#include <memory>
#include <thread>
#include <pl/memory/Hook.hpp>

#include "android/Bridge.h"
#include "android/ClientInstance.h"
#include "android/GunButtons.h"
#include "android/GunTick.h"

// The tests exercise the actual tick/session lifecycle with no Minecraft image.
// These are host-only stand-ins, not evidence about native engine addresses.
namespace tacz::android {
Module const* gameModule() { return nullptr; }
}

TEST_CASE("gun tick can stop before destroying a registry and initialize again") {
    using namespace tacz::android;
    auto& logger = pl::log::Logger::getOrCreate("lifecycle-test");
    shutdownGunTick();
    CHECK_FALSE(gunTickReport().initialized);
    {
        tacz::pack::GunPackRegistry first;
        initializeGunTick(logger, first);
        CHECK(gunTickReport().initialized);
        onClientTick(nullptr);
        CHECK_FALSE(gunTickReport().active);
        shutdownGunTick();
        CHECK_FALSE(gunTickReport().initialized);
    }
    {
        tacz::pack::GunPackRegistry second;
        initializeGunTick(logger, second);
        CHECK(gunTickReport().initialized);
        onClientTick(nullptr);
        shutdownGunTick();
    }
    onClientTick(nullptr); // late callbacks are harmless when stopped
    CHECK_FALSE(gunTickReport().initialized);
}

TEST_CASE("tick reporting and session teardown are synchronized") {
    using namespace tacz::android;
    auto& logger = pl::log::Logger::getOrCreate("lifecycle-test");
    std::atomic<bool> stop{false};
    std::thread ticker([&] {
        while (!stop.load(std::memory_order_relaxed)) {
            onClientTick(nullptr);
            (void)gunTickReport();
        }
    });
    for (int i = 0; i < 300; ++i) {
        auto registry = std::make_unique<tacz::pack::GunPackRegistry>();
        initializeGunTick(logger, *registry);
        shutdownGunTick();
        registry.reset();
    }
    stop.store(true, std::memory_order_relaxed);
    ticker.join();
    CHECK_FALSE(gunTickReport().initialized);
}

namespace {
bool fakeEngineUpdate(void*, bool first, bool second) { return first != second; }
}

TEST_CASE("real hook dispatcher survives repeated session attach and detach") {
    using namespace tacz::android;
    auto& logger = pl::log::Logger::getOrCreate("hook-lifecycle-test");
    ClientInstanceOffsets offsets;
    offsets.resolved = true;
    offsets.update = reinterpret_cast<std::uintptr_t>(&fakeEngineUpdate);
    REQUIRE(hookClientInstanceUpdate(offsets, logger));
    using Update = bool (*)(void*, bool, bool);
    auto detour = reinterpret_cast<Update>(pl::memory::test::installedDetour());
    REQUIRE(detour != nullptr);
    CHECK(detour(nullptr, true, false));
    CHECK_FALSE(detour(nullptr, true, true));
    std::atomic<bool> stop{false};
    std::atomic<bool> wrong{false};
    std::thread ticker([&] {
        while (!stop.load(std::memory_order_relaxed)) {
            if (!detour(nullptr, true, false)) wrong.store(true, std::memory_order_relaxed);
        }
    });
    for (int i = 0; i < 100; ++i) {
        auto registry = std::make_unique<tacz::pack::GunPackRegistry>();
        attachGunSession(logger, *registry);
        detachGunSession();
        registry.reset();
    }
    stop.store(true, std::memory_order_relaxed);
    ticker.join();
    CHECK_FALSE(wrong.load());
    CHECK_FALSE(gunTickReport().initialized);
}

TEST_CASE("module toggle serializes against tick and registry teardown") {
    using namespace tacz::android;
    auto& logger = pl::log::Logger::getOrCreate("toggle-lifecycle-test");
    shutdownGunTick();
    setGunModuleEnabled(true);
    std::atomic<bool> stop{false};
    std::thread ticker([&] {
        while (!stop.load(std::memory_order_relaxed)) onClientTick(nullptr);
    });
    std::thread toggler([&] {
        while (!stop.load(std::memory_order_relaxed)) {
            setGunModuleEnabled(false);
            setGunModuleEnabled(true);
        }
    });
    for (int i = 0; i < 100; ++i) {
        auto registry = std::make_unique<tacz::pack::GunPackRegistry>();
        initializeGunTick(logger, *registry);
        shutdownGunTick();
        registry.reset();
    }
    stop.store(true, std::memory_order_relaxed);
    ticker.join();
    toggler.join();
    setGunModuleEnabled(true);
    CHECK_FALSE(gunTickReport().initialized);
}
