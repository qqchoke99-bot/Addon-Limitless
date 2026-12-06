// Android engine bridge bootstrap.
//
// Resolves the stripped engine entry points and installs the first hooks. Every
// later milestone (view-model, camera, input, ballistics, third person) builds
// on the per-tick callback established here.

#pragma once

#include <cstdint>
#include <string>

#include <pl/Logger.hpp>

#include "android/ModuleMap.h"

namespace tacz::android {

struct BridgeReport {
    bool           moduleFound = false;
    bool           resolved    = false;
    bool           hooked      = false;
    std::uintptr_t moduleBase  = 0;
    std::uintptr_t update      = 0;
    std::size_t    candidates  = 0;
    std::string    error;
};

// Safe to call more than once; only the first call does work.
[[nodiscard]] BridgeReport initializeBridge(pl::log::Logger& logger);

[[nodiscard]] BridgeReport const& bridgeReport() noexcept;

// The parsed `libminecraftpe.so` mappings, or nullptr before initializeBridge() has run
// (or when the module was never found). Read-only; valid for the process lifetime.
[[nodiscard]] Module const* gameModule();

} // namespace tacz::android
