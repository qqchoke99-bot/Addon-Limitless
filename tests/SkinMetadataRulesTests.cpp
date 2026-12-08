#include <doctest/doctest.h>
#include <ostream>
#include "model/SkinMetadataRules.h"

using namespace tacz::model;
namespace {
SkinMetadataFields clean() { return {false, true, true, true, true, true, 0, 0, 0, 0}; }
}

TEST_CASE("Skin metadata: classic names relax either nonempty geometry JSON only in relaxed mode") {
    for (auto name : {"geometry.humanoid.custom", "geometry.humanoid.customslim", "GEOMETRY.HUMANOID.CUSTOMSLIM"})
        for (bool geometryEmpty : {false, true}) for (bool mutableEmpty : {false, true})
            for (bool strict : {false, true}) {
                auto fields = clean(); fields.geometryEmpty = geometryEmpty; fields.mutableEmpty = mutableEmpty;
                auto decision = classicSkinMetadata(fields, name, 64, 64, strict);
                bool nonempty = !geometryEmpty || !mutableEmpty;
                CHECK(decision.allowed == (!strict || !nonempty));
                CHECK(decision.relaxed == (!strict && nonempty));
                CHECK(std::string_view(skinMetadataRelaxation(decision))
                    == ((!strict && nonempty) ? "geometry-json-nonempty-classic-name" : "none"));
            }
}

TEST_CASE("Skin metadata: persona images pieces and animation independently prohibit relaxation") {
    for (unsigned mask = 0; mask != 64; ++mask) for (bool strict : {false, true}) {
        SkinMetadataFields fields{bool(mask & 1), bool(mask & 2), bool(mask & 4),
            bool(mask & 8), bool(mask & 16), bool(mask & 32)};
        auto decision = classicSkinMetadata(fields, "geometry.humanoid.custom", 128, 128, strict);
        bool base = !fields.persona && fields.imagesEmpty && fields.piecesEmpty && fields.animationEmpty;
        bool nonempty = !fields.geometryEmpty || !fields.mutableEmpty;
        CHECK(decision.allowed == (base && (!strict || !nonempty)));
        CHECK(decision.relaxed == (base && !strict && nonempty));
    }
}

TEST_CASE("Skin metadata: nonclassic and persona geometry names never pass either policy") {
    for (auto name : {"", "geometry.persona_123", "geometry.humanoid", "geometry.humanoid.customslim.extra", "custom"})
        for (bool empty : {false, true}) for (bool strict : {false, true}) {
            auto fields = clean(); fields.geometryEmpty = fields.mutableEmpty = empty;
            auto decision = classicSkinMetadata(fields, name, 64, 64, strict);
            CHECK_FALSE(decision.allowed); CHECK_FALSE(decision.relaxed);
        }
}

TEST_CASE("Skin metadata: relaxation preserves supported sizes including explicit legacy fallback") {
    for (uint32_t width : {0u, 32u, 64u, 128u, 256u})
        for (uint32_t height : {0u, 32u, 64u, 128u, 256u}) for (bool strict : {false, true}) {
            auto fields = clean(); fields.geometryEmpty = false;
            auto decision = classicSkinMetadata(fields, "geometry.humanoid.custom", width, height, strict);
            CHECK(decision.allowed == (!strict && classicSkinTextureSize(width, height)));
            CHECK(decision.relaxed == decision.allowed);
        }
}

TEST_CASE("Skin metadata: geometry determines width source and overrides raw Wide") {
    struct Row { char const* name; bool slim; char const* source; };
    for (auto row : {Row{"geometry.humanoid.customslim", true, "geometry-customslim"},
        Row{"GEOMETRY.HUMANOID.CUSTOMSLIM", true, "geometry-customslim"},
        Row{"geometry.humanoid.custom", false, "geometry-custom"}}) {
        CHECK(classicArmWidth(SkinArmSize::Wide, row.name) == row.slim);
        CHECK(std::string_view(classicSkinWidthSource(row.name)) == row.source);
    }
    CHECK(std::string_view(classicSkinWidthSource("geometry.persona_123")) == "default-steve-unknown-geometry");
}
