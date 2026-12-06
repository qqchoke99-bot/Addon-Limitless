#include "android/HeldItemProbe.h"

#include <limits>
#include <vector>

#include "android/ClientInstance.h"
#include "android/ClientVtableProbe.h"
#include "android/ModuleMap.h"
#include "android/PlayerAccessorSignatures.h"
#include "android/ClientAccessorSignatures.h"
#include "android/SignatureScanner.h"
#if defined(__linux__)
#include <sys/syscall.h>
#include <sys/uio.h>
#include <unistd.h>
#endif

namespace tacz::android {
namespace {
template <class T>
bool readAt(HeldItemProbeMemory const& memory, std::uintptr_t base, std::size_t offset, T& result) {
    return memory.read && base && offset <= std::numeric_limits<std::uintptr_t>::max() - base &&
           memory.read(base + offset, &result, sizeof(result));
}
} // namespace

bool safeReadProcessMemory(std::uintptr_t source, void* destination, std::size_t size) {
#if defined(__linux__) && defined(SYS_process_vm_readv)
    if (!source || !destination || !size) return false;
#if defined(__aarch64__) && defined(__ANDROID__)
    // Bedrock uses tagged heap pointers. Linux's remote iovec addresses are untagged.
    source &= UINT64_C(0x00ffffffffffffff);
#endif
    iovec local{destination, size};
    iovec remote{reinterpret_cast<void*>(source), size};
    auto const n = syscall(SYS_process_vm_readv, getpid(), &local, 1UL, &remote, 1UL, 0UL);
    return n >= 0 && static_cast<std::size_t>(n) == size;
#else
    (void)source; (void)destination; (void)size;
    return false;
#endif
}

HeldItemProbeBindings resolveHeldItemProbe(Module const& module, ClientInstanceVtable const& client) {
    HeldItemProbeBindings out;
    if (!client.addressPoint || !client.candidateLocalPlayer) return out;
    auto const liveUnique = [&](std::string_view signature) -> std::uintptr_t {
        auto pattern = parsePattern(signature);
        if (!isValid(pattern)) return 0;
        auto hits = locatePattern(module, pattern);
        if (hits.size() != 1 || !module.containsExecutable(hits[0], pattern.bytes.size())) return 0;
        // locatePattern can translate a clean file mapping even if the loaded code
        // was patched. Re-check the actual loaded bytes before permitting a call.
        std::vector<std::uint8_t> actual(pattern.bytes.size());
        if (!safeReadProcessMemory(hits[0], actual.data(), actual.size()) ||
            !matchesAt(actual, 0, pattern)) return 0;
        return hits[0];
    };
    auto playerGetter = liveUnique(kClientPlayerSignature);
    auto carried = liveUnique(kPlayerCarriedItemSignature);
    auto rawName = liveUnique(kItemRawNameSignature);
    if (!playerGetter || playerGetter != client.candidateLocalPlayer || !carried || !rawName)
        return out;
    std::vector<MemoryView::Range> ranges;
    for (auto const* range : module.readableRanges())
        ranges.push_back({range->start, range->end, range->executable});
    auto const players = probePlayerVtables({ranges.data(), ranges.size()}, carried);
    if (players.size() != 1) return out;
    out.clientVtable = client.addressPoint;
    out.playerVtable = players[0].addressPoint;
    out.getPlayer = reinterpret_cast<decltype(out.getPlayer)>(playerGetter);
    out.getCarriedItem = reinterpret_cast<decltype(out.getCarriedItem)>(carried);
    out.getRawName = reinterpret_cast<decltype(out.getRawName)>(rawName);
    return out;
}

HeldItemProbeResult probeHeldItem(void* liveClient, HeldItemProbeBindings const& b,
                                 HeldItemProbeMemory const& m) {
    using S = HeldItemProbeStatus;
    if (!liveClient || !b.clientVtable || !b.playerVtable || !b.getPlayer ||
        !b.getCarriedItem || !b.getRawName || !m.read || !m.moduleReadable || !m.executable)
        return {S::Unavailable, {}};
    std::uintptr_t vptr = 0;
    if (!readAt(m, reinterpret_cast<std::uintptr_t>(liveClient), 0, vptr) || vptr != b.clientVtable)
        return {S::InvalidClient, {}};
    void* const player = b.getPlayer(liveClient);
    if (!player) return {S::NoPlayer, {}};
    auto const playerAddress = reinterpret_cast<std::uintptr_t>(player);
    if (!readAt(m, playerAddress, 0, vptr) || vptr != b.playerVtable)
        return {S::InvalidPlayer, {}};

    // Observed 26.62.01 slot-78 implementation accesses player+0x590, checks
    // inventory+0xb0, then dispatches container vtable slot 8. Do not call it
    // when those inputs are absent/unreadable, or if its target is not game code.
    std::uintptr_t inventory = 0;
    unsigned char inactive = 0;
    if (!readAt(m, playerAddress, 0x590, inventory) || !inventory ||
        !readAt(m, inventory, 0xb0, inactive)) return {S::InventoryUnavailable, {}};
    if (inactive) return {S::Empty, {}};
    std::uintptr_t container = 0, table = 0, method = 0;
    int selected = -1;
    if (!readAt(m, inventory, 0xb8, container) || !container ||
        !readAt(m, inventory, 0x10, selected) || selected < 0 || selected > 8 ||
        !readAt(m, container, 0, table) || !m.moduleReadable(table, 0x48) ||
        !readAt(m, table, 0x40, method) || !m.executable(method, 4))
        return {S::InventoryUnavailable, {}};
    void const* const stack = b.getCarriedItem(player);
    if (!stack) return {S::InvalidStack, {}};
    auto const stackAddress = reinterpret_cast<std::uintptr_t>(stack);
    std::uintptr_t item = 0;
    if (!readAt(m, stackAddress, 0, vptr) || !m.moduleReadable(vptr, sizeof(vptr)) ||
        !readAt(m, stackAddress, 8, item)) return {S::InvalidStack, {}};
    if (!item) return {S::Empty, {}};
    std::uintptr_t itemObject = 0, itemVptr = 0;
    if (!readAt(m, item, 0, itemObject)) return {S::InvalidStack, {}};
    if (!itemObject) return {S::Empty, {}};
    if (!readAt(m, itemObject, 0, itemVptr) ||
        !m.moduleReadable(itemVptr, sizeof(itemVptr))) return {S::InvalidStack, {}};
    // The identified candidate returns std::string using AArch64's hidden x8
    // return object. libc++ ABI/ownership still needs validation on the device.
    auto name = b.getRawName(stack);
    if (name.empty()) return {S::Empty, {}};
    if (name.size() > 512) return {S::InvalidStack, {}};
    return {S::Identified, std::move(name)};
}

char const* heldItemProbeStatusName(HeldItemProbeStatus status) {
    switch (status) {
    case HeldItemProbeStatus::Unavailable: return "unavailable";
    case HeldItemProbeStatus::InvalidClient: return "unexpected client vtable";
    case HeldItemProbeStatus::NoPlayer: return "no local player";
    case HeldItemProbeStatus::InvalidPlayer: return "unexpected player vtable";
    case HeldItemProbeStatus::InventoryUnavailable: return "inventory unavailable";
    case HeldItemProbeStatus::InvalidStack: return "invalid item stack";
    case HeldItemProbeStatus::Empty: return "empty hand";
    case HeldItemProbeStatus::Identified: return "item identified";
    }
    return "unknown";
}
} // namespace tacz::android
