// Activates the behavior packs bundled inside this mod for every local world.
//
// LeviLauncher's `BundledResourcePackInstaller` copies
// `<mod root>/resources/minecraft_behavior_packs/*` into the game data directory
// and rewrites `global_resource_packs.json` — but that file only covers *resource*
// packs. Bedrock has no global behavior-pack list (`global_behavior_packs.json`
// does not exist in 1.26.62), so a behavior pack has to be referenced by each
// world's `world_behavior_packs.json`. The Windows port never had to deal with
// this because LeviLamina loads the packs from the mod directory directly.
//
// Without this, the TaCZ behavior pack (which declares every `tacz:*` item) is
// present on disk but inactive, and the game registers no TaCZ items at all.
//
// Only the packs that live inside this mod's own `resources/` tree are touched,
// and a world file is only rewritten when it is missing an entry.

#pragma once

#include <filesystem>
#include <string>

#include <pl/Logger.hpp>

namespace tacz::android {

struct WorldPackActivation {
    std::size_t worldsScanned = 0;
    std::size_t worldsUpdated = 0;
    std::size_t packsActivated = 0;
    std::size_t packsFound = 0;
    std::string error;
};

// Idempotent; safe to call more than once.
[[nodiscard]] WorldPackActivation activateBundledBehaviorPacks(
    pl::log::Logger&          logger,
    std::filesystem::path const& modRootPath
);

} // namespace tacz::android
