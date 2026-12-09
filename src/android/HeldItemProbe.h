#pragma once

// Experimental read-only probe of the selected ItemStack and candidate userdata.
// Only use during the live ClientInstance update callback. This cannot write NBT
// or enable gameplay, and its remaining native calls are unvalidated on-device.
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include "android/GunTagProbe.h"

namespace tacz::android {
struct Module;
struct ClientInstanceVtable;
struct HeldItemProbeBindings {
    std::uintptr_t clientVtable = 0;
    std::uintptr_t playerVtable = 0;
    void* (*getPlayer)(void*) = nullptr;
    void const* (*getCarriedItem)(void*) = nullptr;
    bool rawNameLayout = false; // exact target-specific name layout anchors matched
    std::uintptr_t compoundTagVtable = 0; // separately gated diagnostic only
};
struct HeldItemProbeMemory {
    // Implementations must return false for unreadable memory, without faulting.
    std::function<bool(std::uintptr_t, void*, std::size_t)> read;
    std::function<bool(std::uintptr_t, std::size_t)> moduleReadable;
    std::function<bool(std::uintptr_t, std::size_t)> executable;
};
enum class HeldItemProbeStatus {
    Unavailable, InvalidClient, NoPlayer, InvalidPlayer, InventoryUnavailable,
    InvalidStack, Empty, Identified
};
struct HeldItemProbeResult {
    HeldItemProbeStatus status = HeldItemProbeStatus::Unavailable;
    std::string rawName;
    GunTagProbeResult tag;
};
// All borrowed pointers stay inside the call. Exact live vtable anchors and the
// target build's currently observed inventory path are checked before calling.
// This reduces risk but does not prove engine object lifetime or ABI compatibility.
[[nodiscard]] HeldItemProbeResult probeHeldItem(void* liveClient,
    HeldItemProbeBindings const& bindings, HeldItemProbeMemory const& memory);
[[nodiscard]] char const* heldItemProbeStatusName(HeldItemProbeStatus status);

// Resolve independent image, vtable and live-code anchors. No methods are called
// here; an empty binding means the diagnostic cannot run on this image.
[[nodiscard]] HeldItemProbeBindings resolveHeldItemProbe(Module const& module,
                                                         ClientInstanceVtable const& client);

// Uses process_vm_readv on Android; false when unavailable. Tag bits are stripped
// for the kernel read only, while the original pointer is retained for engine calls.
[[nodiscard]] bool safeReadProcessMemory(std::uintptr_t source, void* destination, std::size_t size);
} // namespace tacz::android
