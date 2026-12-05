// Byte-pattern scanner used to resolve engine entry points in the stripped
// libminecraftpe.so.
//
// The library ships without C++ symbols, so every hook target has to be found
// by its instruction bytes. Patterns are written as hex bytes separated by
// spaces, with `??` (or `?`) as a wildcard:
//
//     "e8 0f 19 fc ?? ?? ?? ?? f4 03 01 2a f3 03 00 aa"
//
// This file is platform independent so the matching logic can be unit-tested
// on the host; only the code that reads the target module's memory is Android.

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "android/ModuleMap.h"

namespace tacz::android {

struct Pattern {
    std::vector<std::uint8_t> bytes;
    std::vector<bool>         mask; // true = must match
};

// Returns an empty Pattern (and sets `error`) when the text is malformed.
[[nodiscard]] Pattern parsePattern(std::string_view text, std::string* error = nullptr);

[[nodiscard]] bool isValid(Pattern const& pattern) noexcept;

// All offsets into `data` where the pattern matches.
[[nodiscard]] std::vector<std::size_t> scanPattern(std::span<std::uint8_t const> data,
                                                    Pattern const&             pattern);

// Convenience wrapper returning the single match, or npos.
[[nodiscard]] std::size_t scanPatternOnce(std::span<std::uint8_t const> data,
                                          Pattern const&             pattern);

// True when the pattern matches at `offset`.
[[nodiscard]] bool matchesAt(std::span<std::uint8_t const> data,
                             std::size_t                  offset,
                             Pattern const&               pattern) noexcept;

// Absolute addresses of every `pattern` match in `module`'s readable ranges.
// A match in a read-only file-backed mapping (LeviLauncher maps the whole
// libminecraftpe.so read-only, and another mod may already have patched the
// executable copy) is translated through the module load bias and kept only
// when it lands in an executable mapping. The same address seen through two
// mappings is reported once.
[[nodiscard]] std::vector<std::uintptr_t> locatePattern(Module const& module,
                                                        Pattern const& pattern);

} // namespace tacz::android
