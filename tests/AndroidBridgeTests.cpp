#include <doctest/doctest.h>

#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#include "android/ClientInstanceSignature.h"
#include "android/ClientAccessorSignatures.h"
#include "android/PlayerAccessorSignatures.h"
#include "android/ModuleMap.h"
#include "android/SignatureScanner.h"

using namespace tacz;

namespace {

std::string hexBytes(std::vector<std::uint8_t> const& bytes) {
    static char const* digits = "0123456789abcdef";
    std::string        out;
    for (auto b : bytes) {
        out.push_back(digits[b >> 4]);
        out.push_back(digits[b & 0x0f]);
    }
    return out;
}

// The real prologue from libminecraftpe.so 1.26.62.01_RC0 at RVA 0x09b7b338.
constexpr std::uint8_t kPrologue[] = {
        0xe8, 0x0f, 0x19, 0xfc, 0xfd, 0x7b, 0x01, 0xa9, 0xfc, 0x6f, 0x02, 0xa9,
        0xfa, 0x67, 0x03, 0xa9, 0xf8, 0x5f, 0x04, 0xa9, 0xf6, 0x57, 0x05, 0xa9,
        0xf4, 0x4f, 0x06, 0xa9, 0xfd, 0x43, 0x00, 0x91, 0xff, 0x03, 0x13, 0xd1,
        0x59, 0xd0, 0x3b, 0xd5, 0x52, 0x98, 0x1b, 0xda, 0x2a, 0x02, 0x03, 0xf5,
        0xf9, 0x40, 0x17, 0x28, 0xf4, 0x03, 0x01, 0x2a, 0xf3, 0x03, 0x00, 0xaa};

} // namespace

TEST_CASE("parsePattern handles hex, wildcards and comments") {
    std::string error;
    auto const  pattern = android::parsePattern("e8 0f ?? 1a ; a comment\nf4", &error);
    CHECK(error.empty());
    REQUIRE(pattern.bytes.size() == 5);
    CHECK(pattern.bytes[0] == 0xe8);
    CHECK(pattern.bytes[1] == 0x0f);
    CHECK(pattern.bytes[2] == 0x00);
    CHECK(pattern.mask[2] == false);
    CHECK(pattern.bytes[3] == 0x1a);
    CHECK(pattern.mask[3] == true);
    CHECK(pattern.bytes[4] == 0xf4);
    CHECK(android::isValid(pattern));
}

TEST_CASE("parsePattern rejects malformed patterns") {
    std::string error;
    CHECK_FALSE(android::isValid(android::parsePattern("e8 0", &error)));
    CHECK_FALSE(error.empty());
    error.clear();
    CHECK_FALSE(android::isValid(android::parsePattern("zz", &error)));
    CHECK_FALSE(error.empty());
    CHECK_FALSE(android::isValid(android::parsePattern("", &error)));
}

TEST_CASE("scanPattern finds every match and honours wildcards") {
    std::vector<std::uint8_t> data = {0x01, 0x02, 0x03, 0x04, 0x01, 0x02, 0x09, 0x04, 0x05};
    auto const               pat   = android::parsePattern("01 02 ?? 04");
    auto const               hits  = android::scanPattern(data, pat);
    REQUIRE(hits.size() == 2);
    CHECK(hits[0] == 0);
    CHECK(hits[1] == 4);
}

TEST_CASE("scanPatternOnce returns npos when absent") {
    std::vector<std::uint8_t> data = {0xaa, 0xbb};
    CHECK(android::scanPatternOnce(data, android::parsePattern("cc")) == std::size_t(-1));
    CHECK(android::scanPatternOnce(data, android::parsePattern("aa")) == 0);
}

TEST_CASE("scanPattern is safe on truncated tails") {
    std::vector<std::uint8_t> data = {0xaa, 0xbb};
    CHECK(android::scanPattern(data, android::parsePattern("aa bb cc")).empty());
    CHECK(android::scanPattern(data, android::parsePattern("?? ?? ??")).empty());
}

TEST_CASE("the ClientInstance::update signature matches the 26.62 prologue exactly once") {
    auto const pattern = android::parsePattern(android::kClientInstanceUpdateSignature);
    REQUIRE(android::isValid(pattern));
    CHECK(pattern.bytes.size() == sizeof(kPrologue));

    auto const data = std::span<std::uint8_t const>(kPrologue, sizeof(kPrologue));
    auto const hits = android::scanPattern(data, pattern);
    REQUIRE(hits.size() == 1);
    CHECK(hits[0] == 0);
}

TEST_CASE("parseMaps reads addresses, permissions, offsets and paths") {
    // The r-- range is the whole-file mapping LeviLauncher makes; the r-x range
    // belongs to the real load. Both share the load bias 0x780e47c000.
    std::string const maps =
            "000000780e47c000-0000007822add000 r-- 00000000 00:00 0 /data/libminecraftpe.so\n"
            "000000782a412000-0000007832a29000 r-x 01bf96000 00:00 0 /data/libminecraftpe.so\n"
            "0000007927c0b000-0000007927c0b100 rw- 00000000 00:00 0 [anon:stack]\n"
            "0000007c5e8b0000-0000007c5e8b8000 rw- 00000000 00:00 0 [anon:thread signal stack]\n";

    auto const modules = android::parseMaps(maps);
    REQUIRE(modules.size() == 1); // anonymous ranges are skipped
    CHECK(modules[0].name == "libminecraftpe.so");
    REQUIRE(modules[0].ranges.size() == 2);
    CHECK(modules[0].ranges[0].start == 0x780e47c000ULL);
    CHECK(modules[0].ranges[0].fileOffset == 0);
    CHECK(modules[0].ranges[0].executable == false);
    CHECK(modules[0].ranges[1].fileOffset == 0x1bf96000ULL);
    CHECK(modules[0].ranges[1].executable == true);
    CHECK(modules[0].base() == 0x780e47c000ULL);
    CHECK(modules[0].readableRanges().size() == 2);
    CHECK(modules[0].containsExecutable(0x782a412000ULL, 8));
    CHECK_FALSE(modules[0].containsExecutable(0x780e47c000ULL, 8));
}

TEST_CASE("Module::base ignores a whole-file mapping that is not the real load") {
    // Real device layout: the whole file mapped read-only at a lower address
    // plus the actual segments, all sharing one bias.
    std::string const maps =
            "000000781eac4000-0000007833125000 r-- 00000000 00:00 0 /data/libminecraftpe.so\n"
            "000000783b8eb000-0000007843f02000 r-x 00000000 00:00 0 /data/libminecraftpe.so\n"
            "0000007843f02000-0000007843f03000 r-x 08617000 00:00 0 /data/libminecraftpe.so\n"
            "0000007845466000-0000007845467000 rwx 09b7b000 00:00 0 /data/libminecraftpe.so\n"
            "000000784ef75000-000000784f8f2000 r-- 13686000 00:00 0 /data/libminecraftpe.so\n";

    auto const modules = android::parseMaps(maps);
    REQUIRE(modules.size() == 1);
    CHECK(modules[0].base() == 0x783b8eb000ULL);
    CHECK(modules[0].containsExecutable(0x783b8eb000ULL + 0x09b7b338ULL, 8));
    CHECK_FALSE(modules[0].containsExecutable(0x781eac4000ULL + 0x09b7b338ULL, 8));
}

namespace {

// The device layout in miniature: a read-only whole-file mapping at a lower
// address plus the real executable mapping, both attributed to the same module.
android::Module makeDeviceShapeModule(std::vector<std::uint8_t>& fileImage,
                                      std::vector<std::uint8_t>& text) {
    android::Module module;
    module.name = "libminecraftpe.so";
    module.ranges.push_back(android::MemoryRange{
            reinterpret_cast<std::uintptr_t>(fileImage.data()),
            reinterpret_cast<std::uintptr_t>(fileImage.data()) + fileImage.size(),
            0, true, false, false, "libminecraftpe.so"});
    module.ranges.push_back(android::MemoryRange{
            reinterpret_cast<std::uintptr_t>(text.data()),
            reinterpret_cast<std::uintptr_t>(text.data()) + text.size(),
            0, true, false, true, "libminecraftpe.so"});
    return module;
}

} // namespace

TEST_CASE("locatePattern translates a pristine whole-file hit through the load bias") {
    // Another mod (SPZR) already patched the executable copy, so the signature
    // only matches in the read-only whole-file mapping. It still has to resolve
    // to the loaded address, not to the read-only mapping.
    static std::vector<std::uint8_t> fileImage(0x1000, 0x00);
    static std::vector<std::uint8_t> text(0x1000, 0x11);   // patched: no match
    std::memcpy(fileImage.data() + 0x100, kPrologue, sizeof(kPrologue));

    auto const module = makeDeviceShapeModule(fileImage, text);
    std::uintptr_t const textBase = reinterpret_cast<std::uintptr_t>(text.data());
    REQUIRE(module.base() == textBase);

    auto const pattern = android::parsePattern(android::kClientInstanceUpdateSignature);
    auto const hits    = android::locatePattern(module, pattern);
    REQUIRE(hits.size() == 1);
    CHECK(hits.front() == textBase + 0x100);
}

TEST_CASE("locatePattern collapses a hit seen through both mappings") {
    static std::vector<std::uint8_t> fileImage(0x1000, 0x00);
    static std::vector<std::uint8_t> text(0x1000, 0x00);
    std::memcpy(fileImage.data() + 0x100, kPrologue, sizeof(kPrologue));
    std::memcpy(text.data() + 0x100, kPrologue, sizeof(kPrologue));

    auto const module = makeDeviceShapeModule(fileImage, text);
    auto const pattern = android::parsePattern(android::kClientInstanceUpdateSignature);
    auto const hits    = android::locatePattern(module, pattern);
    REQUIRE(hits.size() == 1);
    CHECK(hits.front() == reinterpret_cast<std::uintptr_t>(text.data()) + 0x100);
}

TEST_CASE("loadedAddressForHit rejects offsets that miss the executable image") {
    static std::vector<std::uint8_t> fileImage(0x1000, 0x00);
    static std::vector<std::uint8_t> text(0x1000, 0x11);
    auto const                       module = makeDeviceShapeModule(fileImage, text);

    bool accepted = true;
    auto const bogus =
            android::loadedAddressForHit(module, module.ranges[0], 0x1000, 52, accepted);
    CHECK_FALSE(accepted);
    CHECK(bogus == 0);

    accepted = false;
    auto const direct =
            android::loadedAddressForHit(module, module.ranges[1], 0x100, 52, accepted);
    REQUIRE(accepted);
    CHECK(direct == reinterpret_cast<std::uintptr_t>(text.data()) + 0x100);
}

TEST_CASE("findModule matches on a file-name substring") {
    auto const modules = android::parseMaps(
            "0000000000000000-0000000000001000 r-- 0 0:0 0 /a/libfoo.so\n");
    REQUIRE(modules.size() == 1);
    CHECK(android::findModule(modules, "libfoo.so") == &modules[0]);
    CHECK(android::findModule(modules, "libbar.so") == nullptr);
}

TEST_CASE("parseMaps tolerates malformed lines") {
    auto const modules = android::parseMaps("not a maps line\n\n"
                                           "0-10 r-- 0 0:0 0 /x/liby.so\n");
    REQUIRE(modules.size() == 1);
    CHECK(modules[0].ranges[0].start == 0);
    CHECK(modules[0].ranges[0].size() == 0x10);
}

TEST_CASE("client accessor signatures are distinct and parse completely") {
    auto const region = android::parsePattern(android::kClientRegionSignature);
    auto const player = android::parsePattern(android::kClientPlayerSignature);
    REQUIRE(android::isValid(region));
    REQUIRE(android::isValid(player));
    CHECK(region.bytes.size() == 72);
    CHECK(player.bytes.size() == 72);
    CHECK(android::matchesAt(region.bytes, 0, region));
    CHECK(android::matchesAt(player.bytes, 0, player));
    CHECK_FALSE(android::matchesAt(player.bytes, 0, region));
    CHECK_FALSE(android::matchesAt(region.bytes, 0, player));
}

TEST_CASE("target player carried-item diagnostic signature parses") {
    auto const pattern = android::parsePattern(android::kPlayerCarriedItemSignature);
    REQUIRE(android::isValid(pattern));
    CHECK(pattern.bytes.size() == 44);
    CHECK(android::matchesAt(pattern.bytes, 0, pattern));
}
