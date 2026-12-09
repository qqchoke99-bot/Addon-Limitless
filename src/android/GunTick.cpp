#include "android/GunTick.h"

#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>

#include <pl/Input.hpp>

#include "android/AndroidEnginePort.h"
#include "android/Bridge.h"
#include "android/ClientInstance.h"
#include "android/ClientVtableProbe.h"
#include "android/EnginePorts.h"
#include "android/GunSession.h"
#include "android/HeldItemProbe.h"
#include "android/HeldGunIdentity.h"
#include "android/SessionInput.h"
#include "config/RuntimeConfig.h"

#if defined(__ANDROID__) && defined(__aarch64__)
static_assert(sizeof(pl::input::KeyEvent) == 12);
#endif

namespace tacz::android {
namespace {

std::atomic<bool> sHeldProbeEnabled{false};

struct GunTickState {
    std::mutex                           mutex;
    pl::log::Logger*                     logger = nullptr;
    EngineCallTable                      calls;
    std::unique_ptr<AndroidEnginePort>   port;
    std::unique_ptr<GunSession>          session;
    tacz::pack::GunPackRegistry const*   packs = nullptr;
    bool                                 moduleEnabled = true;
    GunTickReport                        report;
    std::uint64_t                        ticks = 0;
    bool                                 inputsRegistered = false;
    std::uintptr_t                       clientAddressPoint = 0;
    void*                                lastProbedClient = nullptr;
    Module const*                         module = nullptr;
    HeldItemProbeBindings                heldProbe;
    std::unique_ptr<HeldGunIdentityIndex> probeIdentities;
    HeldItemProbeStatus                  probeStatus = HeldItemProbeStatus::Unavailable;
    GunTagProbeStatus                    probeTagStatus = GunTagProbeStatus::Unavailable;
    nlohmann::json                       probeTagFields = nlohmann::json::object();
    std::string                          probeName;
    bool                                 probeReported = false;
    std::int64_t                         lastProbeMs = -1;
    std::int64_t                         lastLogMs = -1;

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
    (void)logger;
    registerKeyInputs();
    state.inputsRegistered = true;
}

void initializeGunTick(pl::log::Logger& logger, tacz::pack::GunPackRegistry const& packs) {
    auto& state = GunTickState::instance();
    std::lock_guard lock(state.mutex);
    if (state.port != nullptr) return;

    state.logger = &logger;
    std::vector<tacz::pack::ResourceId> gunIds;
    gunIds.reserve(packs.guns().size());
    for (auto const& [id, entry] : packs.guns()) { (void)entry; gunIds.push_back(id); }
    state.probeIdentities = std::make_unique<HeldGunIdentityIndex>(gunIds);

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
        state.module = module;
        auto const vtable = resolveClientInstanceVtable(*module, clientUpdateAddress());
        state.heldProbe = resolveHeldItemProbe(*module, vtable);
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

    state.port = std::make_unique<AndroidEnginePort>(state.calls, nullptr, packs, logger);
    state.packs = &packs;
    if (state.moduleEnabled) state.session = std::make_unique<GunSession>(*state.port, packs);
    liveInput().setEnabled(false);
    state.report.initialized = true;
}

void setGunModuleEnabled(bool enabled) {
    auto& state = GunTickState::instance();
    std::lock_guard lock(state.mutex);
    state.moduleEnabled = enabled;
    if (!enabled) {
        // A stale held/reload/trigger edge or burst must not resume after a toggle.
        liveInput().setEnabled(false);
        state.session.reset();
        state.report.active = state.report.fired = false;
        state.report.projectiles = state.report.entityHits = state.report.blockHits = 0;
        state.report.status = "disabled in Mod Menu";
    }
}

bool gunModuleEnabled() {
    auto& state = GunTickState::instance();
    std::lock_guard lock(state.mutex);
    return state.moduleEnabled;
}

void shutdownGunTick() {
    auto& state = GunTickState::instance();
    std::lock_guard lock(state.mutex);
    // Session holds references to the port and registry; destroy it first.
    liveInput().setEnabled(false);
    state.session.reset();
    state.port.reset();
    state.packs = nullptr;
    state.calls = EngineCallTable{};
    state.report = GunTickReport{};
    state.logger = nullptr;
    state.ticks = 0;
    state.clientAddressPoint = 0;
    state.lastProbedClient = nullptr;
    state.module = nullptr;
    state.heldProbe = {};
    state.probeIdentities.reset();
    state.probeStatus = HeldItemProbeStatus::Unavailable;
    state.probeTagStatus = GunTagProbeStatus::Unavailable;
    state.probeTagFields = nlohmann::json::object();
    state.probeName.clear();
    state.probeReported = false;
    state.lastProbeMs = state.lastLogMs = -1;
}

void onClientTick(void* clientInstance) {
    auto& state = GunTickState::instance();
    std::lock_guard lock(state.mutex);
    if (!state.moduleEnabled || !state.port || !state.packs) return;
    if (!state.session) {
        state.session = std::make_unique<GunSession>(*state.port, *state.packs);
        state.lastLogMs = -1;
    }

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
    auto const time = nowMs();
    if (sHeldProbeEnabled.load(std::memory_order_relaxed) && state.module &&
        (state.lastProbeMs < 0 || time - state.lastProbeMs >= 250)) {
        state.lastProbeMs = time;
        auto const* module = state.module;
        HeldItemProbeMemory memory{
            safeReadProcessMemory,
            [module](std::uintptr_t address, std::size_t size) {
                for (auto const& r : module->ranges)
                    if (r.readable && address >= r.start && address <= r.end && size <= r.end - address)
                        return true;
                return false;
            },
            [module](std::uintptr_t address, std::size_t size) {
                return module->containsExecutable(address, size);
            }
        };
        auto const result = probeHeldItem(clientInstance, state.heldProbe, memory);
        if (!state.probeReported || state.probeStatus != result.status || state.probeName != result.rawName ||
            state.probeTagStatus != result.tag.status || state.probeTagFields != result.tag.fields) {
            state.probeReported = true;
            state.probeStatus = result.status;
            state.probeName = result.rawName;
            state.probeTagStatus = result.tag.status;
            state.probeTagFields = result.tag.fields;
            if (state.logger) {
                auto const candidate = state.probeIdentities &&
                    (result.tag.status == GunTagProbeStatus::Snapshot ||
                     result.tag.status == GunTagProbeStatus::NoTag ||
                     result.tag.status == GunTagProbeStatus::Unavailable)
                    ? identifyProbedGun(*state.probeIdentities, result.rawName,
                        result.tag.status == GunTagProbeStatus::Snapshot ? result.tag.fields : nlohmann::json::object())
                    : std::nullopt;
                if (candidate) {
                    state.logger->info("TaCZ held-item probe: raw={} candidate={}{} tag={} {} (diagnostic only; firing disabled)",
                        result.rawName, candidate->id.toString(),
                        candidate->assumedNamespace ? " [namespace assumed]" : "",
                        gunTagProbeStatusName(result.tag.status), result.tag.fields.dump());
                } else {
                    state.logger->info("TaCZ held-item probe: {}{}{} tag={} {} (diagnostic only; firing disabled)",
                        heldItemProbeStatusName(result.status), result.rawName.empty() ? "" : ": ", result.rawName,
                        gunTagProbeStatusName(result.tag.status), result.tag.fields.dump());
                }
            }
        }
    } else if (!sHeldProbeEnabled.load(std::memory_order_relaxed)) {
        state.probeReported = false;
        state.lastProbeMs = -1;
    }

    auto input = liveInput().consume();
    input.autoReload = config::clientConfig().autoReload;

    auto const result = state.session->tick(time, input);

    state.report.active      = state.session->runtime() != nullptr;
    liveInput().setEnabled(state.report.active);
    state.report.fired       = result.fired;
    state.report.projectiles = result.projectilesSpawned;
    state.report.entityHits  = result.entityHits;
    state.report.blockHits   = result.blockHits;

    // ClientInstance::update may run faster than game ticks: rate-limit by time,
    // not hook count, to avoid flooding logcat during device testing.
    if (state.logger != nullptr && (state.lastLogMs < 0 || time - state.lastLogMs >= 5000)) {
        state.lastLogMs = time;
        state.report.status = state.session->statusLine();
        state.logger->info("TaCZ: {}", state.report.status);
    }
}

void setHeldItemProbeEnabled(bool enabled) noexcept {
    sHeldProbeEnabled.store(enabled, std::memory_order_relaxed);
}

bool heldItemProbeEnabled() noexcept {
    return sHeldProbeEnabled.load(std::memory_order_relaxed);
}

GunTickReport gunTickReport() {
    auto& state = GunTickState::instance();
    std::lock_guard lock(state.mutex);
    return state.report;
}

} // namespace tacz::android
