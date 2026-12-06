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
    bool   fireSelectEdge = false;

    void setTrigger(bool held) { triggerHeld = held; }
    void setAim(bool held) { aimHeld = held; }
    // Call once per press; the edge is consumed by the next tick.
    void pressReload() { reloadEdge = true; }
    void pressFireSelect() { fireSelectEdge = true; }

    // Consumes the reload edge.
    [[nodiscard]] bool takeReload() {
        bool value = reloadEdge;
        reloadEdge = false;
        return value;
    }

    [[nodiscard]] bool takeFireSelect() {
        bool value = fireSelectEdge;
        fireSelectEdge = false;
        return value;
    }
};

// Process-wide input state.
//
// The touch/key callbacks (`pl::input`) and the on-screen buttons
// (`pl::modmenu`) both write here; the client tick reads it. It is one object rather
// than one per source so pressing the fire button and later re-binding a key can never
// disagree about whether the trigger is held.
[[nodiscard]] TriggerState& liveInput();

} // namespace tacz::android
