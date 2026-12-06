#include "android/VtableTable.h"

#include <cstring>

namespace tacz::android {

bool MemoryView::readable(std::uintptr_t address, std::size_t size) const noexcept {
    if (ranges == nullptr) return false;
    for (std::size_t i = 0; i < rangeCount; ++i) {
        auto const& range = ranges[i];
        if (address >= range.start && address + size <= range.end) return true;
    }
    return false;
}

bool MemoryView::executable(std::uintptr_t address) const noexcept {
    if (ranges == nullptr) return false;
    for (std::size_t i = 0; i < rangeCount; ++i) {
        auto const& range = ranges[i];
        if (range.executable && address >= range.start && address < range.end) return true;
    }
    return false;
}

Vtable readVtable(VtableSpec const& spec, MemoryView const& memory) {
    Vtable table;
    if (spec.origin == 0 || spec.stride < 3 * sizeof(std::uintptr_t)) {
        table.detail = "no origin or a stride too small for a slot record";
        return table;
    }
    if (!memory.readable(spec.origin, spec.stride)) {
        table.detail = "the table origin is not in a readable mapping";
        return table;
    }

    for (std::size_t index = 0; index < spec.maxSlots; ++index) {
        auto const record = spec.origin + index * spec.stride;
        if (!memory.readable(record, spec.stride)) {
            table.detail = "the table ends at an unreadable record";
            break;
        }

        // Records are {fn, token, tag}; only `tag` is not relocated.
        std::uintptr_t words[3] {};
        for (std::size_t k = 0; k < 3; ++k) {
            std::memcpy(&words[k], reinterpret_cast<void const*>(record + k * sizeof(std::uintptr_t)),
                sizeof(std::uintptr_t));
        }
        if (words[2] != spec.tag) {
            // A record without the tag is the end of the table (or a wrong origin).
            if (index == 0) {
                table.detail = "record 0 does not carry the slot tag; wrong origin";
                table.slots.clear();
                return table;
            }
            table.detail = "table ended at record " + std::to_string(index);
            break;
        }

        // A slot whose function is not executable code is not callable, and calling it is
        // exactly the failure this whole reader exists to prevent.
        if (!memory.executable(words[0])) {
            table.detail = "record " + std::to_string(index)
                         + " does not point at executable code; refusing the rest";
            break;
        }

        VtableSlot slot;
        slot.index = index;
        slot.fn    = words[0];
        slot.token = words[1];
        table.slots.push_back(slot);
    }

    if (!table.slots.empty()) {
        table.origin       = spec.origin;
        table.addressPoint = table.slots.front().token;
    }
    return table;
}

Vtable readPlainVtable(PlainVtableSpec const& spec, MemoryView const& memory) {
    Vtable table;
    if (spec.typeinfoWord == 0 || spec.typeinfo == 0) {
        table.detail = "no typeinfo word to anchor the table on";
        return table;
    }
    if (!memory.readable(spec.typeinfoWord, sizeof(std::uintptr_t))) {
        table.detail = "the typeinfo word is not in a readable mapping";
        return table;
    }
    std::uintptr_t stored = 0;
    std::memcpy(&stored, reinterpret_cast<void const*>(spec.typeinfoWord), sizeof(stored));
    if (stored != spec.typeinfo) {
        table.detail = "the anchor word does not hold the expected typeinfo";
        return table;
    }

    auto const first = spec.typeinfoWord + sizeof(std::uintptr_t);
    for (std::size_t index = 0; index < spec.maxSlots; ++index) {
        auto const slot = first + index * sizeof(std::uintptr_t);
        if (!memory.readable(slot, sizeof(std::uintptr_t))) break;
        std::uintptr_t fn = 0;
        std::memcpy(&fn, reinterpret_cast<void const*>(slot), sizeof(fn));
        if (!memory.executable(fn)) {
            table.detail = "slot " + std::to_string(index)
                         + " is not executable code; the table ends here";
            break;
        }
        VtableSlot entry;
        entry.index = index;
        entry.fn    = fn;
        entry.token = slot;
        table.slots.push_back(entry);
    }
    if (!table.slots.empty()) {
        table.origin       = spec.typeinfoWord - sizeof(std::uintptr_t);   // offset-to-top
        table.addressPoint = table.slots.front().token;
    }
    return table;
}

std::uintptr_t slotAddress(Vtable const& table, std::size_t index) {
    if (auto const* found = table.slot(index); found != nullptr) return found->fn;
    return 0;
}

} // namespace tacz::android
