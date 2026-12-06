#pragma once

#include <cstdint>
#include <mutex>

namespace tacz::android {

struct SessionInput {
    bool   triggerHeld = false;
    // Retains a complete tap that occurred between client ticks.
    bool   triggerPressed = false;
    // A release is retained even if another press occurs before the next tick.
    bool   triggerReleased = false;
    bool   aiming      = false;
    bool   reload      = false;
    bool   fireSelect  = false;
    bool   autoReload  = false;
    bool   sneaking    = false;
    bool   crawling    = false;
    bool   sprinting   = false;
    bool   onGround    = true;
    bool   inWater     = false;
    double speedPerTick = 0;
};

// UI/key callbacks and client ticks may run on different threads. Snapshot the held
// values and consume edges under the same lock, so callbacks cannot race with a tick.
class TriggerState {
public:
    void setTrigger(bool held) {
        std::lock_guard lock(mutex_);
        if (!triggerHeld_ && held) triggerPressed_ = true;
        if (triggerHeld_ && !held) triggerReleased_ = true;
        triggerHeld_ = held;
    }
    void setAim(bool held) { std::lock_guard lock(mutex_); aimHeld_ = held; }
    void toggleAim() { std::lock_guard lock(mutex_); aimHeld_ = !aimHeld_; }
    // Capture the configured interaction mode on the down edge. A setting change
    // during a press cannot leave a hold stuck, and independent sources release safely.
    void setAimSource(unsigned sourceMask, bool down, bool holdToAim) {
        if (sourceMask == 0) return;
        std::lock_guard lock(mutex_);
        bool const wasDown = (aimPressedSources_ & sourceMask) != 0;
        if (down && !wasDown) {
            aimPressedSources_ |= sourceMask;
            if (holdToAim) aimHoldSources_ |= sourceMask;
            else aimHeld_ = !aimHeld_;
        } else if (!down && wasDown) {
            aimPressedSources_ &= ~sourceMask;
            aimHoldSources_ &= ~sourceMask;
        }
    }
    void pressReload() { std::lock_guard lock(mutex_); reloadEdge_ = true; }
    void pressFireSelect() { std::lock_guard lock(mutex_); fireSelectEdge_ = true; }
    void setReloadKey(bool down) {
        std::lock_guard lock(mutex_);
        if (down && !reloadKeyDown_) reloadEdge_ = true;
        reloadKeyDown_ = down;
    }
    void setFireSelectKey(bool down) {
        std::lock_guard lock(mutex_);
        if (down && !fireSelectKeyDown_) fireSelectEdge_ = true;
        fireSelectKeyDown_ = down;
    }
    [[nodiscard]] bool triggerHeld() const { std::lock_guard lock(mutex_); return triggerHeld_; }
    [[nodiscard]] bool aimHeld() const { std::lock_guard lock(mutex_); return aimHeld_ || aimHoldSources_ != 0; }
    [[nodiscard]] bool takeReload() {
        std::lock_guard lock(mutex_);
        bool const value = reloadEdge_; reloadEdge_ = false; return value;
    }
    [[nodiscard]] bool takeFireSelect() {
        std::lock_guard lock(mutex_);
        bool const value = fireSelectEdge_; fireSelectEdge_ = false; return value;
    }
    [[nodiscard]] SessionInput consume() {
        std::lock_guard lock(mutex_);
        SessionInput result;
        result.triggerHeld = triggerHeld_;
        result.triggerPressed = triggerPressed_;
        result.triggerReleased = triggerReleased_;
        result.aiming = aimHeld_ || aimHoldSources_ != 0;
        result.reload = reloadEdge_;
        result.fireSelect = fireSelectEdge_;
        triggerPressed_ = triggerReleased_ = reloadEdge_ = fireSelectEdge_ = false;
        return result;
    }
    void reset() {
        std::lock_guard lock(mutex_);
        triggerHeld_ = triggerPressed_ = triggerReleased_ = aimHeld_ = false;
        reloadEdge_ = fireSelectEdge_ = false;
        aimPressedSources_ = aimHoldSources_ = 0;
        reloadKeyDown_ = fireSelectKeyDown_ = false;
    }
private:
    mutable std::mutex mutex_;
    bool triggerHeld_ = false;
    bool triggerPressed_ = false;
    bool triggerReleased_ = false;
    bool aimHeld_ = false;
    unsigned aimPressedSources_ = 0;
    unsigned aimHoldSources_ = 0;
    bool reloadEdge_ = false;
    bool fireSelectEdge_ = false;
    bool reloadKeyDown_ = false;
    bool fireSelectKeyDown_ = false;
};

// Android KeyEvent codes: B=30, G=35, R=46. Returns true only for bound keys.
[[nodiscard]] bool handleGunKey(TriggerState& input, int keyCode, bool down, bool holdToAim);
[[nodiscard]] TriggerState& liveInput();
} // namespace tacz::android
