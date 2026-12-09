#pragma once

#include <cstdint>
#include <string_view>

namespace tacz::android {
struct Module;

// Experimental M17-style CommandRequestPacket -> /scriptevent bridge.
// The caller must be the live ClientInstance update callback. Never queue engine
// pointers across frames. Resolving signatures is not device/ABI validation.
void setScriptBridgeJavaVm(void* vm) noexcept;
[[nodiscard]] bool initializeScriptEventBridge(Module const& module) noexcept;
[[nodiscard]] bool scriptBridgeHudReady() noexcept;
[[nodiscard]] bool sendScriptEvent(void* client, std::uintptr_t clientVtable,
                                   std::string_view command) noexcept;
} // namespace tacz::android
