#include "android/ClientInstance.h"
#include "android/ClientUpdateDispatch.h"
#include "android/ClientAccessorSignatures.h"

#include <pl/Logger.hpp>
#include <pl/memory/Hook.hpp>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <shared_mutex>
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
std::atomic<void const*>   sLastClientInstance{nullptr};
std::atomic<bool>          sSessionAttached{false};
// Serializes attach/detach with in-flight hook callbacks holding registry references.
std::shared_mutex          sSessionLifetime;
std::uintptr_t             sUpdateAddress     = 0;
ClientUpdateFn             sOriginalUpdate = nullptr;

void afterClientInstanceUpdate(void* self) {
    std::shared_lock lock(sSessionLifetime);
    if (sSessionAttached.load(std::memory_order_acquire)) onClientTick(self);
}

bool clientInstanceUpdateDetour(void* self, bool first, bool second) {
    sLastClientInstance.store(self, std::memory_order_relaxed);
    // One line per ~100 ticks keeps the log useful without flooding logcat.
    std::uint64_t const tick = sTicks.fetch_add(1, std::memory_order_relaxed) + 1;
    if (tick == 1 || tick % 100 == 0) {
        pl::log::Logger::getOrCreate("TaCZ").info(
                "ClientInstance::update tick {} (this={:#x})", tick,
                reinterpret_cast<std::uintptr_t>(self));
    }
    // Preserve the original bool result even when the TaCZ tick runs afterward.
    return dispatchClientUpdate(sOriginalUpdate, self, first, second, afterClientInstanceUpdate);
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
    out.addressPoint = candidates[0].addressPoint;
    out.origin = out.addressPoint - 2 * sizeof(std::uintptr_t);
    out.update = candidates[0].update;
    out.slotsRead = kClientCandidateSlot31 + 1;

    auto const regionPattern = parsePattern(kClientRegionSignature);
    auto const playerPattern = parsePattern(kClientPlayerSignature);
    if (!isValid(regionPattern) || !isValid(playerPattern)) {
        out.error = "bad accessor signature";
        return out;
    }
    auto const regionHits = locatePattern(module, regionPattern);
    auto const playerHits = locatePattern(module, playerPattern);
    if (!clientAccessorAnchorsAgree(candidates[0], regionHits, playerHits)) {
        out.error = "accessor signatures are ambiguous or disagree with the primary vtable";
        return out;
    }
    out.candidateLocalPlayer = candidates[0].slot31;
    // Image and vtable agreement is useful diagnostics, but does not prove that
    // the receiver survives update or that borrowed pointers are valid on-device.
    // Do not publish either function until those lifecycle checks are established.
    out.error = "accessor signatures agree with vtable; calls disabled pending device validation";
    return out;
}

bool hookClientInstanceUpdate(ClientInstanceOffsets const& offsets, pl::log::Logger& logger) {
    if (!offsets.resolved) {
        logger.error("ClientInstance::update unresolved: {}", offsets.error);
        return false;
    }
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
    sUpdateAddress = offsets.update;
    logger.info("hooked ClientInstance::update at {:#x} (base {:#x})",
                offsets.update, offsets.moduleBase);
    return true;
}

std::uint64_t clientInstanceTickCount() noexcept {
    return sTicks.load(std::memory_order_relaxed);
}

void const* lastClientInstance() noexcept {
    return sLastClientInstance.load(std::memory_order_relaxed);
}

std::uintptr_t clientUpdateAddress() noexcept {
    return sUpdateAddress;
}

void attachGunSession(pl::log::Logger& logger, tacz::pack::GunPackRegistry const& packs) {
    std::unique_lock lock(sSessionLifetime);
    initializeGunTick(logger, packs);
    sSessionAttached.store(true, std::memory_order_release);
}

void detachGunSession() noexcept {
    std::unique_lock lock(sSessionLifetime);
    sSessionAttached.store(false, std::memory_order_release);
    shutdownGunTick(); // waits for any tick already inside the session
    liveInput().setEnabled(false);
}

} // namespace tacz::android
