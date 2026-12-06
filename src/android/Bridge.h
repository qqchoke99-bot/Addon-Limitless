// Android engine bridge bootstrap.
//
// Resolves the stripped engine entry points and installs the first hooks. Every
// later milestone (view-model, camera, input, ballistics, third person) builds
// on the per-tick callback established here.

#pragma once

#include <cstdint>
#include <string>

#include <pl/Logger.hpp>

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

} // namespace tacz::android
