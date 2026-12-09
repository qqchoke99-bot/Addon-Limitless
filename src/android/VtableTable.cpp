#include "android/VtableTable.h"

#include <cstring>
#include <limits>

namespace tacz::android {
bool MemoryView::readable(std::uintptr_t address, std::size_t size) const noexcept {
    if (ranges == nullptr) return false;
    for (std::size_t i = 0; i < rangeCount; ++i) {
        auto const& range = ranges[i];
        if (address >= range.start && address <= range.end && size <= range.end - address)
            return true;
    }
    return false;
}
bool MemoryView::executable(std::uintptr_t address) const noexcept {
    if (ranges == nullptr) return false;
    for (std::size_t i = 0; i < rangeCount; ++i)
        if (ranges[i].executable && address >= ranges[i].start && address < ranges[i].end)
            return true;
    return false;
}
Vtable readPlainVtable(PlainVtableSpec const& spec, MemoryView const& memory) {
    Vtable table;
    constexpr auto word = sizeof(std::uintptr_t);
    if (spec.typeinfoWord < word || spec.typeinfo == 0 ||
        !memory.readable(spec.typeinfoWord - word, 2 * word)) {
        table.detail = "unreadable typeinfo anchor";
        return table;
    }
    std::uintptr_t offsetToTop = 0, stored = 0;
    std::memcpy(&offsetToTop, reinterpret_cast<void const*>(spec.typeinfoWord - word), word);
    std::memcpy(&stored, reinterpret_cast<void const*>(spec.typeinfoWord), word);
    if (offsetToTop != 0 || stored != spec.typeinfo) {
        table.detail = "not a primary table with the expected typeinfo";
        return table;
    }
    if (spec.typeinfoWord > std::numeric_limits<std::uintptr_t>::max() - word) return table;
    auto slot = spec.typeinfoWord + word;
    for (std::size_t index = 0; index < spec.maxSlots; ++index) {
        if (!memory.readable(slot, word)) break;
        std::uintptr_t fn = 0;
        std::memcpy(&fn, reinterpret_cast<void const*>(slot), word);
        if (!memory.executable(fn)) {
            table.detail = "slot " + std::to_string(index) + " is not executable";
            break;
        }
        table.slots.push_back({index, fn, slot});
        if (slot > std::numeric_limits<std::uintptr_t>::max() - word) break;
        slot += word;
    }
    if (!table.slots.empty()) {
        table.origin = spec.typeinfoWord - word;
        table.addressPoint = spec.typeinfoWord + word;
    }
    return table;
}
std::uintptr_t slotAddress(Vtable const& table, std::size_t index) {
    auto const* found = table.slot(index);
    return found ? found->fn : 0;
}
} // namespace tacz::android
