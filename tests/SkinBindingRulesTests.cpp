#include <doctest/doctest.h>
#include <ostream>
#include "model/ArmSkinRules.h"
#include "model/SkinBindingRules.h"
#include "model/SkinProbeRules.h"

using namespace tacz::model;

TEST_CASE("Skin binding: pointer alias and control identity must both match full ID") {
    struct Row { SkinOwnerIdentity local, observed; char const* a; char const* b; bool match; };
    for (auto row : {Row{{1, 2}, {1, 2}, "A", "A", true},
        Row{{1, 2}, {1, 3}, "A", "A", false}, Row{{1, 2}, {3, 2}, "A", "A", false},
        Row{{1, 2}, {1, 2}, "A", "B", false}, Row{{1, 2}, {1, 2}, "", "", false},
        Row{{0, 2}, {0, 2}, "A", "A", false}, Row{{1, 0}, {1, 0}, "A", "A", false}})
        CHECK(skinBindingMatches(row.local, row.observed, row.a, row.b) == row.match);
}

TEST_CASE("Skin binding: both hooks and unchanged clear epoch are required to publish") {
    for (bool update : {false, true}) for (bool lifetime : {false, true})
        for (bool stopped : {false, true}) for (uint64_t current : {7ull, 8ull})
            CHECK(canPublishSkinObservation(update, lifetime, 7, current, stopped)
                == (update && lifetime && !stopped && current == 7));
}

TEST_CASE("Skin binding: shared control header rejects dead and implausible refcounts") {
    for (auto strong : {-1, 0, 1, 10, 0x1000000})
        for (auto weak : {-1, 0, 1, 10, 0x1000000})
            CHECK(skinReferenceCountsValid(strong, weak)
                == (strong > 0 && strong < 0x1000000 && weak > 0 && weak < 0x1000000));
}

TEST_CASE("Skin binding: every fail close gate has deterministic precedence") {
    struct Row { bool hooks, layout, updating, thread; char const* reason; };
    for (auto row : {Row{false, false, true, false, "skin-lifetime-observer-unavailable"},
        Row{true, false, true, false, "skin-layout-selfcheck-failed"},
        Row{true, true, true, false, "skin-observer-updating"},
        Row{true, true, false, false, "render-thread-changed"}})
        CHECK(std::string_view(skinBindingGate(row.hooks, row.layout, row.updating, row.thread)) == row.reason);
    CHECK(skinBindingGate(true, true, false, true) == nullptr);
}

TEST_CASE("Skin binding: legacy format always chooses default to avoid modern UV islands") {
    for (uint32_t width : {0u, 32u, 64u, 128u, 256u})
        for (uint32_t height : {0u, 32u, 64u, 128u, 256u})
            CHECK(classicSkinTextureSize(width, height) == ((width == 64 || width == 128) && height == width));
    CHECK_FALSE(classicSkinTextureSize(64, 32));
    CHECK_FALSE(classicSkinTextureSize(128, 64));
}

TEST_CASE("Skin binding: imported lowercase slim and case aliases override Wide arm enum") {
    for (auto name : {"geometry.humanoid.customslim", "geometry.humanoid.customSlim", "GEOMETRY.HUMANOID.CUSTOMSLIM"})
        for (auto arm : {SkinArmSize::Slim, SkinArmSize::Wide, SkinArmSize::Unknown})
            CHECK(classicArmWidth(arm, name) == true);
    for (auto name : {"geometry.persona", "geometry.humanoid", "geometry.humanoid.slim", "geometry.humanoid.customslim.extra", ""})
        CHECK_FALSE(classicArmWidth(SkinArmSize::Slim, name));
}

TEST_CASE("Skin binding: memory and fallback categories support bounded diagnostics") {
    for (auto reason : {"local-owner-unreadable", "seh-intercepted", "info-layout-selfcheck-failed"})
        CHECK(skinFallbackClass(reason) == "memory-or-layout");
    CHECK(skinFallbackClass("skin-lifetime-observer-unavailable") == "observer");
    CHECK(skinFallbackClass("texture-pending") == "pending");
    CHECK(skinFallbackClass("nonclassic-or-animated-or-custom-geometry") == "unsupported");
    CHECK(skinFallbackClass("native") == "ready");
}

TEST_CASE("Skin binding: page policy excludes guard noaccess reserved and overflowing ranges") {
    for (uint32_t mode : {0x02u, 0x04u, 0x08u, 0x20u, 0x40u, 0x80u}) {
        CHECK(regionLooksReadable(0x1000, mode));
        CHECK_FALSE(regionLooksReadable(0x1000, mode | 0x100));
        CHECK_FALSE(regionLooksReadable(0x2000, mode));
    }
    CHECK_FALSE(regionLooksReadable(0x1000, 0x01));
    CHECK_FALSE(addressRangeLooksValid(UINTPTR_MAX - 7, 8));
    CHECK(addressRangeLooksValid(UINTPTR_MAX - 7, 7));
}

TEST_CASE("Skin association by id survives a replaced skin object but never an id change") {
    SkinOwnerIdentity local{0x1000, 0x2000};
    struct Row { SkinOwnerIdentity observed; char const* localId; char const* observedId; SkinAssociationMiss miss; char const* name; bool changed; };
    Row const rows[] = {
        {{0x1000, 0x2000}, "skin-a", "skin-a", SkinAssociationMiss::None, "match", false},
        // Changing room close: same id, new object and control block (0.4.92 log).
        {{0x1008, 0x2000}, "skin-a", "skin-a", SkinAssociationMiss::None, "match", true},
        {{0x1000, 0x2008}, "skin-a", "skin-a", SkinAssociationMiss::None, "match", true},
        {{0x1008, 0x2008}, "skin-a", "skin-a", SkinAssociationMiss::None, "match", true},
        {{0x1000, 0x2000}, "skin-a", "skin-b", SkinAssociationMiss::IdDiffers, "id-differs", false},
        {{0x1008, 0x2008}, "skin-a", "skin-b", SkinAssociationMiss::IdDiffers, "id-differs", true},
        {{0x1000, 0x2000}, "", "skin-a", SkinAssociationMiss::IdEmpty, "id-empty", false},
        {{0x1000, 0x2000}, "skin-a", "", SkinAssociationMiss::IdEmpty, "id-empty", false},
        {{0, 0}, "skin-a", "skin-a", SkinAssociationMiss::ObservedAbsent, "observed-absent", true},
        {{0x1000, 0}, "skin-a", "skin-a", SkinAssociationMiss::ObservedAbsent, "observed-absent", true},
    };
    for (auto const& r : rows) {
        auto miss = skinAssociationMiss(local, r.observed, r.localId, r.observedId);
        CHECK(miss == r.miss);
        CHECK(std::string_view(skinAssociationMissName(miss)) == r.name);
        CHECK(skinAssociationObjectChanged(local, r.observed) == r.changed);
        CHECK((miss == SkinAssociationMiss::None) == skinBindingMatchesById(local, r.observed, r.localId, r.observedId));
    }
    SkinOwnerIdentity absent{};
    CHECK(skinAssociationMiss(absent, local, "a", "a") == SkinAssociationMiss::LocalAbsent);
    CHECK(std::string_view(skinAssociationMissName(SkinAssociationMiss::LocalAbsent)) == "local-absent");
    CHECK_FALSE(skinBindingMatchesById(absent, local, "a", "a"));
    CHECK_FALSE(skinBindingMatches(absent, absent, "a", "a"));
}

TEST_CASE("Skin association by id keeps several same-id observations ambiguous for the caller") {
    SkinOwnerIdentity local{0x1000, 0x2000};
    SkinOwnerIdentity observed[] = {{0x1008, 0x2008}, {0x3000, 0x4000}, {0x5000, 0x6000}};
    char const* ids[] = {"skin-a", "skin-a", "skin-b"};
    int matches = 0;
    for (int i = 0; i < 3; ++i) matches += skinBindingMatchesById(local, observed[i], "skin-a", ids[i]) ? 1 : 0;
    CHECK(matches == 2); // the renderer reports skin-association-ambiguous for more than one
    matches = 0;
    for (int i = 0; i < 3; ++i) matches += skinBindingMatchesById(local, observed[i], "skin-b", ids[i]) ? 1 : 0;
    CHECK(matches == 1);
    matches = 0;
    for (int i = 0; i < 3; ++i) matches += skinBindingMatchesById(local, observed[i], "skin-c", ids[i]) ? 1 : 0;
    CHECK(matches == 0);
}
