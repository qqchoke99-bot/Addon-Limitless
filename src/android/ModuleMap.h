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
    bool           readable   = false;
    bool           writable   = false;
    bool           executable = false;
    std::string    path;

    [[nodiscard]] std::size_t size() const noexcept { return end - start; }
};

struct Module {
    std::string              name;   // file name of the mapping
    std::vector<MemoryRange> ranges;

    // Lowest mapped address; for a PIE this is the load base.
    [[nodiscard]] std::uintptr_t base() const noexcept;

    // Contiguous readable ranges only.
    [[nodiscard]] std::vector<MemoryRange const*> readableRanges() const;
};

[[nodiscard]] std::vector<Module> parseMaps(std::string_view mapsText);

// Case-insensitive substring match on the module file name.
[[nodiscard]] Module const* findModule(std::vector<Module> const& modules,
                                       std::string_view        namePart);

// Reads a module's readable ranges out of the process. `onRange` is called with
// (absolute address, host pointer, size); returning false stops the walk.
void forEachReadableRange(Module const& module,
                          bool (*onRange)(std::uintptr_t address, std::uint8_t const* ptr,
                                          std::size_t size, void* user),
                          void* user);

// Android: contents of /proc/self/maps.
[[nodiscard]] std::string readProcSelfMaps();

} // namespace tacz::android
