#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <span>

#include "model/TooltipStyle.h"

namespace {
namespace tip = tacz::model::tooltip;

// Bedrock 0.4.115 native gun capture, converted from XYXY and UVUV to origins and spans.
constexpr tip::NineSliceQuad nativeGunQuads[] = {
    {0.f, 0.f, 4.f, 4.f, 0.f, 0.f, 0.25f, 0.25f},
    {4.f, 0.f, 150.f, 4.f, 0.25f, 0.f, 0.5f, 0.25f},
    {154.f, 0.f, 4.f, 4.f, 0.75f, 0.f, 0.25f, 0.25f},
    {0.f, 4.f, 4.f, 130.f, 0.f, 0.25f, 0.25f, 0.5f},
    {4.f, 4.f, 150.f, 130.f, 0.25f, 0.25f, 0.5f, 0.5f},
    {154.f, 4.f, 4.f, 130.f, 0.75f, 0.25f, 0.25f, 0.5f},
    {0.f, 134.f, 4.f, 4.f, 0.f, 0.75f, 0.25f, 0.25f},
    {4.f, 134.f, 150.f, 4.f, 0.25f, 0.75f, 0.5f, 0.25f},
    {154.f, 134.f, 4.f, 4.f, 0.75f, 0.75f, 0.25f, 0.25f},
};

constexpr float quietNaN = std::numeric_limits<float>::quiet_NaN();
constexpr float infinity = std::numeric_limits<float>::infinity();
constexpr float maxFloat = std::numeric_limits<float>::max();

void checkLayout(tip::BoxLayout const& actual, tip::BoxLayout const& expected) {
    CHECK(actual.boxX == expected.boxX);
    CHECK(actual.boxY == expected.boxY);
    CHECK(actual.boxW == expected.boxW);
    CHECK(actual.boxH == expected.boxH);
    CHECK(actual.textX == expected.textX);
    CHECK(actual.textY == expected.textY);
    CHECK(actual.textW == expected.textW);
    CHECK(actual.textH == expected.textH);
    CHECK(actual.lineStep == expected.lineStep);
    CHECK(actual.scale == expected.scale);
    CHECK(actual.flippedLeft == expected.flippedLeft);
}

void checkQuad(tip::NineSliceQuad const& actual, tip::NineSliceQuad const& expected) {
    CHECK(actual.x == expected.x);
    CHECK(actual.y == expected.y);
    CHECK(actual.w == expected.w);
    CHECK(actual.h == expected.h);
    CHECK(actual.u == expected.u);
    CHECK(actual.v == expected.v);
    CHECK(actual.du == expected.du);
    CHECK(actual.dv == expected.dv);
}

void checkQuads(tip::NineSliceBatch const& batch, std::span<tip::NineSliceQuad const> expected) {
    REQUIRE(batch.count == expected.size());
    for (std::size_t index = 0; index < expected.size(); ++index) {
        CAPTURE(index);
        checkQuad(batch.quads[index], expected[index]);
    }
}

void checkTiling(tip::NineSliceBatch const& batch, float x, float y, float w, float h) {
    REQUIRE(batch.count <= batch.quads.size());
    float area = 0.f;
    for (std::size_t index = 0; index < batch.count; ++index) {
        CAPTURE(index);
        auto const& quad = batch.quads[index];
        CHECK(quad.x >= x);
        CHECK(quad.y >= y);
        CHECK(quad.x + quad.w <= x + w);
        CHECK(quad.y + quad.h <= y + h);
        CHECK(quad.w > 0.f);
        CHECK(quad.h > 0.f);
        CHECK(quad.du > 0.f);
        CHECK(quad.dv > 0.f);
        area += quad.w * quad.h;
        for (std::size_t otherIndex = 0; otherIndex < index; ++otherIndex) {
            CAPTURE(otherIndex);
            auto const& other = batch.quads[otherIndex];
            float const overlapW = std::min(quad.x + quad.w, other.x + other.w) - std::max(quad.x, other.x);
            float const overlapH = std::min(quad.y + quad.h, other.y + other.h) - std::max(quad.y, other.y);
            CHECK((overlapW <= 0.f || overlapH <= 0.f));
        }
    }
    CHECK(area == w * h);
}
} // namespace

TEST_SUITE("TooltipStyleTests") {

TEST_CASE("tooltip layout matches the Bedrock 0.4.115 native inventory samples") {
    SUBCASE("minecraft:diamond has one line") {
        auto const box = tip::computeTooltipLayout(396.1667f, 241.f, 18.f, 10.f, 1, 640.f, 346.f);
        checkLayout(box, {406.1667f, 231.f, 27.f, 18.f, 411.1667f, 236.f, 18.f, 10.f, 10.f, 1.f, false});
    }
    SUBCASE("tacz:762x39 has three lines") {
        auto const box = tip::computeTooltipLayout(404.33334f, 236.f, 82.f, 10.f, 3, 640.f, 346.f);
        checkLayout(box, {414.33334f, 226.f, 91.f, 38.f, 419.33334f, 231.f, 82.f, 30.f, 10.f, 1.f, false});
    }
    SUBCASE("tacz:hk416d has thirteen lines and clamps to the bottom margin") {
        auto const box = tip::computeTooltipLayout(318.5f, 233.5f, 149.f, 10.f, 13, 640.f, 346.f);
        checkLayout(box, {328.5f, 207.5f, 158.f, 138.f, 333.5f, 212.5f, 149.f, 130.f, 10.f, 1.f, false});
        CHECK(box.boxY + box.boxH == 345.5f);
    }
}

TEST_CASE("tooltip layout flips left when the right-side placement overflows") {
    // Cursor and text measurements from the 0.4.115 RefitScreen scope capture.
    constexpr float cursorX = 623.5f;
    auto const box = tip::computeTooltipLayout(cursorX, 27.333334f, 113.f, 10.f, 6, 640.f, 346.f);
    checkLayout(box, {491.5f, 17.333334f, 122.f, 68.f, 496.5f, 22.333334f, 113.f, 60.f, 10.f, 1.f, true});
    CHECK(cursorX - (box.boxX + box.boxW) == 10.f);
}

TEST_CASE("tooltip layout stays on the right when it exactly fits the margin") {
    auto const box = tip::computeTooltipLayout(602.5f, 50.f, 18.f, 10.f, 1, 640.f, 346.f);
    CHECK_FALSE(box.flippedLeft);
    CHECK(box.boxX == 612.5f);
    CHECK(box.boxX + box.boxW == 639.5f);
}

TEST_CASE("tooltip layout clamps when both cursor-relative placements lack room") {
    SUBCASE("the box fits the viewport at full scale") {
        auto const box = tip::computeTooltipLayout(35.f, 50.f, 18.f, 10.f, 1, 40.f, 60.f);
        checkLayout(box, {12.5f, 40.f, 27.f, 18.f, 17.5f, 45.f, 18.f, 10.f, 10.f, 1.f, false});
        CHECK(box.boxX + box.boxW == 40.f - tip::ViewportMargin);
    }
    SUBCASE("the viewport width scales the entire box by half") {
        auto const box = tip::computeTooltipLayout(38.f, 40.f, 71.f, 10.f, 3, 41.f, 60.f);
        checkLayout(box, {0.5f, 30.f, 40.f, 19.f, 3.f, 32.5f, 35.5f, 15.f, 5.f, 0.5f, false});
        CHECK(box.boxX == tip::ViewportMargin);
        CHECK(box.boxX + box.boxW == 41.f - tip::ViewportMargin);
    }
}

TEST_CASE("tooltip layout scales uniformly when height limits the box") {
    auto const box = tip::computeTooltipLayout(60.f, 40.f, 18.f, 10.f, 8, 160.f, 45.f);
    checkLayout(box, {70.f, 0.5f, 13.5f, 44.f, 72.5f, 3.f, 9.f, 40.f, 5.f, 0.5f, false});
    CHECK(box.boxY == tip::ViewportMargin);
    CHECK(box.boxY + box.boxH == 45.f - tip::ViewportMargin);
}

TEST_CASE("tooltip layout clamps above the top-left viewport margin") {
    auto const box = tip::computeTooltipLayout(0.f, 0.f, 18.f, 10.f, 1, 640.f, 346.f);
    checkLayout(box, {10.f, 0.5f, 27.f, 18.f, 15.f, 5.5f, 18.f, 10.f, 10.f, 1.f, false});
    CHECK(box.boxY == tip::ViewportMargin);
}

TEST_CASE("tooltip layout is empty for non-finite inputs on any axis") {
    for (float const value : {quietNaN, infinity, -infinity}) {
        CAPTURE(value);
        checkLayout(tip::computeTooltipLayout(value, 20.f, 18.f, 10.f, 1, 640.f, 346.f), {});
        checkLayout(tip::computeTooltipLayout(20.f, value, 18.f, 10.f, 1, 640.f, 346.f), {});
        checkLayout(tip::computeTooltipLayout(20.f, 20.f, value, 10.f, 1, 640.f, 346.f), {});
        checkLayout(tip::computeTooltipLayout(20.f, 20.f, 18.f, value, 1, 640.f, 346.f), {});
        checkLayout(tip::computeTooltipLayout(20.f, 20.f, 18.f, 10.f, 1, value, 346.f), {});
        checkLayout(tip::computeTooltipLayout(20.f, 20.f, 18.f, 10.f, 1, 640.f, value), {});
    }
}

TEST_CASE("tooltip layout is empty when the content or usable viewport is degenerate") {
    for (float const value : {0.f, -1.f}) {
        CAPTURE(value);
        checkLayout(tip::computeTooltipLayout(20.f, 20.f, value, 10.f, 1, 640.f, 346.f), {});
        checkLayout(tip::computeTooltipLayout(20.f, 20.f, 18.f, value, 1, 640.f, 346.f), {});
    }
    for (float const value : {-1.f, 0.f, 0.5f, 1.f}) {
        CAPTURE(value);
        checkLayout(tip::computeTooltipLayout(20.f, 20.f, 18.f, 10.f, 1, value, 346.f), {});
        checkLayout(tip::computeTooltipLayout(20.f, 20.f, 18.f, 10.f, 1, 640.f, value), {});
    }
    checkLayout(tip::computeTooltipLayout(20.f, 20.f, 18.f, 10.f, 0, 640.f, 346.f), {});
    checkLayout(tip::computeTooltipLayout(20.f, 20.f, 18.f, maxFloat, 2, 640.f, 346.f), {});
}

TEST_CASE("default nine-slice quads match the Bedrock 0.4.115 native gun capture") {
    REQUIRE(tip::DefaultSliceStyle.valid());
    auto const batch = tip::buildNineSliceQuads(0.f, 0.f, 158.f, 138.f, tip::DefaultSliceStyle);
    checkQuads(batch, nativeGunQuads);
    checkTiling(batch, 0.f, 0.f, 158.f, 138.f);
}

TEST_CASE("nine-slice honors asymmetric resource-pack borders and independent UV cuts") {
    tip::SliceStyle const style{
        .w = 2.f, .e = 6.f, .n = 3.f, .s = 5.f,
        .u = {0.f, 0.125f, 0.625f, 1.f},
        .v = {0.f, 0.25f, 0.875f, 1.f},
    };
    constexpr tip::NineSliceQuad expected[] = {
        {10.f, -2.f, 2.f, 3.f, 0.f, 0.f, 0.125f, 0.25f},
        {12.f, -2.f, 16.f, 3.f, 0.125f, 0.f, 0.5f, 0.25f},
        {28.f, -2.f, 6.f, 3.f, 0.625f, 0.f, 0.375f, 0.25f},
        {10.f, 1.f, 2.f, 12.f, 0.f, 0.25f, 0.125f, 0.625f},
        {12.f, 1.f, 16.f, 12.f, 0.125f, 0.25f, 0.5f, 0.625f},
        {28.f, 1.f, 6.f, 12.f, 0.625f, 0.25f, 0.375f, 0.625f},
        {10.f, 13.f, 2.f, 5.f, 0.f, 0.875f, 0.125f, 0.125f},
        {12.f, 13.f, 16.f, 5.f, 0.125f, 0.875f, 0.5f, 0.125f},
        {28.f, 13.f, 6.f, 5.f, 0.625f, 0.875f, 0.375f, 0.125f},
    };
    REQUIRE(style.valid());
    auto const batch = tip::buildNineSliceQuads(10.f, -2.f, 24.f, 20.f, style);
    checkQuads(batch, expected);
    checkTiling(batch, 10.f, -2.f, 24.f, 20.f);
}

TEST_CASE("nine-slice collapses zero-sized borders without leaving gaps") {
    SUBCASE("zero west border omits the first column") {
        tip::SliceStyle const style{.w = 0.f};
        constexpr tip::NineSliceQuad expected[] = {
            {0.f, 0.f, 8.f, 4.f, 0.25f, 0.f, 0.5f, 0.25f},
            {8.f, 0.f, 4.f, 4.f, 0.75f, 0.f, 0.25f, 0.25f},
            {0.f, 4.f, 8.f, 8.f, 0.25f, 0.25f, 0.5f, 0.5f},
            {8.f, 4.f, 4.f, 8.f, 0.75f, 0.25f, 0.25f, 0.5f},
            {0.f, 12.f, 8.f, 4.f, 0.25f, 0.75f, 0.5f, 0.25f},
            {8.f, 12.f, 4.f, 4.f, 0.75f, 0.75f, 0.25f, 0.25f},
        };
        REQUIRE(style.valid());
        auto const batch = tip::buildNineSliceQuads(0.f, 0.f, 12.f, 16.f, style);
        checkQuads(batch, expected);
        checkTiling(batch, 0.f, 0.f, 12.f, 16.f);
    }
    SUBCASE("zero horizontal borders and UV spans leave a vertical three-slice") {
        tip::SliceStyle const style{.w = 0.f, .e = 0.f, .u = {0.f, 0.f, 1.f, 1.f}};
        constexpr tip::NineSliceQuad expected[] = {
            {0.f, 0.f, 12.f, 4.f, 0.f, 0.f, 1.f, 0.25f},
            {0.f, 4.f, 12.f, 8.f, 0.f, 0.25f, 1.f, 0.5f},
            {0.f, 12.f, 12.f, 4.f, 0.f, 0.75f, 1.f, 0.25f},
        };
        REQUIRE(style.valid());
        auto const batch = tip::buildNineSliceQuads(0.f, 0.f, 12.f, 16.f, style);
        checkQuads(batch, expected);
        checkTiling(batch, 0.f, 0.f, 12.f, 16.f);
    }
    SUBCASE("zero borders and UV spans on both axes leave a single quad") {
        tip::SliceStyle const style{
            .w = 0.f, .e = 0.f, .n = 0.f, .s = 0.f,
            .u = {0.f, 0.f, 1.f, 1.f}, .v = {0.f, 0.f, 1.f, 1.f},
        };
        constexpr tip::NineSliceQuad expected[] = {{3.f, 5.f, 12.f, 16.f, 0.f, 0.f, 1.f, 1.f}};
        REQUIRE(style.valid());
        auto const batch = tip::buildNineSliceQuads(3.f, 5.f, 12.f, 16.f, style);
        checkQuads(batch, expected);
        checkTiling(batch, 3.f, 5.f, 12.f, 16.f);
    }
}

TEST_CASE("nine-slice rejects zero UV spans at positive borders or in the center") {
    constexpr std::array<float, 4> zeroFirst{0.f, 0.f, 0.75f, 1.f};
    constexpr std::array<float, 4> zeroLast{0.f, 0.25f, 1.f, 1.f};
    constexpr std::array<float, 4> zeroCenter{0.f, 0.5f, 0.5f, 1.f};
    constexpr struct {
        char const* span;
        tip::SliceStyle style;
    } invalid[] = {
        {"west", {.u = zeroFirst}},
        {"east", {.u = zeroLast}},
        {"north", {.v = zeroFirst}},
        {"south", {.v = zeroLast}},
        {"center column", {.u = zeroCenter}},
        {"center row", {.v = zeroCenter}},
    };
    for (auto const& [span, style] : invalid) {
        CAPTURE(span);
        CHECK_FALSE(style.valid());
        CHECK(tip::buildNineSliceQuads(0.f, 0.f, 12.f, 16.f, style).count == 0);
    }
}

TEST_CASE("nine-slice splits undersized boxes in proportion to opposing borders") {
    tip::SliceStyle const style{.w = 4.f, .e = 6.f, .n = 3.f, .s = 5.f};
    constexpr tip::NineSliceQuad expected[] = {
        {0.f, 0.f, 2.f, 1.5f, 0.f, 0.f, 0.25f, 0.25f},
        {2.f, 0.f, 3.f, 1.5f, 0.75f, 0.f, 0.25f, 0.25f},
        {0.f, 1.5f, 2.f, 2.5f, 0.f, 0.75f, 0.25f, 0.25f},
        {2.f, 1.5f, 3.f, 2.5f, 0.75f, 0.75f, 0.25f, 0.25f},
    };
    auto const batch = tip::buildNineSliceQuads(0.f, 0.f, 5.f, 4.f, style);
    checkQuads(batch, expected);
    checkTiling(batch, 0.f, 0.f, 5.f, 4.f);
}

TEST_CASE("nine-slice drops the center column when the box width equals the border sum") {
    tip::SliceStyle const style{.w = 4.f, .e = 6.f};
    constexpr tip::NineSliceQuad expected[] = {
        {0.f, 0.f, 4.f, 4.f, 0.f, 0.f, 0.25f, 0.25f},
        {4.f, 0.f, 6.f, 4.f, 0.75f, 0.f, 0.25f, 0.25f},
        {0.f, 4.f, 4.f, 8.f, 0.f, 0.25f, 0.25f, 0.5f},
        {4.f, 4.f, 6.f, 8.f, 0.75f, 0.25f, 0.25f, 0.5f},
        {0.f, 12.f, 4.f, 4.f, 0.f, 0.75f, 0.25f, 0.25f},
        {4.f, 12.f, 6.f, 4.f, 0.75f, 0.75f, 0.25f, 0.25f},
    };
    auto const batch = tip::buildNineSliceQuads(0.f, 0.f, 10.f, 16.f, style);
    checkQuads(batch, expected);
    checkTiling(batch, 0.f, 0.f, 10.f, 16.f);
}

TEST_CASE("nine-slice exclusion bits identify the original row-major cells") {
    auto const checkMask = [](std::uint32_t excluded, std::initializer_list<std::size_t> kept) {
        CAPTURE(excluded);
        tip::SliceStyle const style{.excluded = excluded};
        REQUIRE(style.valid());
        auto const batch = tip::buildNineSliceQuads(0.f, 0.f, 158.f, 138.f, style);
        REQUIRE(batch.count == kept.size());
        std::size_t index = 0;
        for (std::size_t const cell : kept) {
            CAPTURE(cell);
            checkQuad(batch.quads[index], nativeGunQuads[cell]);
            ++index;
        }
    };
    checkMask(1u << 4, {0, 1, 2, 3, 5, 6, 7, 8});
    checkMask((1u << 0) | (1u << 2) | (1u << 6) | (1u << 8), {1, 3, 4, 5, 7});
    checkMask(0x1ffu, {});
}

TEST_CASE("nine-slice rejects negative or non-finite border lengths") {
    for (float const value : {-1.f, quietNaN, infinity, -infinity}) {
        CAPTURE(value);
        tip::SliceStyle const invalid[] = {{.w = value}, {.e = value}, {.n = value}, {.s = value}};
        for (std::size_t edge = 0; edge < std::size(invalid); ++edge) {
            CAPTURE(edge);
            CHECK_FALSE(invalid[edge].valid());
            CHECK(tip::buildNineSliceQuads(0.f, 0.f, 158.f, 138.f, invalid[edge]).count == 0);
        }
    }
}

TEST_CASE("nine-slice rejects invalid UV cuts on either axis") {
    constexpr std::array<float, 4> invalid[] = {
        {0.f, 0.75f, 0.25f, 1.f},
        {-0.125f, 0.25f, 0.75f, 1.f},
        {0.f, 0.25f, 0.75f, 1.125f},
        {0.f, quietNaN, 0.75f, 1.f},
        {0.f, 0.25f, 0.75f, infinity},
        {-infinity, 0.25f, 0.75f, 1.f},
        {0.5f, 0.5f, 0.5f, 0.5f},
    };
    for (auto const& cuts : invalid) {
        INFO("UV cuts: ", cuts[0], ", ", cuts[1], ", ", cuts[2], ", ", cuts[3]);
        tip::SliceStyle const invalidU{.u = cuts};
        tip::SliceStyle const invalidV{.v = cuts};
        CHECK_FALSE(invalidU.valid());
        CHECK_FALSE(invalidV.valid());
        CHECK(tip::buildNineSliceQuads(0.f, 0.f, 158.f, 138.f, invalidU).count == 0);
        CHECK(tip::buildNineSliceQuads(0.f, 0.f, 158.f, 138.f, invalidV).count == 0);
    }
}

TEST_CASE("nine-slice is empty for degenerate boxes and non-finite coordinates") {
    auto const& style = tip::DefaultSliceStyle;
    for (float const value : {0.f, -1.f, quietNaN, infinity, -infinity}) {
        CAPTURE(value);
        CHECK(tip::buildNineSliceQuads(0.f, 0.f, value, 138.f, style).count == 0);
        CHECK(tip::buildNineSliceQuads(0.f, 0.f, 158.f, value, style).count == 0);
    }
    for (float const value : {quietNaN, infinity, -infinity}) {
        CAPTURE(value);
        CHECK(tip::buildNineSliceQuads(value, 0.f, 158.f, 138.f, style).count == 0);
        CHECK(tip::buildNineSliceQuads(0.f, value, 158.f, 138.f, style).count == 0);
    }
    CHECK(tip::buildNineSliceQuads(maxFloat, 0.f, maxFloat, 138.f, style).count == 0);
    CHECK(tip::buildNineSliceQuads(0.f, maxFloat, 158.f, maxFloat, style).count == 0);
}

} // TEST_SUITE("TooltipStyleTests")
