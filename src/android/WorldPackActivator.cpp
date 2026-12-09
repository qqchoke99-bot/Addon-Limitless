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

// Legacy assumption: `<game data>/mods/<mod folder>` -> `<game data>`.
// Newer launcher profiles keep mods and game files in separate directories.
// This path must not be described as the confirmed active game-data directory.
fs::path gameDataDirFor(fs::path const& modRootPath) {
    auto modsDir = modRootPath.parent_path();
    return modsDir.parent_path();
}

std::vector<PackRef> readPacksAt(fs::path const& root);

// Report profile-local layouts from the examined launcher without writing to
// them. Neither existence nor a manifest proves which storage the game chose;
// shared/legacy storage may be elsewhere. Never guess a world directory to edit.
void reportProfileStorageCandidates(pl::log::Logger& logger, fs::path const& modRootPath) {
    auto const mods = modRootPath.parent_path();
    if (mods.filename() != "mods") return;
    auto const profile = mods.parent_path();
    for (auto const* storage : {"internal", "external"}) {
        auto const root = profile / storage / "games" / "com.mojang";
        std::error_code ec;
        bool const worlds = fs::is_directory(root / "minecraftWorlds", ec) && !ec;
        auto const behavior = readPacksAt(root / "behavior_packs").size();
        auto const resource = readPacksAt(root / "resource_packs").size();
        logger.info("TaCZ: storage candidate {}: worlds directory {}, {} behavior manifest(s), "
                    "{} resource manifest(s); active storage not confirmed",
                    root.string(), worlds ? "present" : "not found or inaccessible", behavior, resource);
    }
}

std::vector<PackRef> readPacksAt(fs::path const& root) {
    std::vector<PackRef> out;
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

// Never modify an existing pack entry automatically, even if its version differs:
// the world may depend on that version. Report the mismatch for diagnosis instead.
struct WorldUpdate {
    std::size_t added = 0;
    std::size_t versionMismatches = 0;
    std::string error;
};

WorldUpdate updateWorldFile(fs::path const& path, std::vector<PackRef> const& packs) {
    WorldUpdate result;
    nlohmann::json entries = nlohmann::json::array();
    std::error_code ec;
    bool const exists = fs::exists(path, ec);
    if (ec) {
        result.error = "cannot inspect " + path.string() + ": " + ec.message();
        return result;
    }
    if (exists) {
        std::ifstream in(path);
        if (!in) {
            result.error = "cannot read " + path.string();
            return result;
        }
        auto parsed = nlohmann::json::parse(in, nullptr, false);
        if (parsed.is_discarded() || !parsed.is_array()) {
            result.error = "refusing to rewrite unexpected " + path.string();
            return result;
        }
        entries = std::move(parsed);
    }

    for (auto const& pack : packs) {
        auto const id = lower(pack.uuid);
        bool present = false;
        bool matchesVersion = false;
        for (auto const& entry : entries) {
            if (!entry.is_object() || !entry.contains("pack_id") || !entry["pack_id"].is_string() ||
                lower(entry["pack_id"].get<std::string>()) != id) continue;
            present = true;
            if (entry.contains("version") && entry["version"] == nlohmann::json(pack.version))
                matchesVersion = true;
        }
        if (present) {
            if (!matchesVersion) ++result.versionMismatches;
            continue;
        }
        entries.push_back(nlohmann::json::parse(renderEntry(pack)));
        ++result.added;
    }
    if (!result.added) return result;

    auto const text = entries.dump(2) + "\n";
    auto const tmp = path.string() + ".tacz_tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) {
            result.error = "cannot write " + tmp;
            result.added = 0;
            return result;
        }
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        out.flush();
        if (!out) {
            result.error = "write failed for " + tmp;
            result.added = 0;
            return result;
        }
    }
    fs::rename(tmp, path, ec);
    if (ec) {
        result.error = "cannot replace " + path.string() + ": " + ec.message();
        std::error_code cleanupError;
        fs::remove(tmp, cleanupError);
        result.added = 0;
    }
    return result;
}

} // namespace

WorldPackActivation activateBundledBehaviorPacks(
    pl::log::Logger&             logger,
    fs::path const&              modRootPath
) {
    WorldPackActivation result;

    auto const behavior = readPacksAt(modRootPath / "resources" / bundledRootName(PackKind::Behavior));
    auto const resource = readPacksAt(modRootPath / "resources" / bundledRootName(PackKind::Resource));
    result.behaviorPacksFound = behavior.size();
    result.resourcePacksFound = resource.size();
    if (behavior.empty() && resource.empty()) {
        return result;
    }
    logger.info("TaCZ: bundled packs: {} behavior, {} resource", behavior.size(), resource.size());

    auto const gameData = gameDataDirFor(modRootPath);
    // Only add a world reference when the same UUID/version is already present
    // in this assumed root. A missing install may simply reflect a different
    // storage layout or launcher setup timing; it is not proof of game state.
    std::vector<PackRef> installedBehavior;
    std::vector<PackRef> installedResource;
    for (auto const kind : {PackKind::Behavior, PackKind::Resource}) {
        auto const& bundled = kind == PackKind::Behavior ? behavior : resource;
        auto const installedRoot = gameData / (kind == PackKind::Behavior ? "behavior_packs" : "resource_packs");
        auto const installed = readPacksAt(installedRoot);
        for (auto const& pack : bundled) {
            bool const found = std::any_of(installed.begin(), installed.end(), [&](PackRef const& entry) {
                return lower(entry.uuid) == lower(pack.uuid) && entry.version == pack.version;
            });
            if (!found) {
                ++result.installedPacksMissing;
                logger.warn("TaCZ: bundled {} pack {} version not found under {}; "
                            "will not add its world reference at this root",
                            logName(kind), pack.uuid, installedRoot.string());
            } else {
                (kind == PackKind::Behavior ? installedBehavior : installedResource).push_back(pack);
            }
        }
    }
    auto const worlds   = gameData / "minecraftWorlds";
    std::error_code ec;
    if (!fs::is_directory(worlds, ec) || ec) {
        result.error = "minecraftWorlds directory not found or inaccessible under assumed root " + gameData.string();
        if (ec) result.error += ": " + ec.message();
        logger.warn("TaCZ: {}; active game storage is not confirmed", result.error);
        reportProfileStorageCandidates(logger, modRootPath);
        return result;
    }

    for (auto const& entry : fs::directory_iterator(worlds, ec)) {
        if (ec) break;
        if (!entry.is_directory()) {
            continue;
        }
        ++result.worldsScanned;
        auto const worldName = entry.path().filename().string();

        bool worldUpdated = false;
        for (auto const kind : {PackKind::Behavior, PackKind::Resource}) {
            auto const& packs = kind == PackKind::Behavior ? installedBehavior : installedResource;
            if (packs.empty()) {
                continue;
            }
            auto const update = updateWorldFile(entry.path() / worldFileName(kind), packs);
            result.versionMismatches += update.versionMismatches;
            if (update.versionMismatches) {
                logger.warn("TaCZ: {}: {} {} pack(s) have a different or invalid world-list version; left unchanged",
                            worldName, update.versionMismatches, logName(kind));
            }
            if (!update.error.empty()) logger.warn("TaCZ: {}: {}", worldName, update.error);
            if (!update.added) continue;
            worldUpdated = true;
            if (kind == PackKind::Behavior) {
                result.behaviorPacksActivated += update.added;
            } else {
                result.resourcePacksActivated += update.added;
            }
            logger.info("TaCZ: added {} {} pack reference(s) for world {}",
                        update.added, logName(kind), worldName);
        }
        if (worldUpdated) ++result.worldsUpdated;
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
        logger.info("TaCZ: no world directories found at the assumed root; "
                    "the active game storage may be elsewhere");
    }
    return result;
}

} // namespace tacz::android
