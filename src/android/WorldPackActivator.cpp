#include "android/WorldPackActivator.h"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

#include <nlohmann/json.hpp>

namespace tacz::android {
namespace {

namespace fs = std::filesystem;

struct PackRef {
    std::string         uuid;
    std::vector<int>    version;
};

enum class PackKind { Behavior, Resource };

char const* worldFileName(PackKind kind) {
    return kind == PackKind::Behavior ? "world_behavior_packs.json" : "world_resource_packs.json";
}

char const* bundledRootName(PackKind kind) {
    return kind == PackKind::Behavior ? "minecraft_behavior_packs" : "minecraft_resource_packs";
}

char const* logName(PackKind kind) {
    return kind == PackKind::Behavior ? "behavior" : "resource";
}

// `<game data>/mods/<mod folder>` -> `<game data>`.
fs::path gameDataDirFor(fs::path const& modRootPath) {
    auto modsDir = modRootPath.parent_path();          // .../mods
    return modsDir.parent_path();                      // <game data>
}

std::vector<PackRef> readBundledPacks(fs::path const& modRootPath, PackKind kind) {
    std::vector<PackRef> out;
    auto const root = modRootPath / "resources" / bundledRootName(kind);
    std::error_code ec;
    if (!fs::is_directory(root, ec) || ec) {
        return out;
    }
    for (auto const& entry : fs::directory_iterator(root, ec)) {
        if (ec || !entry.is_directory()) {
            ec.clear();
            continue;
        }
        std::ifstream in(entry.path() / "manifest.json");
        if (!in) {
            continue;
        }
        try {
            auto document = nlohmann::json::parse(in, nullptr, false);
            if (document.is_discarded()) {
                continue;
            }
            auto const& header = document.at("header");
            PackRef ref;
            ref.uuid = header.at("uuid").get<std::string>();
            for (auto const& part : header.at("version")) {
                ref.version.push_back(part.get<int>());
            }
            if (!ref.uuid.empty() && ref.version.size() >= 3) {
                out.push_back(std::move(ref));
            }
        } catch (std::exception const&) {
            // A malformed manifest is skipped; the launcher would not install it either.
        }
    }
    std::sort(out.begin(), out.end(), [](PackRef const& a, PackRef const& b) {
        return a.uuid < b.uuid;
    });
    return out;
}

std::string lower(std::string text) {
    for (auto& c : text) {
        c = static_cast<char>((c >= 'A' && c <= 'Z') ? c + ('a' - 'A') : c);
    }
    return text;
}

std::string renderEntry(PackRef const& pack) {
    std::string out = "{\"pack_id\":";
    out += nlohmann::json(pack.uuid).dump();
    out += ",\"version\":[";
    for (size_t i = 0; i < pack.version.size(); ++i) {
        if (i != 0) out += ',';
        out += std::to_string(pack.version[i]);
    }
    out += "]}";
    return out;
}

// Rewrites `path` only when at least one entry was appended. The file is written
// to a sibling temporary first so an interrupted write cannot truncate a world.
bool updateWorldFile(fs::path const& path, std::vector<PackRef> const& packs, std::string& error) {
    nlohmann::json entries = nlohmann::json::array();
    if (std::error_code ec; fs::exists(path, ec) && !ec) {
        std::ifstream in(path);
        if (!in) {
            error = "cannot read " + path.string();
            return false;
        }
        auto parsed = nlohmann::json::parse(in, nullptr, false);
        if (parsed.is_discarded() || !parsed.is_array()) {
            // Never overwrite something we do not understand.
            error = "refusing to rewrite unexpected " + path.string();
            return false;
        }
        entries = std::move(parsed);
    }

    std::vector<std::string> present;
    for (auto const& entry : entries) {
        if (entry.is_object() && entry.contains("pack_id") && entry.at("pack_id").is_string()) {
            present.push_back(lower(entry.at("pack_id").get<std::string>()));
        }
    }

    bool changed = false;
    for (auto const& pack : packs) {
        auto const id = lower(pack.uuid);
        if (std::find(present.begin(), present.end(), id) != present.end()) {
            continue;
        }
        entries.push_back(nlohmann::json::parse(renderEntry(pack)));
        present.push_back(id);
        changed = true;
    }
    if (!changed) {
        return false;
    }

    auto const text = entries.dump(2) + "\n";
    auto const tmp  = path.string() + ".tacz_tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) {
            error = "cannot write " + tmp;
            return false;
        }
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        out.flush();
        if (!out) {
            error = "write failed for " + tmp;
            return false;
        }
    }
    std::error_code ec;
    fs::rename(tmp, path, ec);
    if (ec) {
        fs::remove(tmp, ec);
        error = "cannot replace " + path.string() + ": " + ec.message();
        return false;
    }
    return true;
}

} // namespace

WorldPackActivation activateBundledBehaviorPacks(
    pl::log::Logger&             logger,
    fs::path const&              modRootPath
) {
    WorldPackActivation result;

    auto const behavior = readBundledPacks(modRootPath, PackKind::Behavior);
    auto const resource = readBundledPacks(modRootPath, PackKind::Resource);
    result.behaviorPacksFound = behavior.size();
    result.resourcePacksFound = resource.size();
    if (behavior.empty() && resource.empty()) {
        return result;
    }
    logger.info("TaCZ: bundled packs: {} behavior, {} resource", behavior.size(), resource.size());

    auto const gameData = gameDataDirFor(modRootPath);
    auto const worlds   = gameData / "minecraftWorlds";
    std::error_code ec;
    if (!fs::is_directory(worlds, ec) || ec) {
        result.error = "no minecraftWorlds directory under " + gameData.string();
        logger.warn("TaCZ: {}", result.error);
        return result;
    }

    for (auto const& entry : fs::directory_iterator(worlds, ec)) {
        if (ec) break;
        if (!entry.is_directory()) {
            continue;
        }
        ++result.worldsScanned;
        auto const worldName = entry.path().filename().string();

        for (auto const kind : {PackKind::Behavior, PackKind::Resource}) {
            auto const& packs = kind == PackKind::Behavior ? behavior : resource;
            if (packs.empty()) {
                continue;
            }
            std::string error;
            if (!updateWorldFile(entry.path() / worldFileName(kind), packs, error)) {
                if (!error.empty()) {
                    logger.warn("TaCZ: {}: {}", worldName, error);
                }
                continue;
            }
            ++result.worldsUpdated;
            if (kind == PackKind::Behavior) {
                result.behaviorPacksActivated += packs.size();
            } else {
                result.resourcePacksActivated += packs.size();
            }
            logger.info("TaCZ: activated {} {} pack(s) for world {}",
                        packs.size(), logName(kind), worldName);
        }
    }

    // Diagnostic: the launcher maintains the global resource-pack list, and a
    // missing entry here is the usual reason item icons and names do not show.
    auto const globalFile = gameData / "minecraftpe" / "global_resource_packs.json";
    if (std::error_code ec; fs::is_regular_file(globalFile, ec) && !ec) {
        try {
            auto document = nlohmann::json::parse(std::ifstream(globalFile), nullptr, false);
            std::string ids;
            for (auto const& entry : document) {
                if (entry.is_object() && entry.contains("pack_id")) {
                    if (!ids.empty()) ids += ", ";
                    ids += entry.at("pack_id").get<std::string>();
                }
            }
            logger.info("TaCZ: {} = [{}]", globalFile.string(), ids);
        } catch (std::exception const& error) {
            logger.warn("TaCZ: cannot parse {}: {}", globalFile.string(), error.what());
        }
    } else {
        logger.warn("TaCZ: {} is missing", globalFile.string());
    }

    if (result.worldsScanned == 0) {
        logger.info("TaCZ: no worlds found yet; packs activate on world creation");
    }
    return result;
}

} // namespace tacz::android
