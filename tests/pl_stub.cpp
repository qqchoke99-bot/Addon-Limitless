// Host definitions for the preloader API the Android sources reference.
//
// Only the pieces the host build actually links are defined: registering input
// callbacks, and the log print entry point (which is silenced).

#include <android/log.h>

#include <pl/Input.hpp>

#include <cstdarg>

extern "C" int __android_log_print(int, char const*, char const*, ...) {
    return 0;
}

namespace pl::input {
namespace {
TouchCallback sTouch;
KeyCallback   sKey;
} // namespace

void registerTouchCallback(TouchCallback callback) { sTouch = std::move(callback); }
void registerKeyCallback(KeyCallback callback) { sKey = std::move(callback); }

} // namespace pl::input

#include <pl/memory/Hook.hpp>
namespace pl::memory {
namespace { FuncPtr sDetour = nullptr; }
int hook(FuncPtr target, FuncPtr detour, FuncPtr* original, HookPriority) {
    sDetour = detour;
    *original = target;
    return 0;
}
namespace test { FuncPtr installedDetour() { return sDetour; } }
}
