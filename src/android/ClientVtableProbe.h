// Non-calling diagnostic probe for the 1.26.62 ClientInstance primary vtable.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>
#include "android/VtableTable.h"

namespace tacz::android {

struct ClientVtableCandidate {
    std::uintptr_t addressPoint = 0;
    std::uintptr_t typeinfo = 0;
    std::uintptr_t update = 0;
    std::uintptr_t slot30 = 0;
    std::uintptr_t slot31 = 0;
};

// Slots are relative to the primary address point, not to an ELF relocation entry.
inline constexpr std::size_t kClientUpdateSlot = 24;
inline constexpr std::size_t kClientCandidateSlot30 = 30;
inline constexpr std::size_t kClientCandidateSlot31 = 31;

// Every read is bounds checked against memory's readable mappings. Finds all distinct
// candidates; a caller must reject ambiguity. This establishes neither call signatures
// nor object lifetime and must not be used to enable calls without further validation.
[[nodiscard]] std::vector<ClientVtableCandidate> probeClientVtables(
    MemoryView const& memory, std::uintptr_t updateAddress);

struct PlayerVtableCandidate {
    std::uintptr_t addressPoint = 0;
    std::uintptr_t typeinfo = 0;
    std::uintptr_t carriedItem = 0;
};
inline constexpr std::size_t kPlayerCarriedItemSlot = 78;
// Relocated primary vtable with RTTI name 11LocalPlayer and signature-anchored
// slot 78. Diagnostic only: does not validate a live receiver or call a method.
[[nodiscard]] std::vector<PlayerVtableCandidate> probePlayerVtables(
    MemoryView const& memory, std::uintptr_t carriedItemAddress);

// Require a unique independently scanned signature for each function and exact
// agreement with the RTTI-anchored primary table.
[[nodiscard]] bool clientAccessorAnchorsAgree(ClientVtableCandidate const& candidate,
    std::span<std::uintptr_t const> regionHits, std::span<std::uintptr_t const> playerHits);

// Called only while the engine has handed us a live ClientInstance receiver on the
// update hook. It reads the primary vptr but never dereferences it or calls a method.
// Callers must guarantee the receiver itself is readable for one pointer word.
[[nodiscard]] bool clientVptrMatches(void const* liveReceiver, std::uintptr_t addressPoint);

} // namespace tacz::android
