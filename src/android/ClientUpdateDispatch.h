#pragma once

namespace tacz::android {
// IClientInstance::update(bool, bool) returns bool. Keeping that value intact across
// a post-update callback is required by AArch64's return ABI.
using ClientUpdateFn = bool (*)(void*, bool, bool);
using ClientAfterUpdateFn = void (*)(void*);

// Do not let TaCZ callback exceptions escape through a native engine hook. The engine's
// original call is deliberately not swallowed; this wrapper preserves its semantics.
inline bool dispatchClientUpdate(ClientUpdateFn original, void* self, bool first, bool second,
                                 ClientAfterUpdateFn after) {
    if (!original) return false;
    bool const result = original(self, first, second);
    if (after) {
        try { after(self); } catch (...) { /* preserve engine return */ }
    }
    return result;
}
} // namespace tacz::android
