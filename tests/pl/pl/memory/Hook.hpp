#pragma once
// Host-only stand-in for the preloader hook API. No machine code is patched.
namespace pl::memory {
using FuncPtr = void*;
enum class HookPriority : int { Highest = 0, High = 100, Normal = 200, Low = 300, Lowest = 400 };
int hook(FuncPtr target, FuncPtr detour, FuncPtr* original, HookPriority priority = HookPriority::Normal);
namespace test { FuncPtr installedDetour(); }
}
