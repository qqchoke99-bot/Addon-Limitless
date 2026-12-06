#include "android/GunTick.h"

#include <chrono>
#include <memory>
#include <mutex>

#include <pl/Input.hpp>

#include "android/AndroidEnginePort.h"
#include "android/Bridge.h"
#include "android/ClientInstance.h"
#include "android/ClientVtableProbe.h"
#include "android/EnginePorts.h"
#include "android/GunButtons.h"
#include "android/GunSession.h"
#include "android/SessionInput.h"
#include "config/RuntimeConfig.h"

namespace tacz::android {
namespace {

struct GunTickState {
    std::mutex                           mutex;
    pl::log::Logger*                     logger = nullptr;
    EngineCallTable                      calls;
    std::unique_ptr<AndroidEnginePort>   port;
    std::unique_ptr<GunSession>          session;
    GunTickReport                        report;
    std::uint64_t                        ticks = 0;
    bool                                 inputsRegistered = false;
    std::uintptr_t                       clientAddressPoint = 0;
    void*                                lastProbedClient = nullptr;

    static GunTickState& instance() {
        static GunTickState state;
        return state;
    }
};

std::int64_t nowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

// Physical keys, for a keyboard attached to the tablet or a controller mapping.
//
// There is deliberately no touch callback: `pl::input` delivers every touch on the
// screen, including taps on the game's own menus, and treating any of them as "fire"
// would shoot whenever the player opened the inventory. The gun controls are the
// on-screen buttons registered in GunButtons.cpp instead.
void registerKeyInputs() {
    pl::input::registerKeyCallback([](pl::input::KeyEvent const& event) {
        return handleGunKey(liveInput(), event.keyCode, event.isKeyDown,
                            config::clientConfig().holdToAim);
    });
}

} // namespace

void registerGunInput(pl::log::Logger& logger) {
    auto& state = GunTickState::instance();
    std::lock_guard lock(state.mutex);
    if (state.inputsRegistered) return;
    registerKeyInputs();
    registerGunButtons(logger);
    state.inputsRegistered = true;
}

void initializeGunTick(pl::log::Logger& logger, tacz::pack::GunPackRegistry const& packs) {
    auto& state = GunTickState::instance();
    std::lock_guard lock(state.mutex);
    if (state.session != nullptr) return;

    state.logger = &logger;

    // Unverified engine accessors remain disabled until their ABI is established.
    EngineImage image;
    if (auto const* module = gameModule(); module != nullptr) {
        image.base                 = module->base();
        image.hasExecutableMapping = module->hasExecutableMapping();
        image.ranges = module->ranges.data();
        image.rangeCount = module->ranges.size();
        for (auto const* range : module->readableRanges()) {
            if (range->executable) image.executableSize = range->size();
        }
        auto const vtable = resolveClientInstanceVtable(*module, clientUpdateAddress());
        state.clientAddressPoint = vtable.addressPoint;
        if (vtable.resolved) {
            image.vtableOrigin   = vtable.origin;
            image.getRegion      = vtable.getRegion;
            image.getLocalPlayer = vtable.getLocalPlayer;
        } else {
            logger.warn("TaCZ: ClientInstance vtable: {} (candidates={}, address point={:#x})",
                        vtable.error, vtable.candidates, vtable.addressPoint);
        }
    }
    auto const report = resolveEngineCalls(image, state.calls);
    logger.info("TaCZ: {}", report.detail);

    state.port    = std::make_unique<AndroidEnginePort>(state.calls, nullptr, packs, logger);
    state.session = std::make_unique<GunSession>(*state.port, packs);
    liveInput().setEnabled(false);
    state.report.initialized = true;
}

void shutdownGunTick() {
    auto& state = GunTickState::instance();
    std::lock_guard lock(state.mutex);
    // Session holds references to the port and registry; destroy it first.
    liveInput().setEnabled(false);
    state.session.reset();
    state.port.reset();
    state.calls = EngineCallTable{};
    state.report = GunTickReport{};
    state.logger = nullptr;
    state.ticks = 0;
    state.clientAddressPoint = 0;
    state.lastProbedClient = nullptr;
}

void onClientTick(void* clientInstance) {
    auto& state = GunTickState::instance();
    std::lock_guard lock(state.mutex);
    if (state.session == nullptr) return;

    ++state.ticks;
    // The receiver is live here: it was just passed to the original update hook. Check
    // only its primary vptr, and only once per new receiver; do not call candidate slots.
    if (clientInstance && clientInstance != state.lastProbedClient && state.clientAddressPoint) {
        state.lastProbedClient = clientInstance;
        bool const matches = clientVptrMatches(clientInstance, state.clientAddressPoint);
        if (state.logger) state.logger->info(
            "TaCZ: live ClientInstance vptr {} diagnostic anchor; accessor calls remain disabled",
            matches ? "matches" : "does not match");
    }
    state.port->setClientInstance(clientInstance);

    auto input = liveInput().consume();
    input.autoReload = config::clientConfig().autoReload;

    auto const result = state.session->tick(nowMs(), input);

    state.report.active      = state.session->runtime() != nullptr;
    liveInput().setEnabled(state.report.active);
    state.report.fired       = result.fired;
    state.report.projectiles = result.projectilesSpawned;
    state.report.entityHits  = result.entityHits;
    state.report.blockHits   = result.blockHits;

    // One status line a second keeps logcat readable without hiding a state change.
    if (state.logger != nullptr && (state.ticks == 1 || state.ticks % 20 == 0)) {
        state.report.status = state.session->statusLine();
        state.logger->info("TaCZ: {}", state.report.status);
    }
}

GunTickReport gunTickReport() {
    auto& state = GunTickState::instance();
    std::lock_guard lock(state.mutex);
    return state.report;
}

} // namespace tacz::android
