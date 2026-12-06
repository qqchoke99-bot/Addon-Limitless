#include "android/ClientInstance.h"

#include <pl/Logger.hpp>
#include <pl/memory/Hook.hpp>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <string_view>
#include <vector>

#include "android/GunTick.h"
#include "android/SignatureScanner.h"
#include "android/VtableTable.h"

namespace tacz::android {
namespace {

std::atomic<std::uint64_t> sTicks{0};
void const*                sLastClientInstance = nullptr;
std::atomic<bool>          sSessionAttached{false};
std::uintptr_t             sUpdateAddress     = 0;
void (*sOriginalUpdate)(void*, bool, bool)     = nullptr;

void clientInstanceUpdateDetour(void* self, bool first, bool second) {
    sLastClientInstance = self;
    // One line per ~100 ticks keeps the log useful without flooding logcat.
    std::uint64_t const tick = sTicks.fetch_add(1, std::memory_order_relaxed) + 1;
    if (tick == 1 || tick % 100 == 0) {
        pl::log::Logger::getOrCreate("TaCZ").info(
                "ClientInstance::update tick {} (this={:#x})", tick,
                reinterpret_cast<std::uintptr_t>(self));
    }
    if (sOriginalUpdate != nullptr) {
        sOriginalUpdate(self, first, second);
    }

    // Drive the gun session from the same tick the game uses, and *after* the game has
    // updated, so the player position/rotation it reads are this tick's. The session
    // never throws into the game: it is initialised once the pack registry exists, and
    // until then this call is a no-op.
    if (sSessionAttached.load(std::memory_order_acquire)) {
        onClientTick(self);
    }
}

} // namespace

ClientInstanceOffsets resolveClientInstance(Module const& module) {
    ClientInstanceOffsets out;
    out.moduleBase = module.base();

    std::string parseError;
    auto const  pattern = parsePattern(kClientInstanceUpdateSignature, &parseError);
    if (!isValid(pattern)) {
        out.error = "bad ClientInstance::update signature: " + parseError;
        return out;
    }

    auto const hits = locatePattern(module, pattern);

    out.candidates = hits.size();
    if (hits.size() != 1) {
        out.error = "expected exactly 1 ClientInstance::update match, found "
                    + std::to_string(hits.size());
        return out;
    }
    out.update   = hits.front();
    out.resolved = true;
    return out;
}

ClientInstanceVtable resolveClientInstanceVtable(Module const& module, std::uintptr_t updateAddress) {
    ClientInstanceVtable out;
    if (updateAddress == 0) {
        out.error = "no resolved update address to anchor the table search on";
        return out;
    }

    // Locate the record whose function is `update`. A slot record is 24 bytes, so
    // `update` can sit at any 8-byte-aligned word of one. Every candidate must then be
    // validated as a whole table before it is trusted.
    std::vector<std::uintptr_t> hits;
    for (auto const* range : module.readableRanges()) {
        auto const* bytes = reinterpret_cast<std::uint8_t const*>(range->start);
        for (std::size_t offset = 0; offset + sizeof(std::uintptr_t) <= range->size();
             offset += sizeof(std::uintptr_t)) {
            std::uintptr_t value = 0;
            std::memcpy(&value, bytes + offset, sizeof(value));
            if (value == updateAddress) {
                hits.push_back(range->start + offset);
            }
        }
    }
    out.candidates = hits.size();
    if (hits.size() != 1) {
        out.error = "expected exactly 1 record holding update, found "
                    + std::to_string(hits.size());
        return out;
    }

    // The hit is the `fn` word of its record, i.e. record start == hit.
    auto const updateRecord = hits.front();
    auto const origin = updateRecord - client_slot::Update * 24;

    // Describe the image's mappings so the reader can refuse anything outside them.
    std::vector<MemoryView::Range> ranges;
    for (auto const* range : module.readableRanges()) {
        ranges.push_back(MemoryView::Range{ range->start, range->end,
            module.containsExecutable(range->start, 0) && range->executable });
    }
    MemoryView memory;
    memory.base       = module.base();
    memory.ranges     = ranges.data();
    memory.rangeCount = ranges.size();

    auto const table = readVtable(VtableSpec{ .origin = origin }, memory);
    if (!table.valid()) {
        out.error = "the record holding update is not the head of a slot table: "
                  + table.detail;
        return out;
    }
    out.origin       = table.origin;
    out.addressPoint = table.addressPoint;
    out.slotsRead    = table.slots.size();
    // Refuse a table that does not agree with the anchor: `update` must be exactly where
    // the layout says, or the indices below are meaningless.
    if (slotAddress(table, client_slot::Update) != updateAddress) {
        out.error = "the table's update slot does not match the signature hit";
        return out;
    }

    out.update        = slotAddress(table, client_slot::Update);
    out.getRegion     = slotAddress(table, client_slot::Region);
    out.getLocalPlayer = slotAddress(table, client_slot::Player);
    out.resolved      = out.update != 0;
    if (!out.resolved) {
        out.error = "update resolved but the table did not yield it";
    }
    return out;
}

std::uintptr_t findTypeinfo(Module const& module, std::string_view mangledName) {
    // The typeinfo name string is plain bytes in .rodata; the typeinfo object holds a
    // pointer to it. That pointer may be a RELR/ABS64 relocation, so the value in the file
    // is what the loader keeps — find the word, then step back to the object.
    std::vector<std::uint8_t> needle(mangledName.begin(), mangledName.end());
    needle.push_back(0);
    for (auto const* range : module.readableRanges()) {
        auto const* base = reinterpret_cast<std::uint8_t const*>(range->start);
        auto const  size = range->size();
        for (std::size_t i = 0; i + needle.size() <= size; ++i) {
            if (std::memcmp(base + i, needle.data(), needle.size()) != 0) continue;
            auto const nameAddress = range->start + i;
            // Look for a word holding this address in the same range.
            for (std::size_t j = 0; j + sizeof(std::uintptr_t) <= size; j += sizeof(std::uintptr_t)) {
                std::uintptr_t value = 0;
                std::memcpy(&value, base + j, sizeof(value));
                if (value == nameAddress) {
                    return range->start + j - sizeof(std::uintptr_t);
                }
            }
        }
    }
    return 0;
}

std::uintptr_t resolveLocalPlayerPosition(Module const& module) {
    auto const typeinfo = findTypeinfo(module, "11LocalPlayer");
    if (typeinfo == 0) return 0;

    // The vtable's typeinfo word is somewhere data-side; find every word holding the
    // typeinfo and keep the one that reads as a plain pointer table.
    std::vector<MemoryView::Range> ranges;
    for (auto const* range : module.readableRanges()) {
        ranges.push_back(MemoryView::Range{ range->start, range->end, range->executable });
    }
    MemoryView memory;
    memory.base       = module.base();
    memory.ranges     = ranges.data();
    memory.rangeCount = ranges.size();

    for (auto const* range : module.readableRanges()) {
        if (range->executable) continue;   // vtables live in data
        auto const* bytes = reinterpret_cast<std::uint8_t const*>(range->start);
        for (std::size_t offset = 0; offset + sizeof(std::uintptr_t) <= range->size();
             offset += sizeof(std::uintptr_t)) {
            std::uintptr_t value = 0;
            std::memcpy(&value, bytes + offset, sizeof(value));
            if (value != typeinfo) continue;

            auto const table = readPlainVtable(
                PlainVtableSpec{ .typeinfoWord = range->start + offset, .typeinfo = typeinfo },
                memory);
            if (!table.valid()) continue;
            if (auto const position = slotAddress(table, local_player_slot::Position); position != 0) {
                return position;
            }
        }
    }
    return 0;
}

bool hookClientInstanceUpdate(ClientInstanceOffsets const& offsets, pl::log::Logger& logger) {
    if (!offsets.resolved) {
        logger.error("ClientInstance::update unresolved: {}", offsets.error);
        return false;
    }
    sUpdateAddress     = offsets.update;
    auto const target = reinterpret_cast<pl::memory::FuncPtr>(offsets.update);
    auto const detour = reinterpret_cast<pl::memory::FuncPtr>(&clientInstanceUpdateDetour);
    auto const result = pl::memory::hook(
            target, detour, reinterpret_cast<pl::memory::FuncPtr*>(&sOriginalUpdate),
            pl::memory::HookPriority::Normal);
    if (result != 0) {
        logger.error("hook(ClientInstance::update @{:#x}) failed with code {}",
                     offsets.update, result);
        return false;
    }
    logger.info("hooked ClientInstance::update at {:#x} (base {:#x})",
                offsets.update, offsets.moduleBase);
    return true;
}

std::uint64_t clientInstanceTickCount() noexcept {
    return sTicks.load(std::memory_order_relaxed);
}

void const* lastClientInstance() noexcept {
    return sLastClientInstance;
}

std::uintptr_t clientUpdateAddress() noexcept {
    return sUpdateAddress;
}

void attachGunSession(pl::log::Logger& logger, tacz::pack::GunPackRegistry const& packs) {
    initializeGunTick(logger, packs);
    sSessionAttached.store(true, std::memory_order_release);
}

void detachGunSession() noexcept {
    sSessionAttached.store(false, std::memory_order_release);
}

} // namespace tacz::android
