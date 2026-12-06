#include "android/ClientVtableProbe.h"

#include <algorithm>
#include <cstring>
#include <limits>

namespace tacz::android {
namespace {
constexpr std::size_t kWord = sizeof(std::uintptr_t);
constexpr char kTypeName[] = "14ClientInstance";

bool readWord(MemoryView const& memory, std::uintptr_t address, std::uintptr_t& word) {
    if (!memory.readable(address, kWord)) return false;
    std::memcpy(&word, reinterpret_cast<void const*>(address), kWord);
    return true;
}

bool inspect(MemoryView const& memory, std::uintptr_t updateWord,
             std::uintptr_t update, ClientVtableCandidate& out) {
    constexpr auto prefix = (kClientUpdateSlot + 2) * kWord;
    if (updateWord < prefix) return false;
    auto const header = updateWord - prefix;
    std::uintptr_t offsetToTop = 0, typeinfo = 0, name = 0;
    if (!readWord(memory, header, offsetToTop) || offsetToTop != 0 ||
        !readWord(memory, header + kWord, typeinfo) || typeinfo == 0 ||
        typeinfo > std::numeric_limits<std::uintptr_t>::max() - kWord ||
        !readWord(memory, typeinfo + kWord, name) ||
        !memory.readable(name, sizeof(kTypeName)) ||
        std::memcmp(reinterpret_cast<void const*>(name), kTypeName, sizeof(kTypeName)) != 0)
        return false;

    auto const addressPoint = header + 2 * kWord;
    for (std::size_t slot = 0; slot <= kClientCandidateSlot31; ++slot) {
        if (addressPoint > std::numeric_limits<std::uintptr_t>::max() - slot * kWord)
            return false;
        std::uintptr_t fn = 0;
        if (!readWord(memory, addressPoint + slot * kWord, fn) || !memory.executable(fn))
            return false;
        if (slot == kClientUpdateSlot && fn != update) return false;
        if (slot == kClientCandidateSlot30) out.slot30 = fn;
        if (slot == kClientCandidateSlot31) out.slot31 = fn;
    }
    out.addressPoint = addressPoint;
    out.typeinfo = typeinfo;
    out.update = update;
    return true;
}
} // namespace

std::vector<ClientVtableCandidate> probeClientVtables(
    MemoryView const& memory, std::uintptr_t updateAddress) {
    std::vector<ClientVtableCandidate> result;
    if (!memory.ranges || !memory.executable(updateAddress)) return result;
    unsigned char first = 0;
    std::memcpy(&first, &updateAddress, 1);
    for (std::size_t i = 0; i < memory.rangeCount; ++i) {
        auto const& range = memory.ranges[i];
        if (range.executable || range.end <= range.start || range.end - range.start < kWord)
            continue;
        auto cursor = range.start;
        auto const last = range.end - kWord;
        while (cursor <= last) {
            auto const* found = static_cast<unsigned char const*>(std::memchr(
                reinterpret_cast<void const*>(cursor), first, last - cursor + 1));
            if (!found) break;
            auto const address = reinterpret_cast<std::uintptr_t>(found);
            if (address % kWord == 0) {
                std::uintptr_t word = 0;
                std::memcpy(&word, found, kWord);
                if (word == updateAddress) {
                    ClientVtableCandidate candidate;
                    if (inspect(memory, address, updateAddress, candidate) &&
                        std::none_of(result.begin(), result.end(), [&](auto const& existing) {
                            return existing.addressPoint == candidate.addressPoint;
                        })) result.push_back(candidate);
                }
            }
            cursor = address + 1;
        }
    }
    return result;
}
std::vector<PlayerVtableCandidate> probePlayerVtables(
    MemoryView const& memory, std::uintptr_t carriedItemAddress) {
    std::vector<PlayerVtableCandidate> result;
    if (!memory.ranges || !memory.executable(carriedItemAddress)) return result;
    unsigned char first = 0;
    std::memcpy(&first, &carriedItemAddress, 1);
    constexpr char name[] = "11LocalPlayer";
    constexpr auto prefix = (kPlayerCarriedItemSlot + 2) * kWord;
    for (std::size_t i = 0; i < memory.rangeCount; ++i) {
        auto const& range = memory.ranges[i];
        if (range.executable || range.end <= range.start || range.end - range.start < kWord)
            continue;
        auto cursor = range.start;
        auto const last = range.end - kWord;
        while (cursor <= last) {
            auto const* found = static_cast<unsigned char const*>(std::memchr(
                reinterpret_cast<void const*>(cursor), first, last - cursor + 1));
            if (!found) break;
            auto const address = reinterpret_cast<std::uintptr_t>(found);
            std::uintptr_t word = 0;
            if (address % kWord == 0 && address >= prefix &&
                readWord(memory, address, word) && word == carriedItemAddress) {
                auto const header = address - prefix;
                std::uintptr_t offset = 0, typeinfo = 0, nameAddress = 0;
                bool valid = readWord(memory, header, offset) && offset == 0 &&
                    readWord(memory, header + kWord, typeinfo) && typeinfo != 0 &&
                    typeinfo <= std::numeric_limits<std::uintptr_t>::max() - kWord &&
                    readWord(memory, typeinfo + kWord, nameAddress) &&
                    memory.readable(nameAddress, sizeof(name)) &&
                    std::memcmp(reinterpret_cast<void const*>(nameAddress), name, sizeof(name)) == 0;
                auto const point = header + 2 * kWord;
                for (std::size_t slot = 0; valid && slot <= kPlayerCarriedItemSlot; ++slot) {
                    if (point > std::numeric_limits<std::uintptr_t>::max() - slot * kWord ||
                        !readWord(memory, point + slot * kWord, word) || !memory.executable(word))
                        valid = false;
                }
                if (valid && word == carriedItemAddress &&
                    std::none_of(result.begin(), result.end(), [point](auto const& p) {
                        return p.addressPoint == point;
                    })) result.push_back({point, typeinfo, carriedItemAddress});
            }
            cursor = address + 1;
        }
    }
    return result;
}
bool clientAccessorAnchorsAgree(ClientVtableCandidate const& candidate,
    std::span<std::uintptr_t const> regionHits, std::span<std::uintptr_t const> playerHits) {
    return candidate.slot30 != 0 && candidate.slot31 != 0 &&
           regionHits.size() == 1 && playerHits.size() == 1 &&
           regionHits[0] == candidate.slot30 && playerHits[0] == candidate.slot31;
}
bool clientVptrMatches(void const* liveReceiver, std::uintptr_t addressPoint) {
    if (!liveReceiver || !addressPoint) return false;
    std::uintptr_t vptr = 0;
    std::memcpy(&vptr, liveReceiver, sizeof(vptr));
    return vptr == addressPoint;
}
} // namespace tacz::android
