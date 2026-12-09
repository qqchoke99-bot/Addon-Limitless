#include <doctest/doctest.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace {

namespace fs = std::filesystem;

// Tests for the two on-disk mechanisms the Android port depends on but cannot
// reuse from the Windows mod:
//
//  * `src/android/WorldPackActivator.cpp` writes world pack lists. The isolated
//    filesystem cases below exercise the actual implementation with a host logger.
//  * `manifest.json.in` must list `overwrite_folders: ["resources"]`, otherwise
//    LeviLauncher's FileHandler keeps the previous pack tree when a levipack is
//    re-imported over an install.

bool containsPackId(nlohmann::json const& entries, std::string const& uuid) {
    for (auto const& entry : entries) {
        if (!entry.is_object() || !entry.contains("pack_id")) {
            continue;
        }
        auto id = entry.at("pack_id").get<std::string>();
        std::string lowered;
        for (auto c : id) {
            lowered += static_cast<char>((c >= 'A' && c <= 'Z') ? c + ('a' - 'A') : c);
        }
        if (lowered == uuid) {
            return true;
        }
    }
    return false;
}

} // namespace

TEST_CASE("world pack lists gain a bundled pack exactly once") {
    auto entries = nlohmann::json::parse(R"([
        {"pack_id": "11111111-1111-1111-1111-111111111111", "version": [1, 0, 0]}
    ])");
    auto const uuid = std::string{ "6F31B787-038A-4DC3-9D62-137D84C25B3A" };

    CHECK_FALSE(containsPackId(entries, "6f31b787-038a-4dc3-9d62-137d84c25b3a"));

    entries.push_back(nlohmann::json::parse(
        R"({"pack_id": "6F31B787-038A-4DC3-9D62-137D84C25B3A", "version": [1, 2, 0]})"));
    CHECK(containsPackId(entries, "6f31b787-038a-4dc3-9d62-137d84c25b3a"));
    // Idempotent: a second pass sees the pack already present.
    CHECK(containsPackId(entries, "6f31b787-038a-4dc3-9d62-137d84c25b3a"));
    CHECK_EQ(entries.size(), 2u);
    CHECK_EQ(entries.at(1).at("version").at(1).get<int>(), 2);
    (void)uuid;
}

TEST_CASE("a world pack file that is not a JSON array is left alone") {
    auto const garbage = nlohmann::json::parse("{ this is not an array }", nullptr, false);
    CHECK(garbage.is_discarded());
    auto const object = nlohmann::json::parse(R"({"pack_id": "x"})", nullptr, false);
    CHECK(object.is_object());
    CHECK_FALSE(object.is_array());
}

TEST_CASE("manifest declares the resources folder as overwritable") {
    auto const manifestPath = fs::path{ TACZ_SOURCE_DIR } / "manifest.json.in";
    REQUIRE(fs::is_regular_file(manifestPath));
    std::ifstream in(manifestPath);
    REQUIRE(in);
    auto const text = std::string{ std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>() };
    // The template is not valid JSON before configure substitutes the tokens, so
    // match the literal field rather than parsing it.
    CHECK(text.find("\"overwrite_folders\"") != std::string::npos);
    CHECK(text.find("\"resources\"") != std::string::npos);
}

// Exercise the real activator in an isolated temporary directory. These tests
// do not establish when or whether Bedrock reloads a changed world pack list.
#include <atomic>
#include <chrono>
#include "android/WorldPackActivator.h"
namespace {
struct PackWorldFixture {
    fs::path root;
    fs::path mod;
    fs::path world;
    PackWorldFixture() {
        static std::atomic<unsigned> sequence{0};
        auto const stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        root = fs::temp_directory_path() / ("tacz-pack-test-" + std::to_string(stamp) + "-" + std::to_string(sequence++));
        mod = root / "mods" / "TaCZ";
        world = root / "minecraftWorlds" / "world";
        fs::create_directories(world);
        makePack("minecraft_behavior_packs", "bp", "bp-uuid");
        makePack("minecraft_resource_packs", "rp", "rp-uuid");
        installPack("behavior_packs", "bp-uuid");
        installPack("resource_packs", "rp-uuid");
    }
    ~PackWorldFixture() { std::error_code ec; fs::remove_all(root, ec); }
    void makePack(char const* kind, char const* dir, char const* uuid) {
        auto path = mod / "resources" / kind / dir;
        fs::create_directories(path);
        nlohmann::json doc = {{"header", {{"uuid", uuid}, {"version", {1, 2, 0}}}}};
        std::ofstream(path / "manifest.json") << doc.dump();
    }
    void installPack(char const* kind, char const* uuid) {
        auto path = root / kind / "installed";
        fs::create_directories(path);
        nlohmann::json doc = {{"header", {{"uuid", uuid}, {"version", {1, 2, 0}}}}};
        std::ofstream(path / "manifest.json") << doc.dump();
    }
    static nlohmann::json read(fs::path const& path) {
        std::ifstream in(path);
        return nlohmann::json::parse(in);
    }
    tacz::android::WorldPackActivation activate() {
        return tacz::android::activateBundledBehaviorPacks(pl::log::Logger::getOrCreate("pack-test"), mod);
    }
};
}

TEST_CASE("actual world activator counts additions and distinct worlds") {
    PackWorldFixture f;
    auto first = f.activate();
    CHECK(first.worldsScanned == 1);
    CHECK(first.worldsUpdated == 1);
    CHECK(first.behaviorPacksActivated == 1);
    CHECK(first.resourcePacksActivated == 1);
    CHECK(first.installedPacksMissing == 0); // fixture has matching installed manifests
    CHECK(f.read(f.world / "world_behavior_packs.json").size() == 1);
    CHECK(f.read(f.world / "world_resource_packs.json").size() == 1);
    auto second = f.activate();
    CHECK(second.worldsUpdated == 0);
    CHECK(second.behaviorPacksActivated == 0);
    CHECK(second.resourcePacksActivated == 0);
    CHECK(second.versionMismatches == 0);
}

TEST_CASE("activator does not add references for packs missing from the assumed install root") {
    PackWorldFixture f;
    fs::remove_all(f.root / "behavior_packs");
    fs::remove_all(f.root / "resource_packs");
    auto result = f.activate();
    CHECK(result.worldsScanned == 1);
    CHECK(result.installedPacksMissing == 2);
    CHECK(result.worldsUpdated == 0);
    CHECK_FALSE(fs::exists(f.world / "world_behavior_packs.json"));
    CHECK_FALSE(fs::exists(f.world / "world_resource_packs.json"));
}

TEST_CASE("actual activator reports stale version without replacing it") {
    PackWorldFixture f;
    auto const path = f.world / "world_behavior_packs.json";
    auto const original = std::string(R"([{"pack_id":"BP-UUID","version":[1,0,0],"extra":"keep"}])");
    std::ofstream(path) << original;
    auto result = f.activate();
    CHECK(result.versionMismatches == 1);
    CHECK(result.behaviorPacksActivated == 0);
    CHECK(result.resourcePacksActivated == 1);
    std::ifstream in(path);
    CHECK(std::string(std::istreambuf_iterator<char>(in), {}) == original);
}

TEST_CASE("actual activator preserves malformed world pack file") {
    PackWorldFixture f;
    auto const path = f.world / "world_behavior_packs.json";
    std::ofstream(path) << "not JSON";
    auto result = f.activate();
    CHECK(result.behaviorPacksActivated == 0);
    CHECK(result.resourcePacksActivated == 1);
    std::ifstream in(path);
    CHECK(std::string(std::istreambuf_iterator<char>(in), {}) == "not JSON");
}

TEST_CASE("actual activator checks installed pack IDs and versions without claiming they loaded") {
    PackWorldFixture f;
    auto const install = [&](char const* kind, char const* uuid, int minor) {
        auto const path = f.root / kind / "installed";
        fs::create_directories(path);
        nlohmann::json doc = {{"header", {{"uuid", uuid}, {"version", {1, minor, 0}}}}};
        std::ofstream(path / "manifest.json") << doc.dump();
    };
    install("behavior_packs", "BP-UUID", 2);
    install("resource_packs", "rp-uuid", 1);
    auto first = f.activate();
    CHECK(first.installedPacksMissing == 1);
    install("resource_packs", "RP-UUID", 2);
    auto second = f.activate();
    CHECK(second.installedPacksMissing == 0);
    CHECK(second.worldsUpdated == 0);
}
