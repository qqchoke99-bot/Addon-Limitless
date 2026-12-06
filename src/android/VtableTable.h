// Guarded reader for an Itanium C++ ABI vtable address point. Offline ELF relocation
// entries are not runtime slots; see docs/ENGINE-LAYOUT-26.62.md.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace tacz::android {
struct VtableSlot {
    std::size_t index = 0;
    std::uintptr_t fn = 0;
    std::uintptr_t token = 0; // address of the pointer word
};
struct Vtable {
    std::uintptr_t origin = 0;
    std::uintptr_t addressPoint = 0;
    std::vector<VtableSlot> slots;
    std::string detail;
    [[nodiscard]] bool valid() const { return !slots.empty(); }
    [[nodiscard]] VtableSlot const* slot(std::size_t index) const {
        return index < slots.size() ? &slots[index] : nullptr;
    }
};
struct MemoryView {
    struct Range { std::uintptr_t start; std::uintptr_t end; bool executable; };
    Range const* ranges = nullptr;
    std::size_t rangeCount = 0;
    [[nodiscard]] bool readable(std::uintptr_t address, std::size_t size) const noexcept;
    [[nodiscard]] bool executable(std::uintptr_t address) const noexcept;
};
struct PlainVtableSpec {
    std::uintptr_t typeinfoWord = 0;
    std::uintptr_t typeinfo = 0;
    std::size_t maxSlots = 400;
};
// The word immediately preceding typeinfo must be zero (primary address point).
// A valid table alone does NOT establish the function signatures or receiver type.
[[nodiscard]] Vtable readPlainVtable(PlainVtableSpec const& spec, MemoryView const& memory);
[[nodiscard]] std::uintptr_t slotAddress(Vtable const& table, std::size_t index);
} // namespace tacz::android
