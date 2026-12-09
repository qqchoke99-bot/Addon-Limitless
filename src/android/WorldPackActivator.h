// Activates the behavior/resource packs bundled inside this mod for every world.
//
// LeviLauncher's `BundledResourcePackInstaller` copies
// `<mod root>/resources/minecraft_{behavior,resource}_packs/*` into the game data
// directory and rewrites `global_resource_packs.json` — which only covers
// *resource* packs, and only if the game honours the global list. Bedrock has no
// global behavior-pack list at all (`global_behavior_packs.json` does not exist
// in 1.26.62), so a behavior pack has to be referenced by each world's
// `world_behavior_packs.json`. The Windows port never had to deal with this
// because LeviLamina loads the packs from the mod directory directly.
//
// Without this, the TaCZ packs are present on disk but inactive: the behavior
// pack declares every `tacz:*` item, and the resource pack supplies the icons
// and the `texts/*.lang` names, so an inactive resource pack shows raw lang
// keys and no item icons.
//
// Only packs from this mod's `resources/` tree with a matching installed UUID
// and version at the assumed root can be added. A world file is only rewritten
// when it is missing an entry. The active storage root is not always known;
// profile-local alternatives are reported without editing them. Existing entries
// with mismatched versions are reported but never automatically replaced. This is
// not proof the game has loaded the referenced pack.

#pragma once

#include <cstddef>
#include <filesystem>
#include <string>

#include <pl/Logger.hpp>

namespace tacz::android {

struct WorldPackActivation {
    std::size_t worldsScanned = 0;
    std::size_t worldsUpdated = 0;
    std::size_t behaviorPacksFound = 0;
    std::size_t resourcePacksFound = 0;
    std::size_t behaviorPacksActivated = 0; // newly added world-list entries
    std::size_t resourcePacksActivated = 0;
    std::size_t versionMismatches = 0; // existing matching UUID but different/invalid version
    std::size_t installedPacksMissing = 0; // bundled UUID/version not found under expected game-data root
    std::string error;
};

// Idempotent; safe to call more than once.
[[nodiscard]] WorldPackActivation activateBundledBehaviorPacks(
    pl::log::Logger&             logger,
    std::filesystem::path const& modRootPath
);

} // namespace tacz::android
