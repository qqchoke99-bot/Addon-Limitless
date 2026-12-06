#include <doctest/doctest.h>
#include <array>
#include <cstring>
#include <limits>
#include <string>
#include <vector>
#if defined(__linux__)
#include <sys/syscall.h>
#endif

#include "android/HeldItemProbe.h"
#include "android/ClientInstance.h"
#include "android/GunTick.h"
#include "android/ModuleMap.h"

using namespace tacz::android;
namespace {
void* gPlayer = nullptr;
void const* gStack = nullptr;
int gPlayerCalls = 0, gItemCalls = 0, gNameCalls = 0;
void* getPlayer(void*) { ++gPlayerCalls; return gPlayer; }
void const* getItem(void*) { ++gItemCalls; return gStack; }
std::string getName(void const*) { ++gNameCalls; return "tacz:gun_rpg7"; }
struct FakeProbe {
    alignas(std::uintptr_t) std::array<unsigned char, 0x10> client{};
    alignas(std::uintptr_t) std::array<unsigned char, 0x598> player{};
    alignas(std::uintptr_t) std::array<unsigned char, 0xc0> inventory{};
    alignas(std::uintptr_t) std::array<unsigned char, 8> container{};
    alignas(std::uintptr_t) std::array<unsigned char, 0x48> table{};
    alignas(std::uintptr_t) std::array<unsigned char, 16> stack{};
    alignas(std::uintptr_t) std::array<unsigned char, 8> weakItem{};
    alignas(std::uintptr_t) std::array<unsigned char, 8> itemObject{};
    std::uintptr_t clientVptr = 0x11110000, playerVptr = 0x22220000, stackVptr = 0x33330000;
    std::uintptr_t method = 0x44440000, itemVptr = 0x66660000;
    HeldItemProbeBindings bindings;
    HeldItemProbeMemory memory;

    template<class T, std::size_t N> static void put(std::array<unsigned char,N>& bytes, std::size_t at, T value) {
        std::memcpy(bytes.data() + at, &value, sizeof(value));
    }
    FakeProbe() {
        gPlayerCalls = gItemCalls = gNameCalls = 0;
        gPlayer = player.data(); gStack = stack.data();
        put(client, 0, clientVptr); put(player, 0, playerVptr);
        put(player, 0x590, reinterpret_cast<std::uintptr_t>(inventory.data()));
        put(inventory, 0xb8, reinterpret_cast<std::uintptr_t>(container.data()));
        put(inventory, 0x10, 0);
        put(container, 0, reinterpret_cast<std::uintptr_t>(table.data()));
        put(table, 0x40, method);
        put(stack, 0, stackVptr); put(stack, 8, reinterpret_cast<std::uintptr_t>(weakItem.data()));
        put(weakItem, 0, reinterpret_cast<std::uintptr_t>(itemObject.data()));
        put(itemObject, 0, itemVptr);
        bindings = {clientVptr, playerVptr, getPlayer, getItem, getName};
        memory.read = [this](std::uintptr_t addr, void* out, std::size_t size) {
            for (auto [ptr, len] : std::vector<std::pair<void const*,std::size_t>>{
                    {client.data(),client.size()}, {player.data(),player.size()},
                    {inventory.data(),inventory.size()}, {container.data(),container.size()},
                    {table.data(),table.size()}, {stack.data(),stack.size()},
                    {weakItem.data(),weakItem.size()}, {itemObject.data(),itemObject.size()}}) {
                auto start = reinterpret_cast<std::uintptr_t>(ptr);
                if (addr >= start && addr - start <= len && size <= len - (addr-start)) {
                    std::memcpy(out, reinterpret_cast<void const*>(addr), size); return true;
                }
            }
            return false;
        };
        memory.moduleReadable = [this](std::uintptr_t addr, std::size_t size) {
            return (addr == reinterpret_cast<std::uintptr_t>(table.data()) && size <= table.size()) ||
                   ((addr == stackVptr || addr == itemVptr) && size <= sizeof(std::uintptr_t));
        };
        memory.executable = [this](std::uintptr_t addr, std::size_t size) { return addr == method && size == 4; };
    }
    HeldItemProbeResult run() { return probeHeldItem(client.data(), bindings, memory); }
};
}

TEST_CASE("held item probe reads a guarded fake chain without enabling gameplay") {
    FakeProbe f;
    auto result = f.run();
    CHECK(result.status == HeldItemProbeStatus::Identified);
    CHECK(result.rawName == "tacz:gun_rpg7");
    CHECK(gPlayerCalls == 1); CHECK(gItemCalls == 1); CHECK(gNameCalls == 1);
}

TEST_CASE("held item probe rejects unexpected receivers and absent bindings before calls") {
    FakeProbe f;
    f.bindings.getRawName = nullptr;
    CHECK(f.run().status == HeldItemProbeStatus::Unavailable);
    CHECK(gPlayerCalls == 0);
    f.bindings.getRawName = getName;
    f.bindings.clientVtable++;
    CHECK(f.run().status == HeldItemProbeStatus::InvalidClient);
    CHECK(gPlayerCalls == 0);
    f.bindings.clientVtable--;
    gPlayer = nullptr;
    CHECK(f.run().status == HeldItemProbeStatus::NoPlayer);
    gPlayer = f.player.data(); f.bindings.playerVtable++;
    CHECK(f.run().status == HeldItemProbeStatus::InvalidPlayer);
    CHECK(gItemCalls == 0);
}

TEST_CASE("held item probe rejects malformed inventory and stack before unsafe calls") {
    FakeProbe f;
    FakeProbe::put(f.inventory, 0xb0, static_cast<unsigned char>(1));
    CHECK(f.run().status == HeldItemProbeStatus::Empty);
    CHECK(gItemCalls == 0);
    FakeProbe::put(f.inventory, 0xb0, static_cast<unsigned char>(0));
    FakeProbe::put(f.inventory, 0x10, 9);
    CHECK(f.run().status == HeldItemProbeStatus::InventoryUnavailable);
    FakeProbe::put(f.inventory, 0x10, 0);
    FakeProbe::put(f.table, 0x40, std::uintptr_t{0});
    CHECK(f.run().status == HeldItemProbeStatus::InventoryUnavailable);
    CHECK(gItemCalls == 0);
    FakeProbe::put(f.table, 0x40, f.method);
    FakeProbe::put(f.stack, 8, std::uintptr_t{0});
    CHECK(f.run().status == HeldItemProbeStatus::Empty);
    CHECK(gNameCalls == 0);
    FakeProbe::put(f.stack, 8, reinterpret_cast<std::uintptr_t>(f.weakItem.data()));
    FakeProbe::put(f.weakItem, 0, std::uintptr_t{1});
    CHECK(f.run().status == HeldItemProbeStatus::InvalidStack);
    FakeProbe::put(f.weakItem, 0, reinterpret_cast<std::uintptr_t>(f.itemObject.data()));
    FakeProbe::put(f.stack, 0, std::uintptr_t{0});
    CHECK(f.run().status == HeldItemProbeStatus::InvalidStack);
    CHECK(gNameCalls == 0);
}

TEST_CASE("safe self memory reader rejects unreadable addresses") {
#if defined(__linux__) && defined(SYS_process_vm_readv)
    int value = 37, result = 0;
    CHECK(safeReadProcessMemory(reinterpret_cast<std::uintptr_t>(&value), &result, sizeof(result)));
    CHECK(result == value);
#endif
    int result2 = 0;
    CHECK_FALSE(safeReadProcessMemory(0, &result2, sizeof(result2)));
    CHECK_FALSE(safeReadProcessMemory(1, &result2, sizeof(result2)));
}

TEST_CASE("held item probe is opt-in and no invalid image produces bindings") {
    setHeldItemProbeEnabled(false);
    CHECK_FALSE(heldItemProbeEnabled());
    setHeldItemProbeEnabled(true);
    CHECK(heldItemProbeEnabled());
    setHeldItemProbeEnabled(false);
    auto result = resolveHeldItemProbe(Module{}, ClientInstanceVtable{});
    CHECK_FALSE(result.getPlayer);
    CHECK_FALSE(result.getCarriedItem);
    CHECK_FALSE(result.getRawName);
}
