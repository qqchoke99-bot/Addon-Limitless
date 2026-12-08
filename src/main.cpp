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
#include <utility>
#include <vector>

#include "android/Bridge.h"
#include "android/ClientInstance.h"
#include "android/GunButtons.h"
#include "android/GunTick.h"
#include "android/ModSettings.h"
#include "android/WorldPackActivator.h"
#include "config/RuntimeConfig.h"
#include "core/pack/GunPackLoader.h"

// Sizes observed in the supplied 1.7.2 preloader's AArch64 DWARF. A matching
// size alone is not full ABI validation; it guards accidental SDK/layout drift.
#if defined(__ANDROID__) && defined(__aarch64__)
static_assert(sizeof(pl::mod::ModInfo) == 240);
static_assert(sizeof(pl::mod::ModContext) == 256);
static_assert(sizeof(pl::mod::ModRegistration) == 40);
#endif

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

// Background pack scan state.
//
// This deliberately lives outside TaczAndroidMod. pl::mod::detail::materializeModInstance
// move-constructs the registered instance into a function-local static and then destroys
// the temporary, so a mutex/thread member on the mod object is null/empty in that
// moved-from temporary — a destructor touching it dereferences null (observed on device
// as SIGSEGV in pthread_mutex_lock during PLGetModRegistration). Keeping the state here
// leaves the mod object trivially movable with a no-op destructor.
struct PackLoadState {
    std::mutex                                   mutex;
    std::unique_ptr<tacz::pack::GunPackRegistry> registry;
    std::thread                                  loader;
    std::thread                                  bridge;
    bool                                         started = false;
    bool                                         stopping = false;

    ~PackLoadState() {
        joinStartedLoader();
        joinBridge();
    }

    // Moves the worker thread out and joins it. Must be called WITHOUT holding
    // `mutex`: the worker locks `mutex` when it publishes the registry.
    void joinStartedLoader() { auto thread = takeLoader(); joinThread(thread); }

    void joinBridge() { auto thread = takeBridge(); joinThread(thread); }

    [[nodiscard]] std::thread takeLoader() {
        std::lock_guard lock(mutex);
        return std::move(loader);
    }

    [[nodiscard]] std::thread takeBridge() {
        std::lock_guard lock(mutex);
        return std::move(bridge);
    }

    static void joinThread(std::thread& thread) {
        auto owned = std::move(thread);
        if (owned.joinable()) {
            owned.join();
        }
    }

    [[nodiscard]] tacz::pack::GunPackRegistry const* get() const { return registry.get(); }
};

PackLoadState& packLoadState() {
    static PackLoadState state;
    return state;
}

void runPackLoad(pl::log::Logger& logger, std::vector<fs::path> paths, fs::path modRootPath) {
    // Bedrock has no global behavior-pack list, so the behavior pack that declares
    // every `tacz:*` item must be referenced by each world. Do this before the
    // worlds load; it is idempotent and only touches this mod's own packs.
    auto const activation = tacz::android::activateBundledBehaviorPacks(logger, modRootPath);
    logger.info("TaCZ: pack activation: {} world(s) scanned, {} updated, "
                "{} behavior reference(s) added, {} resource reference(s) added, "
                "{} version mismatch(es), {} expected installed pack(s) not found",
                activation.worldsScanned, activation.worldsUpdated,
                activation.behaviorPacksActivated, activation.resourcePacksActivated,
                activation.versionMismatches, activation.installedPacksMissing);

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

    auto& state = packLoadState();
    // The bridge must finish before the session consumes its module and hook
    // address. enable() starts the bridge before this worker while holding mutex.
    state.joinBridge();
    {
        std::lock_guard lock(state.mutex);
        if (state.stopping) return;
        state.registry = std::move(registry);
        // Hold the lifecycle lock across attachment so disable cannot destroy the
        // registry between the stop check and session initialization.
        if (tacz::android::bridgeReport().hooked) {
            tacz::android::attachGunSession(logger, *state.registry);
            logger.info("TaCZ: gun session attached to the client tick");
        } else {
            logger.warn("TaCZ: bridge unavailable; gun session remains detached");
        }
    }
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

        // The client config is what the session and the HUD read; it lives next to the
        // mod so a re-import of the .levipack keeps the player's settings.
        auto const configDir = context.modRootPath() / "config";
        tacz::config::initializeServer(configDir);
        tacz::config::initializeClient(configDir);
        // M11 on Android: the launcher's own Mod Menu is the settings UI, so nothing has
        // to be drawn by the mod.
        // The module's declared default is enabled, independently of any prior
        // enable/disable lifecycle. Menu callbacks may turn it off afterwards.
        tacz::android::setGunModuleEnabled(true);
        bool const menuRegistered = tacz::android::registerModMenu(logger);
        // Input registration is process-lifetime, but menu buttons belong to the
        // module's enable lifecycle. Do not create orphan buttons if it was rejected.
        tacz::android::registerGunInput(logger);
        if (menuRegistered) tacz::android::registerGunButtons(logger);

        // FolderPack slurps every file of the pack into memory (the 107 MB default
        // pack is ~4200 files) and then parses ~1000 JSON documents. That takes
        // seconds, and the launcher loads mods on a pooled thread, so it must not
        // run inline. Scan in the background and publish the registry when ready.
        auto& state = packLoadState();
        state.joinStartedLoader();

        std::lock_guard lock(state.mutex);
        if (state.started) {
            return true;
        }
        // ModContext::logger() returns the process-wide Logger owned by
        // pl::log::Logger::getOrCreate(), so the reference stays valid after
        // enable() returns and may be used from the loader thread.
        state.stopping = false;
        // Publish the bridge thread before starting the loader. The loader joins
        // it before reading bridge state, avoiding a partially initialized module.
        state.bridge = std::thread([&logger]() {
            auto const report = tacz::android::initializeBridge(logger);
            if (!report.hooked) {
                logger.warn("TaCZ bridge incomplete: {}", report.error);
            }
        });
        state.loader = std::thread([&logger, paths = packSearchPaths(context),
                                    modRootPath = context.modRootPath()]() mutable {
            runPackLoad(logger, std::move(paths), std::move(modRootPath));
        });
        state.started = true;

        return true;
    }

    bool disable(pl::mod::ModContext& context) {
        context.logger().info("TaCZ Android: disable");
        auto& state = packLoadState();
        {
            std::lock_guard lock(state.mutex);
            state.stopping = true;
        }
        tacz::android::setGunModuleEnabled(false);
        tacz::android::detachGunSession();
        state.joinStartedLoader();
        state.joinBridge();
        tacz::android::unregisterGunButtons();
        tacz::android::unregisterModMenu();
        std::lock_guard lock(state.mutex);
        state.registry.reset();
        state.started = false;
        return true;
    }

    bool unload(pl::mod::ModContext& context) {
        context.logger().info("TaCZ Android: unload");
        auto& state = packLoadState();
        {
            std::lock_guard lock(state.mutex);
            state.stopping = true;
        }
        tacz::android::setGunModuleEnabled(false);
        tacz::android::detachGunSession();
        state.joinStartedLoader();
        state.joinBridge();
        tacz::android::unregisterGunButtons();
        tacz::android::unregisterModMenu();
        std::lock_guard lock(state.mutex);
        state.registry.reset();
        state.started = false;
        return true;
    }

    // Valid until the next disable()/unload(); callers must not hold it across
    // those.
    [[nodiscard]] tacz::pack::GunPackRegistry const* registry() const {
        auto& state = packLoadState();
        std::lock_guard lock(state.mutex);
        return state.get();
    }
};

PL_REGISTER_MOD(TaczAndroidMod, TaczAndroidMod())
