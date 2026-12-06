#include "android/ModuleMap.h"

#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <fstream>
#include <map>

#if defined(__ANDROID__)
#include <unistd.h>
#endif

namespace tacz::android {
namespace {

std::string baseName(std::string_view path) {
    auto slash = path.find_last_of("/\\");
    return std::string(slash == std::string_view::npos ? path : path.substr(slash + 1));
}

bool parseHex(std::string_view text, std::uintptr_t& out) {
    if (text.empty()) {
        return false;
    }
    std::uintptr_t value = 0;
    auto const     res    = std::from_chars(text.data(), text.data() + text.size(), value, 16);
    if (res.ec != std::errc{} || res.ptr != text.data() + text.size()) {
        return false;
    }
    out = value;
    return true;
}

} // namespace

std::uintptr_t Module::base() const noexcept {
    // Count `start - fileOffset` per bias and keep the most frequent one. See
    // the header for why the lowest mapping is not the load base.
    for (int pass = 0; pass < 2; ++pass) {
        bool const executableOnly = (pass == 0);
        std::map<std::uintptr_t, std::size_t> counts;
        for (auto const& range : ranges) {
            if (executableOnly && !range.executable) {
                continue;
            }
            if (range.fileOffset > range.start) {
                continue;
            }
            ++counts[range.start - range.fileOffset];
        }
        std::uintptr_t bestBias  = 0;
        std::size_t    bestCount = 0;
        for (auto const& [bias, count] : counts) {
            if (count > bestCount) {
                bestBias  = bias;
                bestCount = count;
            }
        }
        if (bestCount > 0) {
            return bestBias;
        }
    }
    return 0;
}

bool Module::hasExecutableMapping() const noexcept {
    for (auto const& range : ranges) {
        if (range.executable) {
            return true;
        }
    }
    return false;
}

bool Module::containsExecutable(std::uintptr_t address, std::size_t size) const noexcept {
    for (auto const& range : ranges) {
        if (!range.executable) {
            continue;
        }
        if (address >= range.start && address + size <= range.end) {
            return true;
        }
    }
    return false;
}

std::vector<MemoryRange const*> Module::readableRanges() const {
    std::vector<MemoryRange const*> out;
    for (auto const& range : ranges) {
        if (range.readable && range.size() > 0) {
            out.push_back(&range);
        }
    }
    return out;
}

std::vector<Module> parseMaps(std::string_view mapsText) {
    std::vector<Module> modules;
    std::size_t         pos = 0;

    while (pos <= mapsText.size()) {
        auto lineEnd = mapsText.find('\n', pos);
        if (lineEnd == std::string_view::npos) {
            lineEnd = mapsText.size();
        }
        auto line = mapsText.substr(pos, lineEnd - pos);
        pos       = lineEnd + 1;
        if (line.empty()) {
            continue;
        }

        // start-end perms offset dev inode [path]
        auto dash = line.find('-');
        if (dash == std::string_view::npos) {
            continue;
        }
        auto space = line.find(' ', dash);
        if (space == std::string_view::npos) {
            continue;
        }
        std::uintptr_t start = 0;
        std::uintptr_t end   = 0;
        if (!parseHex(line.substr(0, dash), start) || !parseHex(line.substr(dash + 1, space - dash - 1), end)) {
            continue;
        }
        if (end <= start) {
            continue;
        }

        MemoryRange range;
        range.start = start;
        range.end   = end;

        // perms are the 4 characters right after the address pair.
        auto perms = line.substr(space + 1, 4);
        if (perms.size() == 4) {
            range.readable   = perms[0] == 'r';
            range.writable   = perms[1] == 'w';
            range.executable = perms[2] == 'x';
        }

        // token = "perms offset dev inode path"; offset is field 2, path field 5.
        auto token = line.substr(space + 1);
        std::size_t field   = 0;
        std::size_t cursor  = 0;
        std::size_t pathBeg = std::string_view::npos;
        while (cursor <= token.size()) {
            auto sp = token.find(' ', cursor);
            if (sp == std::string_view::npos) {
                sp = token.size();
            }
            auto piece = token.substr(cursor, sp - cursor);
            if (!piece.empty()) {
                ++field;
                if (field == 2) {
                    parseHex(piece, range.fileOffset);
                } else if (field == 5) {
                    pathBeg = cursor;
                    break;
                }
            }
            cursor = sp + 1;
        }
        if (pathBeg != std::string_view::npos) {
            range.path = baseName(token.substr(pathBeg));
        }

        // Anonymous mappings ([anon:...], [stack], [heap], [vdso]) have no file
        // behind them, so there is nothing to attribute a scan hit to.
        if (range.path.empty() || range.path.front() == '[') {
            continue;
        }

        Module* module = nullptr;
        for (auto& candidate : modules) {
            if (candidate.name == range.path) {
                module = &candidate;
                break;
            }
        }
        if (module == nullptr) {
            modules.push_back(Module{range.path, {}});
            module = &modules.back();
        }
        module->ranges.push_back(range);
    }

    for (auto& module : modules) {
        std::sort(module.ranges.begin(), module.ranges.end(),
                  [](MemoryRange const& a, MemoryRange const& b) { return a.start < b.start; });
    }
    return modules;
}

Module const* findModule(std::vector<Module> const& modules, std::string_view namePart) {
    for (auto const& module : modules) {
        if (module.name.find(namePart) != std::string::npos) {
            return &module;
        }
    }
    return nullptr;
}

std::uintptr_t loadedAddressForHit(Module const&   module,
                                   MemoryRange const& range,
                                   std::size_t    offset,
                                   std::size_t    size,
                                   bool&          accepted) noexcept {
    accepted = false;
    if (range.executable) {
        accepted = true;
        return range.start + offset;
    }
    auto const address = module.base() + range.fileOffset + offset;
    if (!module.containsExecutable(address, size)) {
        return 0;
    }
    accepted = true;
    return address;
}

void forEachReadableRange(Module const& module,
                          bool (*onRange)(std::uintptr_t, std::uint8_t const*, std::size_t, void*),
                          void* user) {
    for (auto const& range : module.ranges) {
        if (!range.readable || range.size() == 0) {
            continue;
        }
        auto* ptr = reinterpret_cast<std::uint8_t const*>(range.start);
        if (!onRange(range.start, ptr, range.size(), user)) {
            return;
        }
    }
}

std::string readProcSelfMaps() {
#if defined(__ANDROID__)
    std::ifstream in("/proc/self/maps");
    if (!in) {
        return {};
    }
    std::string text;
    std::string line;
    while (std::getline(in, line)) {
        text += line;
        text += '\n';
    }
    return text;
#else
    return {};
#endif
}

} // namespace tacz::android
