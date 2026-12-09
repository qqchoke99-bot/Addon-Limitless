// Enumerates the process' mapped shared objects.
//
// Scanning a stripped library is only safe range by range: libminecraftpe.so is
// mapped with PROT_NONE guard holes, and a naive "read the whole file" walk
// faults. /proc/self/maps is the authoritative list of what is actually
// readable, so every scan goes through ModuleMap.
//
// The parser is platform independent (it takes the maps text) so it can be
// unit-tested on the host; only readProcSelfMaps() touches Android.

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace tacz::android {

struct MemoryRange {
    std::uintptr_t start = 0;
    std::uintptr_t end   = 0;
    std::uintptr_t fileOffset = 0;   // mapping's offset inside the file
    bool           readable   = false;
    bool           writable   = false;
    bool           executable = false;
    std::string    path;

    [[nodiscard]] std::size_t size() const noexcept { return end - start; }
};

struct Module {
    std::string              name;   // file name of the mapping
    std::vector<MemoryRange> ranges;

    // Load bias: for every mapping of a loaded ELF, `start - fileOffset` is the
    // same value. A read-only mapping of the whole file can also be present
    // (LeviLauncher maps libminecraftpe.so that way) and it does *not* share
    // that bias, so the most frequent bias wins — executable mappings are
    // always part of the real load and are preferred.
    [[nodiscard]] std::uintptr_t base() const noexcept;

    // True when [address, address + size) lies inside one of the module's
    // executable mappings, i.e. it is a legal hook target.
    [[nodiscard]] bool containsExecutable(std::uintptr_t address, std::size_t size) const noexcept;

    // True once the library is really loaded, not just mapped read-only.
    [[nodiscard]] bool hasExecutableMapping() const noexcept;

    // Contiguous readable ranges only.
    [[nodiscard]] std::vector<MemoryRange const*> readableRanges() const;
};

[[nodiscard]] std::vector<Module> parseMaps(std::string_view mapsText);

// Case-insensitive substring match on the module file name.
[[nodiscard]] Module const* findModule(std::vector<Module> const& modules,
                                       std::string_view        namePart);

// Translates a pattern hit at `offset` inside `range` into an address in the
// loaded image. A hit in an executable mapping already is one; a hit in a
// read-only file-backed mapping is a file offset and is accepted only when it
// lands inside one of this module's executable mappings (so a same-named file
// mapped elsewhere in the process cannot produce a bogus address).
[[nodiscard]] std::uintptr_t loadedAddressForHit(Module const&   module,
                                                 MemoryRange const& range,
                                                 std::size_t    offset,
                                                 std::size_t    size,
                                                 bool&          accepted) noexcept;

// Reads a module's readable ranges out of the process. `onRange` is called with
// (absolute address, host pointer, size); returning false stops the walk.
void forEachReadableRange(Module const& module,
                          bool (*onRange)(std::uintptr_t address, std::uint8_t const* ptr,
                                          std::size_t size, void* user),
                          void* user);

// Android: contents of /proc/self/maps.
[[nodiscard]] std::string readProcSelfMaps();

} // namespace tacz::android
