#include "android/ClientInstance.h"

#include <pl/Logger.hpp>
#include <pl/memory/Hook.hpp>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <string_view>
#include <vector>

#include "android/GunTick.h"
#include "android/SignatureScanner.h"
#include "android/VtableTable.h"
#include "android/ClientVtableProbe.h"
#include "android/SessionInput.h"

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

ClientInstanceVtable resolveClientInstanceVtable(Module const& module, std::uintptr_t update) {
    ClientInstanceVtable out;
    std::vector<MemoryView::Range> ranges;
    for (auto const* range : module.readableRanges())
        ranges.push_back({range->start, range->end, range->executable});
    auto const candidates = probeClientVtables({ranges.data(), ranges.size()}, update);
    out.candidates = candidates.size();
    if (candidates.size() != 1) {
        out.error = "expected one ClientInstance primary vtable, found "
                    + std::to_string(candidates.size());
        return out;
    }
    // Expose the anchor for diagnostics only. No unverified candidate function is
    // published to EnginePort; their signatures and lifetimes remain under review.
    out.addressPoint = candidates[0].addressPoint;
    out.origin = out.addressPoint - 2 * sizeof(std::uintptr_t);
    out.update = candidates[0].update;
    out.slotsRead = kClientCandidateSlot31 + 1;
    out.error = "vtable anchored; accessor ABI and lifetimes still unverified";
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
    liveInput().reset();
}

} // namespace tacz::android
