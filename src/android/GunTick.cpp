#include "android/GunTick.h"

#include <chrono>
#include <memory>
#include <mutex>

#include <pl/Input.hpp>

#include "android/AndroidEnginePort.h"
#include "android/Bridge.h"
#include "android/ClientInstance.h"
#include "android/EnginePorts.h"
#include "android/GunButtons.h"
#include "android/GunSession.h"
#include "android/SessionInput.h"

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
        if (!event.isKeyDown) return false;
        auto& input = liveInput();
        switch (event.keyCode) {
        case 46: // KEYCODE_R
            input.pressReload();
            break;
        case 30: // KEYCODE_B — aim toggle
            input.setAim(!input.aimHeld);
            break;
        case 34: // KEYCODE_G — fire mode
            input.pressFireSelect();
            break;
        default:
            return false;
        }
        return true;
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

    // The call table is filled from what the bridge actually verified: the ClientInstance
    // vtable it located (slot 24 == update) and the executable image size. Every entry
    // that is not anchored like that stays empty on purpose — a wrong entry point is far
    // worse than a missing feature.
    EngineImage image;
    if (auto const* module = gameModule(); module != nullptr) {
        image.base                 = module->base();
        image.hasExecutableMapping = module->hasExecutableMapping();
        for (auto const* range : module->readableRanges()) {
            if (range->executable) image.executableSize = range->size();
        }
        auto const vtable = resolveClientInstanceVtable(*module, clientUpdateAddress());
        if (vtable.resolved) {
            image.vtableOrigin   = vtable.origin;
            image.getRegion      = vtable.getRegion;
            image.getLocalPlayer = vtable.getLocalPlayer;
        } else {
            logger.warn("TaCZ: ClientInstance vtable unresolved: {}", vtable.error);
        }
        image.getPosition = resolveLocalPlayerPosition(*module);
    }
    auto const report = resolveEngineCalls(image, state.calls);
    logger.info("TaCZ: {}", report.detail);

    state.port    = std::make_unique<AndroidEnginePort>(state.calls, nullptr, packs, logger);
    state.session = std::make_unique<GunSession>(*state.port, packs);
}

void onClientTick(void* clientInstance) {
    auto& state = GunTickState::instance();
    std::lock_guard lock(state.mutex);
    if (state.session == nullptr) return;

    ++state.ticks;
    state.port->setClientInstance(clientInstance);

    auto& trigger = liveInput();
    SessionInput input;
    input.triggerHeld = trigger.triggerHeld;
    input.aiming      = trigger.aimHeld;
    input.reload      = trigger.takeReload();
    input.fireSelect  = trigger.takeFireSelect();

    auto const result = state.session->tick(nowMs(), input);

    state.report.active      = state.session->runtime() != nullptr;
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

GunTickReport const& gunTickReport() {
    return GunTickState::instance().report;
}

} // namespace tacz::android
