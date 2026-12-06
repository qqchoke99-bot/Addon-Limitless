#include "android/Bridge.h"

#include <unistd.h>

#include <mutex>
#include <chrono>
#include <thread>
#include <vector>

#include "android/ClientInstance.h"
#include "android/ClientVtableProbe.h"
#include "android/PlayerAccessorSignatures.h"
#include "android/ModuleMap.h"
#include "android/SignatureScanner.h"

namespace tacz::android {
namespace {

BridgeReport sReport;
std::mutex sBridgeMutex;

// libminecraftpe.so is mapped a few seconds before the launcher loads native
// mods, but do not depend on that ordering: wait for it to appear. A read-only
// whole-file mapping shows up first, so also require the real (executable)
// load before resolving anything.
// Parsed once and kept alive: later milestones (`EnginePorts`, camera work) need the
// same mappings, and re-reading /proc/self/maps for every lookup would be wasteful and
// racy. `sModule` points into `sModules`, so it stays valid for the process.
std::vector<Module> sModules;
Module const*       sModule = nullptr;

Module const* findGameModule() {
    sModules = parseMaps(readProcSelfMaps());
    for (auto const* name : {"libminecraftpe.so", "libminecraftpe"}) {
        if (Module const* module = findModule(sModules, name)) {
            if (module->hasExecutableMapping()) {
                sModule = module;
                return module;
            }
        }
    }
    return nullptr;
}

} // namespace

BridgeReport initializeBridge(pl::log::Logger& logger) {
    std::lock_guard lock(sBridgeMutex);
    if (sReport.hooked) return sReport;
    sReport = {};

    // Once found, retain the mapping storage and pointer across failed retries.
    Module const* module = sModule;
    for (int attempt = 0; module == nullptr && attempt < 100; ++attempt) {
        module = findGameModule();
        if (module != nullptr) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    if (module == nullptr) {
        sReport.error = "libminecraftpe.so is not mapped";
        logger.error("TaCZ bridge: {}", sReport.error);
        return sReport;
    }
    sReport.moduleFound = true;
    sReport.moduleBase  = module->base();
    logger.info("TaCZ bridge: libminecraftpe.so base {:#x}, {} readable range(s)",
                sReport.moduleBase, module->readableRanges().size());

    auto const offsets = resolveClientInstance(*module);
    sReport.candidates = offsets.candidates;
    if (!offsets.resolved) {
        sReport.error = offsets.error;
        logger.error("TaCZ bridge: {}", offsets.error);
        return sReport;
    }
    sReport.resolved = true;
    sReport.update   = offsets.update;
    logger.info("TaCZ bridge: ClientInstance::update at {:#x} ({} candidate(s))",
                offsets.update, offsets.candidates);

    auto const vtable = resolveClientInstanceVtable(*module, offsets.update);
    if (vtable.resolved) {
        logger.info("TaCZ bridge: ClientInstance vtable {:#x}, getRegion {:#x}, getLocalPlayer {:#x}",
                    vtable.addressPoint, vtable.getRegion, vtable.getLocalPlayer);
    } else {
        logger.warn("TaCZ bridge: ClientInstance vtable unresolved: {}", vtable.error);
    }

    // Non-calling LocalPlayer diagnostic: require both a unique code signature
    // and the 11LocalPlayer RTTI-anchored primary vtable. Never publish the result
    // as callable without on-device receiver and lifetime validation.
    auto const playerPattern = parsePattern(kPlayerCarriedItemSignature);
    auto const playerHits = locatePattern(*module, playerPattern);
    if (playerHits.size() == 1) {
        std::vector<MemoryView::Range> ranges;
        for (auto const* range : module->readableRanges())
            ranges.push_back({range->start, range->end, range->executable});
        auto const players = probePlayerVtables({ranges.data(), ranges.size()}, playerHits[0]);
        if (players.size() == 1) {
            logger.info("TaCZ bridge: LocalPlayer diagnostic vtable {:#x}, carried item {:#x}; calls disabled",
                        players[0].addressPoint, players[0].carriedItem);
        } else {
            logger.warn("TaCZ bridge: expected one LocalPlayer vtable, found {}", players.size());
        }
    } else {
        logger.warn("TaCZ bridge: expected one carried-item signature, found {}", playerHits.size());
    }

    sReport.hooked = hookClientInstanceUpdate(offsets, logger);
    if (!sReport.hooked) {
        sReport.error = "hook failed";
    }
    return sReport;
}

Module const* gameModule() {
    return sModule;
}

BridgeReport bridgeReport() {
    std::lock_guard lock(sBridgeMutex);
    return sReport;
}

} // namespace tacz::android
