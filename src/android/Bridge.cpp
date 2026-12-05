#include "android/Bridge.h"

#include <unistd.h>

#include <atomic>
#include <chrono>
#include <thread>
#include <vector>

#include "android/ClientInstance.h"
#include "android/ModuleMap.h"
#include "android/SignatureScanner.h"

namespace tacz::android {
namespace {

BridgeReport sReport;
std::atomic<bool> sInitialized{false};

// libminecraftpe.so is mapped a few seconds before the launcher loads native
// mods, but do not depend on that ordering: wait for it to appear. A read-only
// whole-file mapping shows up first, so also require the real (executable)
// load before resolving anything.
Module const* findGameModule() {
    static std::vector<Module> modules;
    modules = parseMaps(readProcSelfMaps());
    for (auto const* name : {"libminecraftpe.so", "libminecraftpe"}) {
        if (Module const* module = findModule(modules, name)) {
            if (module->hasExecutableMapping()) {
                return module;
            }
        }
    }
    return nullptr;
}

} // namespace

BridgeReport initializeBridge(pl::log::Logger& logger) {
    if (sInitialized.exchange(true)) {
        return sReport;
    }

    Module const* module = nullptr;
    for (int attempt = 0; attempt < 100; ++attempt) {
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

    sReport.hooked = hookClientInstanceUpdate(offsets, logger);
    if (!sReport.hooked) {
        sReport.error = "hook failed";
    }
    return sReport;
}

BridgeReport const& bridgeReport() noexcept {
    return sReport;
}

} // namespace tacz::android
