#include "client/gameplay/ClientInputHandoff.h"

#include <atomic>
#include <mutex>
#include "mc/deps/input/Mouse.h"
#include "mc/deps/input/MouseAction.h"
#include "mc/deps/input/MouseDevice.h"

namespace tacz::client::inputhandoff {
namespace {
std::recursive_mutex inputMutex;
std::atomic<bool> handoffEnabled{true};
thread_local bool syntheticRelease = false;
}

std::recursive_mutex& mutex() { return inputMutex; }
bool synthetic() { return syntheticRelease; }
bool enabled() { return handoffEnabled.load(); }
void pressVanilla(char button) {
    std::lock_guard lock(inputMutex);
    if (syntheticRelease) return;
    struct PressScope {
        PressScope() { syntheticRelease = true; }
        ~PressScope() { syntheticRelease = false; }
    } scope;
    // Mirror releaseVanilla: emit synthetic MouseAction::DataDown past our MouseInputEvent gate.
    auto& mouse = Mouse::_instance();
    mouse.feed(button, MouseAction::DataDown, mouse._x, mouse._y, 0, 0, true);
}
void releaseVanilla(char button) {
    std::lock_guard lock(inputMutex);
    if (syntheticRelease) return;
    struct ReleaseScope {
        ReleaseScope() { syntheticRelease = true; }
        ~ReleaseScope() { syntheticRelease = false; }
    } scope;
    // Mouse.h:14 and MouseDevice.h:15-16,29-30 (LL 26.60 SDK).
    auto& mouse = Mouse::_instance();
    mouse.feed(button, MouseAction::DataUp, mouse._x, mouse._y, 0, 0, true);
}
void enable() {
    handoffEnabled = true;
}
void disable() {}
} // namespace tacz::client::inputhandoff
