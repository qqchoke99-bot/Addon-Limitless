#include "android/ClientInstance.h"

#include <pl/Logger.hpp>
#include <pl/memory/Hook.hpp>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <vector>

#include "android/GunTick.h"
#include "android/SignatureScanner.h"

namespace tacz::android {
namespace {

std::atomic<std::uint64_t> sTicks{0};
void const*                sLastClientInstance = nullptr;
std::atomic<bool>          sSessionAttached{false};
std::uintptr_t             sUpdateAddress     = 0;
void (*sOriginalUpdate)(void*, bool, bool)     = nullptr;

void clientInstanceUpdateDetour(void* self, bool first, bool second) {
    sLastClientInstance = self;
    // One line per ~100 ticks keeps the log useful without flooding logcat.
    std::uint64_t const tick = sTicks.fetch_add(1, std::memory_order_relaxed) + 1;
    if (tick == 1 || tick % 100 == 0) {
        pl::log::Logger::getOrCreate("TaCZ").info(
                "ClientInstance::update tick {} (this={:#x})", tick,
                reinterpret_cast<std::uintptr_t>(self));
    }
    if (sOriginalUpdate != nullptr) {
        sOriginalUpdate(self, first, second);
    }

    // Drive the gun session from the same tick the game uses, and *after* the game has
    // updated, so the player position/rotation it reads are this tick's. The session
    // never throws into the game: it is initialised once the pack registry exists, and
    // until then this call is a no-op.
    if (sSessionAttached.load(std::memory_order_acquire)) {
        onClientTick(self);
    }
}

} // namespace

ClientInstanceOffsets resolveClientInstance(Module const& module) {
    ClientInstanceOffsets out;
    out.moduleBase = module.base();

    std::string parseError;
    auto const  pattern = parsePattern(kClientInstanceUpdateSignature, &parseError);
    if (!isValid(pattern)) {
        out.error = "bad ClientInstance::update signature: " + parseError;
        return out;
    }

    auto const hits = locatePattern(module, pattern);

    out.candidates = hits.size();
    if (hits.size() != 1) {
        out.error = "expected exactly 1 ClientInstance::update match, found "
                    + std::to_string(hits.size());
        return out;
    }
    out.update   = hits.front();
    out.resolved = true;
    return out;
}

ClientInstanceVtable resolveClientInstanceVtable(Module const& module, std::uintptr_t updateAddress) {
    ClientInstanceVtable out;
    if (updateAddress == 0) {
        out.error = "no resolved update address to anchor the vtable search on";
        return out;
    }

    // Slot 24 of the ClientInstance vtable points at `update`. The relocation is
    // applied at load time, so the runtime value is the absolute address we just
    // found by signature.
    std::vector<std::uintptr_t> slots;
    for (auto const* range : module.readableRanges()) {
        auto const ptr  = reinterpret_cast<std::uint8_t const*>(range->start);
        auto const data = std::span<std::uint8_t const>(ptr, range->size());
        for (std::size_t offset = 0; offset + sizeof(std::uintptr_t) <= data.size();
             offset += sizeof(std::uintptr_t)) {
            std::uintptr_t value = 0;
            std::memcpy(&value, data.data() + offset, sizeof(value));
            if (value == updateAddress) {
                slots.push_back(range->start + offset);
            }
        }
    }
    out.candidates = slots.size();
    if (slots.size() != 1) {
        out.error = "expected exactly 1 vtable slot pointing at update, found "
                    + std::to_string(slots.size());
        return out;
    }

    auto const slot24 = slots.front();
    if (slot24 < 24 * sizeof(std::uintptr_t)) {
        out.error = "vtable slot 24 is too close to the mapping start";
        return out;
    }
    out.addressPoint = slot24 - 24 * sizeof(std::uintptr_t);
    out.update       = slot24;

    auto const readSlot = [&module](std::uintptr_t address) -> std::uintptr_t {
        for (auto const* range : module.readableRanges()) {
            if (address >= range->start && address + sizeof(std::uintptr_t) <= range->end) {
                std::uintptr_t value = 0;
                std::memcpy(&value, reinterpret_cast<void const*>(address), sizeof(value));
                return value;
            }
        }
        return 0;
    };
    out.getRegion      = readSlot(out.addressPoint + 30 * sizeof(std::uintptr_t));
    out.getLocalPlayer = readSlot(out.addressPoint + 31 * sizeof(std::uintptr_t));
    out.resolved       = true;
    return out;
}

bool hookClientInstanceUpdate(ClientInstanceOffsets const& offsets, pl::log::Logger& logger) {
    if (!offsets.resolved) {
        logger.error("ClientInstance::update unresolved: {}", offsets.error);
        return false;
    }
    sUpdateAddress     = offsets.update;
    auto const target = reinterpret_cast<pl::memory::FuncPtr>(offsets.update);
    auto const detour = reinterpret_cast<pl::memory::FuncPtr>(&clientInstanceUpdateDetour);
    auto const result = pl::memory::hook(
            target, detour, reinterpret_cast<pl::memory::FuncPtr*>(&sOriginalUpdate),
            pl::memory::HookPriority::Normal);
    if (result != 0) {
        logger.error("hook(ClientInstance::update @{:#x}) failed with code {}",
                     offsets.update, result);
        return false;
    }
    logger.info("hooked ClientInstance::update at {:#x} (base {:#x})",
                offsets.update, offsets.moduleBase);
    return true;
}

std::uint64_t clientInstanceTickCount() noexcept {
    return sTicks.load(std::memory_order_relaxed);
}

void const* lastClientInstance() noexcept {
    return sLastClientInstance;
}

std::uintptr_t clientUpdateAddress() noexcept {
    return sUpdateAddress;
}

void attachGunSession(pl::log::Logger& logger, tacz::pack::GunPackRegistry const& packs) {
    initializeGunTick(logger, packs);
    sSessionAttached.store(true, std::memory_order_release);
}

void detachGunSession() noexcept {
    sSessionAttached.store(false, std::memory_order_release);
}

} // namespace tacz::android
