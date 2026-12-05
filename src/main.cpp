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
#include <mutex>
#include <string>
#include <thread>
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
    TaczAndroidMod() = default;
    // PL_REGISTER_MOD materializes the instance through materializeModInstance(),
    // which move-constructs the registered object, so the loader state has to be
    // movable (hence the indirected mutex/thread).
    TaczAndroidMod(TaczAndroidMod&&) = default;
    TaczAndroidMod& operator=(TaczAndroidMod&&) = default;
    ~TaczAndroidMod() { joinLoader(); }

    bool load(pl::mod::ModContext& context) {
        context.logger().info("TaCZ Android {}: load", TACZ_MOD_VERSION);
        return true;
    }

    bool enable(pl::mod::ModContext& context) {
        auto& logger = context.logger();
        logger.info("TaCZ Android {}: enable (mod dir {})", TACZ_MOD_VERSION,
                    context.modRootPath().string());

        // FolderPack slurps every file of the pack into memory (the 107 MB default
        // pack is ~4200 files) and then parses ~1000 JSON documents. On the main
        // thread that is a multi-second stall and Android ANRs the launcher
        // (input dispatch times out after ~5 s). Load in the background and
        // publish the registry once it is ready.
        joinLoader();
        auto paths = packSearchPaths(context);
        // ModContext::logger() hands out the process-wide Logger owned by
        // pl::log::Logger::getOrCreate(), so the reference stays valid after
        // enable() returns and may be used from the loader thread.
        auto loader = std::make_unique<std::thread>(
                [this, &logger, paths = std::move(paths)]() mutable {
                    runPackLoad(logger, std::move(paths));
                });
        std::lock_guard lock(*mutex_);
        loader_ = std::move(loader);
        return true;
    }

    bool disable(pl::mod::ModContext& context) {
        context.logger().info("TaCZ Android: disable");
        joinLoader();
        std::lock_guard lock(*mutex_);
        registry_.reset();
        return true;
    }

    bool unload(pl::mod::ModContext& context) {
        context.logger().info("TaCZ Android: unload");
        joinLoader();
        std::lock_guard lock(*mutex_);
        registry_.reset();
        return true;
    }

    [[nodiscard]] tacz::pack::GunPackRegistry const* registry() const {
        std::lock_guard lock(*mutex_);
        return registry_.get();
    }

private:
    void runPackLoad(pl::log::Logger& logger, std::vector<fs::path> paths) {
        auto registry = std::make_unique<tacz::pack::GunPackRegistry>();
        bool loadedAny = false;
        for (auto const& dir : paths) {
            std::error_code ec;
            if (!fs::is_directory(dir, ec) || ec) {
                continue;
            }
            logger.info("Scanning gun packs in {}", dir.string());
            registry->loadFolder(
                    dir,
                    [&logger](std::string const& message) { logger.info("{}", message); },
                    [&logger](std::string const& message) { logger.warn("{}", message); });
            loadedAny = true;
        }

        if (!loadedAny) {
            logger.warn("No gun pack folder found; expected <mod dir>/data/gunpacks");
        } else {
            logger.info("TaCZ: {} pack(s), {} gun(s), {} ammo type(s), {} attachment(s), {} block(s)",
                        registry->packs().size(),
                        registry->guns().size(),
                        registry->ammos().size(),
                        registry->attachments().size(),
                        registry->blocks().size());
            if (!registry->assetIssues().empty()) {
                // Most of these are vanilla `minecraft:` sounds the pack does not
                // ship; they are reported, not fatal.
                logger.warn("TaCZ: {} gun(s) reported missing assets (vanilla sounds are expected)",
                            registry->assetIssues().size());
            }
        }

        std::lock_guard lock(*mutex_);
        registry_ = std::move(registry);
    }

    void joinLoader() {
        std::unique_ptr<std::thread> loader;
        {
            std::lock_guard lock(*mutex_);
            loader = std::move(loader_);
        }
        if (loader && loader->joinable()) {
            loader->join();
        }
    }

    mutable std::unique_ptr<std::mutex> mutex_ = std::make_unique<std::mutex>();
    std::unique_ptr<std::thread>        loader_;
    std::unique_ptr<tacz::pack::GunPackRegistry> registry_;
};

PL_REGISTER_MOD(TaczAndroidMod, TaczAndroidMod())
