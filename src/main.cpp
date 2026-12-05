// TaCZ Bedrock Android — LeviLauncher preload-native mod entry point.
//
// Milestone 1 (hybrid core): load the platform-independent TaCZ gun-pack core
// and make the pack data available to the Android gameplay layer. The Windows
// port's client/server halves are re-implemented on top of this core in later
// milestones (see docs/ROADMAP.md).

#include <pl/Mod.hpp>
#include <pl/Logger.hpp>

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "core/pack/GunPackLoader.h"

namespace {

namespace fs = std::filesystem;

std::vector<fs::path> packSearchPaths(pl::mod::ModContext& context) {
    std::vector<fs::path> paths;
    auto add = [&paths](fs::path candidate) {
        if (!candidate.empty()) {
            paths.push_back(std::move(candidate));
        }
    };
    // Bundled inside the levipack: <mod root>/data/gunpacks.
    add(context.dataDir() / "gunpacks");
    // Hand-installed layout: <mod root>/gunpacks.
    add(context.modRootPath() / "gunpacks");
    // External storage layout used by the Java/BDS packs.
    add(fs::path("/sdcard/games/tacz/gunpacks"));
    add(fs::path("/sdcard/Android/data/com.mojang.minecraftpe/files/games/tacz/gunpacks"));
    return paths;
}

} // namespace

class TaczAndroidMod {
public:
    bool load(pl::mod::ModContext& context) {
        context.logger().info("TaCZ Android {}: load", TACZ_MOD_VERSION);
        return true;
    }

    bool enable(pl::mod::ModContext& context) {
        auto& logger = context.logger();
        logger.info("TaCZ Android {}: enable (mod dir {})", TACZ_MOD_VERSION,
                    context.modRootPath().string());

        registry_ = std::make_unique<tacz::pack::GunPackRegistry>();
        bool loadedAny = false;
        for (auto const& dir : packSearchPaths(context)) {
            std::error_code ec;
            if (!fs::is_directory(dir, ec) || ec) {
                continue;
            }
            logger.info("Scanning gun packs in {}", dir.string());
            registry_->loadFolder(
                    dir,
                    [&logger](std::string const& message) { logger.info("{}", message); },
                    [&logger](std::string const& message) { logger.warn("{}", message); });
            loadedAny = true;
        }

        if (!loadedAny) {
            logger.warn("No gun pack folder found; expected <mod dir>/data/gunpacks");
            return true;
        }

        logger.info("TaCZ: {} pack(s), {} gun(s), {} ammo type(s), {} attachment(s), {} block(s)",
                    registry_->packs().size(),
                    registry_->guns().size(),
                    registry_->ammos().size(),
                    registry_->attachments().size(),
                    registry_->blocks().size());
        if (!registry_->assetIssues().empty()) {
            logger.warn("TaCZ: {} gun(s) reported missing assets", registry_->assetIssues().size());
        }
        return true;
    }

    bool disable(pl::mod::ModContext& context) {
        context.logger().info("TaCZ Android: disable");
        registry_.reset();
        return true;
    }

    bool unload(pl::mod::ModContext& context) {
        context.logger().info("TaCZ Android: unload");
        registry_.reset();
        return true;
    }

    [[nodiscard]] tacz::pack::GunPackRegistry const* registry() const noexcept {
        return registry_.get();
    }

private:
    std::unique_ptr<tacz::pack::GunPackRegistry> registry_;
};

PL_REGISTER_MOD(TaczAndroidMod, TaczAndroidMod())
