#include <doctest/doctest.h>
#include <array>
#include <vector>
#ifdef _WIN32
#include "client/render/SkinBindingMemory.h"
#include "model/SkinPixelRules.h"

TEST_CASE("Skin pixels memory: protected copy owns independent RGBA bytes") {
    std::vector<uint8_t> engine(64 * 64 * 4, 42), owned(engine.size());
    REQUIRE(tacz::client::render::skinmemory::copy(owned.data(), engine.data(), owned.size()));
    auto hash = tacz::model::skinPixelHash(owned);
    engine[0] = 0;
    CHECK(owned[0] == 42);
    CHECK(tacz::model::skinPixelHash(owned) == hash);
    CHECK(tacz::model::skinPixelHash(engine) != hash);
}

TEST_CASE("Skin pixels memory: guard and unmapped ranges fail without reading destination") {
    using namespace tacz::client::render::skinmemory;
    std::array<uint8_t, 16> destination;
    destination.fill(77);
    auto* pages = static_cast<uint8_t*>(VirtualAlloc(nullptr, 8192, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    REQUIRE(pages != nullptr);
    struct Release { void* address; ~Release() { VirtualFree(address, 0, MEM_RELEASE); } } release{pages};
    DWORD previous = 0;
    REQUIRE(VirtualProtect(pages + 4096, 4096, PAGE_NOACCESS, &previous));
    CHECK_FALSE(copy(destination.data(), pages + 4090, destination.size()));
    CHECK(destination[0] == 77);
    CHECK_FALSE(copy(destination.data(), nullptr, destination.size()));
    CHECK(destination[0] == 77);
    CHECK_FALSE(copy(destination.data(), reinterpret_cast<void const*>(UINTPTR_MAX - 8), destination.size()));
}
#endif
