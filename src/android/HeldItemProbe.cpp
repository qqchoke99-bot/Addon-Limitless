#include "android/HeldItemProbe.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <vector>

#include "android/ClientInstance.h"
#include "android/ClientVtableProbe.h"
#include "android/ModuleMap.h"
#include "android/PlayerAccessorSignatures.h"
#include "android/ClientAccessorSignatures.h"
#include "android/GunTagLayoutSignatures.h"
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

// This representation is an observed layout in the exact AArch64 reference image.
// Copy bytes into our own string instead of invoking a foreign std::string return.
bool copyName(HeldItemProbeMemory const& memory, std::uintptr_t address, std::string& result) {
    static_assert(sizeof(std::uintptr_t) == 8);
    std::array<unsigned char, 24> bytes{};
    if (!address || !memory.read(address, bytes.data(), bytes.size())) return false;
    if ((bytes[0] & 1) == 0) {
        auto const size = static_cast<std::size_t>(bytes[0] >> 1);
        if (size > 22) return false;
        result.assign(reinterpret_cast<char const*>(bytes.data() + 1), size);
    } else {
        std::uint64_t size = 0;
        std::uintptr_t data = 0;
        std::memcpy(&size, bytes.data() + 8, sizeof(size));
        std::memcpy(&data, bytes.data() + 16, sizeof(data));
        if (size > 512 || (!data && size)) return false;
        result.resize(static_cast<std::size_t>(size));
        if (size && !memory.read(data, result.data(), result.size())) return false;
    }
    return std::all_of(result.begin(), result.end(), [](unsigned char c) {
        return c >= 0x20 && c <= 0x7e;
    });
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
    // The raw-name candidate calls these short functions before copying the name.
    // Check the exact reference-image bytes in live executable memory as well as
    // the unique main signature above; do not fall back to an unsafe C++ return.
    struct Anchor { std::uintptr_t rva; std::array<std::uint8_t, 8> code; };
    constexpr std::array<Anchor, 4> anchors{{
        {0x107a0f68, {0x00,0x9c,0x40,0xf9,0xc0,0x03,0x5f,0xd6}},
        {0x10798cf0, {0x00,0xa0,0x02,0x91,0xde,0x58,0xb5,0x14}},
        {0x109251f4, {0x00,0x20,0x02,0x91,0x9d,0x27,0xaf,0x14}},
        {0x134ef06c, {0x00,0x20,0x00,0x91,0xc0,0x03,0x5f,0xd6}},
    }};
    auto const base = module.base();
    for (auto const& anchor : anchors) {
        if (!base || anchor.rva > std::numeric_limits<std::uintptr_t>::max() - base) return {};
        auto const at = base + anchor.rva;
        std::array<std::uint8_t, 8> code{};
        if (!module.containsExecutable(at, code.size()) ||
            !safeReadProcessMemory(at, code.data(), code.size()) || code != anchor.code) return {};
    }
    out.rawNameLayout = true;
    bool tagMatches = true;
    for (auto const& anchor : kTagLayoutAnchors) {
        if (anchor.rva > std::numeric_limits<std::uintptr_t>::max() - base) { tagMatches = false; break; }
        auto const at = base + anchor.rva;
        std::vector<std::uint8_t> code(anchor.bytes.size());
        if (!module.containsExecutable(at, code.size()) ||
            !safeReadProcessMemory(at, code.data(), code.size()) ||
            !std::equal(code.begin(), code.end(), anchor.bytes.begin())) { tagMatches = false; break; }
    }
    auto add = [base](std::uintptr_t rva) {
        return rva <= std::numeric_limits<std::uintptr_t>::max() - base ? base + rva : std::uintptr_t{0};
    };
    auto const table = add(kCompoundTagVtableRva);
    auto const type = add(kCompoundTagTypeinfoRva);
    auto const name = add(kCompoundTagNameRva);
    std::uintptr_t offsetToTop = 1, actualType = 0, actualName = 0;
    std::array<char, 14> nameBytes{};
    auto inModule = [&module](std::uintptr_t at, std::size_t size) {
        for (auto const& r : module.ranges)
            if (r.readable && at >= r.start && at <= r.end && size <= r.end - at) return true;
        return false;
    };
    if (!table || !type || !name || table < 16 || type > std::numeric_limits<std::uintptr_t>::max() - 8 ||
        !inModule(table - 16, 16) || !inModule(type, 16) || !inModule(name, nameBytes.size()) ||
        !safeReadProcessMemory(table - 16, &offsetToTop, sizeof(offsetToTop)) ||
        !safeReadProcessMemory(table - 8, &actualType, sizeof(actualType)) ||
        !safeReadProcessMemory(type + 8, &actualName, sizeof(actualName)) ||
        !safeReadProcessMemory(name, nameBytes.data(), nameBytes.size()) ||
        offsetToTop || actualType != type || actualName != name ||
        nameBytes != std::array<char, 14>{'1','1','C','o','m','p','o','u','n','d','T','a','g','\0'})
        tagMatches = false;
    if (tagMatches) out.compoundTagVtable = table;
    return out;
}

HeldItemProbeResult probeHeldItem(void* liveClient, HeldItemProbeBindings const& b,
                                 HeldItemProbeMemory const& m) {
    using S = HeldItemProbeStatus;
    if (!liveClient || !b.clientVtable || !b.playerVtable || !b.getPlayer ||
        !b.getCarriedItem || !b.rawNameLayout || !m.read || !m.moduleReadable || !m.executable)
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
    // Observed branch layout: fallback string at item+0xb0; alternate string
    // at [item+0x138]+0x90. Both are copied, not returned through the C++ ABI.
    std::uintptr_t alternate = 0;
    if (!readAt(m, itemObject, 0x138, alternate)) return {S::InvalidStack, {}};
    auto const base = alternate ? alternate : itemObject;
    auto const offset = alternate ? std::size_t{0x90} : std::size_t{0xb0};
    if (offset > std::numeric_limits<std::uintptr_t>::max() - base) return {S::InvalidStack, {}};
    std::string name;
    if (!copyName(m, base + offset, name)) return {S::InvalidStack, {}};
    std::uintptr_t finalItem = 0, finalObject = 0, finalAlternate = 0, finalInventory = 0;
    int finalSelected = -1;
    if (!readAt(m, stackAddress, 8, finalItem) || finalItem != item ||
        !readAt(m, item, 0, finalObject) || finalObject != itemObject ||
        !readAt(m, itemObject, 0x138, finalAlternate) || finalAlternate != alternate ||
        !readAt(m, playerAddress, 0x590, finalInventory) || finalInventory != inventory ||
        !readAt(m, inventory, 0x10, finalSelected) || finalSelected != selected)
        return {S::InvalidStack, {}};
    if (name.empty()) return {S::Empty, {}};
    auto tag = probeGunTag(stackAddress, b.compoundTagVtable, m);
    if (!readAt(m, playerAddress, 0x590, finalInventory) || finalInventory != inventory ||
        !readAt(m, inventory, 0x10, finalSelected) || finalSelected != selected ||
        !readAt(m, stackAddress, 8, finalItem) || finalItem != item)
        return {S::InvalidStack, {}};
    return {S::Identified, std::move(name), std::move(tag)};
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
