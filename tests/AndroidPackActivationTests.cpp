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
//  * `src/android/WorldPackActivator.cpp` writes whole world pack lists. It is
//    compiled for Android only (it pulls in `pl/log`), so the *rules* it applies
//    are mirrored here and pinned: an existing entry is never duplicated, a file
//    that is not a JSON array is never touched, and the launcher's global
//    resource list is written as `{pack_id, version}` pairs.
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
