#include "android/GunTagProbe.h"
#include "android/HeldItemProbe.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

namespace tacz::android {
namespace {
static_assert(sizeof(std::uintptr_t) == 8);
template<class T>
bool readAt(HeldItemProbeMemory const& m, std::uintptr_t base, std::size_t offset, T& value) {
    return m.read && base && offset <= std::numeric_limits<std::uintptr_t>::max() - base &&
           m.read(base + offset, &value, sizeof(value));
}
// Copies the reference image's observed 24-byte string layout. No foreign C++
// object is constructed or destroyed by this module.
bool copyString(HeldItemProbeMemory const& m, std::uintptr_t address, std::size_t limit, std::string& out) {
    std::array<unsigned char, 24> raw{};
    if (!m.read || !address || !m.read(address, raw.data(), raw.size())) return false;
    if (!(raw[0] & 1)) {
        auto size = static_cast<std::size_t>(raw[0] >> 1);
        if (size > 22 || size > limit) return false;
        out.assign(reinterpret_cast<char const*>(raw.data() + 1), size);
        return true;
    }
    std::uint64_t size = 0;
    std::uintptr_t data = 0;
    std::memcpy(&size, raw.data() + 8, sizeof(size));
    std::memcpy(&data, raw.data() + 16, sizeof(data));
    if (size > limit || (!data && size)) return false;
    out.resize(static_cast<std::size_t>(size));
    return size == 0 || m.read(data, out.data(), out.size());
}
enum class Lookup { Found, Missing, Invalid };
Lookup findNode(HeldItemProbeMemory const& m, std::uintptr_t root, std::string_view key, std::uintptr_t& found) {
    std::vector<std::uintptr_t> visited;
    while (root) {
        if (visited.size() == 64 || std::find(visited.begin(), visited.end(), root) != visited.end())
            return Lookup::Invalid;
        visited.push_back(root);
        if (root > std::numeric_limits<std::uintptr_t>::max() - 0x20) return Lookup::Invalid;
        std::string nodeKey;
        if (!copyString(m, root + 0x20, 256, nodeKey)) return Lookup::Invalid;
        auto common = std::min(key.size(), nodeKey.size());
        int cmp = common ? std::memcmp(key.data(), nodeKey.data(), common) : 0;
        if (!cmp) cmp = key.size() < nodeKey.size() ? -1 : key.size() > nodeKey.size() ? 1 : 0;
        if (!cmp) { found = root; return Lookup::Found; }
        if (!readAt(m, root, cmp < 0 ? 0 : 8, root)) return Lookup::Invalid;
    }
    return Lookup::Missing;
}
struct Field { char const* name; std::uint32_t type; };
constexpr Field kFields[] = {{"GunId", 8}, {"GunCurrentAmmoCount", 3}, {"HasBulletInBarrel", 1},
    {"GunFireMode", 8}, {"HeatAmount", 5}, {"OverHeated", 1}};
} // namespace

GunTagProbeResult probeGunTag(std::uintptr_t stack, std::uintptr_t expectedVtable, HeldItemProbeMemory const& memory) {
    using S = GunTagProbeStatus;
    if (!stack || !expectedVtable || !memory.read) return {S::Unavailable, {}};
    std::uintptr_t tag = 0;
    if (!readAt(memory, stack, 0x10, tag)) return {S::Invalid, {}};
    if (!tag) {
        std::uintptr_t again = 0;
        if (!readAt(memory, stack, 0x10, again) || again) return {S::Changed, {}};
        return {S::NoTag, nlohmann::json::object()};
    }
    std::uintptr_t vptr = 0, root = 0;
    if (!readAt(memory, tag, 0, vptr) || vptr != expectedVtable ||
        !readAt(memory, tag, 0x10, root)) return {S::Invalid, {}};
    auto fields = nlohmann::json::object();
    for (auto const& field : kFields) {
        std::uintptr_t node = 0;
        auto lookup = findNode(memory, root, field.name, node);
        if (lookup == Lookup::Invalid) return {S::Invalid, {}};
        if (lookup == Lookup::Missing) continue;
        std::uint32_t type = 0;
        if (!readAt(memory, node, 0x60, type) || type != field.type) return {S::Invalid, {}};
        if (type == 1) {
            std::uint8_t value = 0;
            if (!readAt(memory, node, 0x40, value) || value > 1) return {S::Invalid, {}};
            fields[field.name] = value != 0;
        } else if (type == 3) {
            std::int32_t value = 0;
            if (!readAt(memory, node, 0x40, value)) return {S::Invalid, {}};
            fields[field.name] = value;
        } else if (type == 5) {
            float value = 0;
            if (!readAt(memory, node, 0x40, value) || !std::isfinite(value)) return {S::Invalid, {}};
            fields[field.name] = value;
        } else {
            if (node > std::numeric_limits<std::uintptr_t>::max() - 0x40) return {S::Invalid, {}};
            std::string value;
            if (!copyString(memory, node + 0x40, 512, value) ||
                !std::all_of(value.begin(), value.end(), [](unsigned char c) { return c >= 0x20 && c <= 0x7e; }))
                return {S::Invalid, {}};
            fields[field.name] = std::move(value);
        }
    }
    // Rechecks catch some changes, not same-root mutation or use-after-free.
    std::uintptr_t finalTag = 0, finalRoot = 0, finalVptr = 0;
    if (!readAt(memory, stack, 0x10, finalTag) || finalTag != tag ||
        !readAt(memory, tag, 0, finalVptr) || finalVptr != vptr ||
        !readAt(memory, tag, 0x10, finalRoot) || finalRoot != root) return {S::Changed, {}};
    return {S::Snapshot, std::move(fields)};
}
char const* gunTagProbeStatusName(GunTagProbeStatus status) {
    switch (status) {
    case GunTagProbeStatus::Unavailable: return "unavailable";
    case GunTagProbeStatus::NoTag: return "no userdata";
    case GunTagProbeStatus::Snapshot: return "snapshot";
    case GunTagProbeStatus::Invalid: return "invalid or unsupported layout";
    case GunTagProbeStatus::Changed: return "changed during read";
    }
    return "unknown";
}
} // namespace tacz::android
