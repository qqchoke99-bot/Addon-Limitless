#pragma once

// A couple of upstream tests assert on inputs that are not published in either
// upstream repository, so they cannot run from a clean checkout:
//
//   * tests/TracerLengthTests.cpp reads a hand-authored Java tracer geometry,
//     _reference/TACZ-1.2.0/src/main/resources/assets/tacz/models/bedrock/basic_bullet.json,
//     which does not exist in the Java TACZ repositories.
//
// Rather than fabricate that fixture, the test returns early when it is absent.
// The early return is a no-op everywhere the fixture does exist.

#include <cstdlib>
#include <filesystem>

namespace tacz::test {

[[nodiscard]] inline bool fileExists(std::filesystem::path const& path) {
    std::error_code ec;
    return std::filesystem::exists(path, ec);
}

} // namespace tacz::test
