// Reading a Bedrock 1.26.62 vtable.
//
// This build does not lay virtual slots out as a bare pointer array. Each slot is a
// 24-byte record:
//
//     struct SlotRecord { void* fn; void* token; uint64_t tag; };   // tag == 0x403
//
// `token` is an address in `.data.rel.ro` that receives `fn` at load time, i.e. it is the
// address the engine hands out for that virtual. Because `fn` and `token` are both
// relocated, the loader writes `base + addend` there; reading the raw file bytes at
// `token` yields 0, and reading a slot at the wrong stride yields whatever data happens to
// live at that address — which for one slot in this image produced a `.data.rel.ro`
// pointer whose contents decode as `udf #0` (an immediate SIGILL when called).
//
// See docs/ENGINE-LAYOUT-26.62.md for how the layout and every index below were derived.
//
// The parsing here is pure (it takes bytes plus the module base) so the arithmetic is
// unit-tested on the host; `VtableTable.cpp` is the only part that touches the process.

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace tacz::android {

// One slot of a vtable, already translated to runtime addresses.
struct VtableSlot {
    std::size_t    index = 0;
    std::uintptr_t fn = 0;      // absolute address of the virtual
    std::uintptr_t token = 0;   // absolute address that receives `fn` at load time
};

// A located slot table.
struct Vtable {
    std::uintptr_t          origin = 0;   // absolute address of record 0
    std::uintptr_t          addressPoint = 0;   // absolute token of record 0
    std::vector<VtableSlot> slots;
    std::string             detail;

    [[nodiscard]] bool valid() const { return !slots.empty(); }
    [[nodiscard]] VtableSlot const* slot(std::size_t index) const {
        for (auto const& entry : slots) {
            if (entry.index == index) return &entry;
        }
        return nullptr;
    }
};

// Where the records are and how to vet them.
struct VtableSpec {
    // Absolute address of record 0.
    std::uintptr_t origin = 0;
    // Record stride; 24 in 1.26.62.
    std::size_t stride = 24;
    // The tag every record carries, so a wrong origin is rejected instead of read.
    std::uint64_t tag = 0x403;
    // Slots beyond this are not read (a table with no end marker would otherwise run on
    // into unrelated data).
    std::size_t maxSlots = 128;
};

// Reads `spec.maxSlots` records at `spec.origin`. Reading stops at the first record that
// is not inside an executable mapping or does not carry `spec.tag`; an empty result means
// the origin is wrong. `base` is the module load bias and `readable`/`executable` are the
// image's mapped ranges (absolute), so a bogus address is never dereferenced.
struct MemoryView {
    std::uintptr_t base = 0;
    struct Range {
        std::uintptr_t start;
        std::uintptr_t end;
        bool           executable;
    };
    Range const* ranges = nullptr;
    std::size_t  rangeCount = 0;

    [[nodiscard]] bool readable(std::uintptr_t address, std::size_t size) const noexcept;
    [[nodiscard]] bool executable(std::uintptr_t address) const noexcept;
};

[[nodiscard]] Vtable readVtable(VtableSpec const& spec, MemoryView const& memory);

// Absolute address of a slot's function, or 0 when the table does not reach that index.
[[nodiscard]] std::uintptr_t slotAddress(Vtable const& table, std::size_t index);

// Reads a vtable laid out the other way: `[offset-to-top = 0][&typeinfo][slot 0]...`.
//
// Bedrock is not consistent across classes — `ClientInstance` uses 24-byte records while
// `LocalPlayer` uses a plain pointer array — so both readers exist and each refuses the
// other's layout (a record table's word 0 is a function, a plain table's word 0 is 0).
struct PlainVtableSpec {
    // Absolute address of the `&typeinfo` word.
    std::uintptr_t typeinfoWord = 0;
    // Expected typeinfo address, so a wrong word is rejected rather than walking data.
    std::uintptr_t typeinfo = 0;
    std::size_t    maxSlots = 400;
};

[[nodiscard]] Vtable readPlainVtable(PlainVtableSpec const& spec, MemoryView const& memory);

} // namespace tacz::android
