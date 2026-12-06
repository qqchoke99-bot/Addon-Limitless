#pragma once

// The player's intent for one client tick, filled by the Android input layer.
//
// The preloader gives us `pl::input::registerTouchCallback` / `registerKeyCallback`,
// which deliver raw key and touch events; turning those into "the trigger is held"
// is a few lines of state (`TriggerState`), kept here so the mapping is in one place
// and unit-testable.

#include <cstdint>

namespace tacz::android {

struct SessionInput {
    bool   triggerHeld = false;  // the primary action / attack control
    bool   aiming      = false;  // aim down sights
    bool   reload      = false;  // the reload control, edge-triggered by the caller
    bool   fireSelect  = false;  // cycle fire mode
    bool   sneaking    = false;
    bool   crawling    = false;
    bool   sprinting   = false;
    bool   onGround    = true;
    bool   inWater     = false;
    double speedPerTick = 0;
};

// Turns held/edge information into the per-tick flags above.
struct TriggerState {
    bool   triggerHeld = false;
    bool   aimHeld     = false;
    bool   reloadEdge  = false;

    void setTrigger(bool held) { triggerHeld = held; }
    void setAim(bool held) { aimHeld = held; }
    // Call once per press; the edge is consumed by the next tick.
    void pressReload() { reloadEdge = true; }

    // Consumes the reload edge.
    [[nodiscard]] bool takeReload() {
        bool value = reloadEdge;
        reloadEdge = false;
        return value;
    }
};

} // namespace tacz::android
