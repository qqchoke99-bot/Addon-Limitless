#include <doctest/doctest.h>

#include <cmath>
#include <string>

#include "model/HitboxDebug.h"

using namespace tacz::model::hitboxdebug;

TEST_CASE("Lamium settings parser reads overlays.hitboxes and distance safely") {
    auto const off = parseLamiumSettingsJson(R"({
        "overlays": {
            "chunkBorders": false,
            "hitboxes": false,
            "hitboxDistance": 64.0
        }
    })");
    REQUIRE(off.has_value());
    CHECK_FALSE(off->hitboxes);
    CHECK(off->hitboxDistance == doctest::Approx(64.0));

    auto const on = parseLamiumSettingsJson(R"({
        "overlays": {
            "hitboxes": true,
            "hitboxDistance": 96.5
        }
    })");
    REQUIRE(on.has_value());
    CHECK(on->hitboxes);
    CHECK(on->hitboxDistance == doctest::Approx(96.5));

    // Distance clamped to safe bounds, invalid/partial JSON fails closed.
    auto const huge = parseLamiumSettingsJson(R"({"overlays":{"hitboxes":true,"hitboxDistance":99999}})");
    REQUIRE(huge.has_value());
    CHECK(huge->hitboxDistance == doctest::Approx(512.0));

    CHECK_FALSE(parseLamiumSettingsJson("{broken").has_value());
    CHECK_FALSE(parseLamiumSettingsJson(R"({"overlays":"bad"})").has_value());
    CHECK_FALSE(parseLamiumSettingsJson(R"({"overlays":{"hitboxes":"yes"}})").has_value());
    CHECK_FALSE(parseLamiumSettingsJson(R"({"other":{}})").has_value());
}

TEST_CASE("computeHeadshotBox matches Java eyeY +/- 0.25 without top AABB truncation") {
    // Standing player AABB: 0.6 wide, 1.8 tall; eyeY = 1.62 -> [1.37, 1.87] (not clamped by 1.8).
    auto const standing = computeHeadshotBox({-0.3, 0.0, -0.3}, {0.3, 1.8, 0.3}, 1.62, true, false, false);
    REQUIRE(standing.has_value());
    CHECK(standing->min.x == doctest::Approx(-0.3f));
    CHECK(standing->max.x == doctest::Approx(0.3f));
    CHECK(standing->min.y == doctest::Approx(1.62f - 0.25f));
    CHECK(standing->max.y == doctest::Approx(1.62f + 0.25f));

    // Sneaking player: [1.02, 1.52].
    auto const sneaking = computeHeadshotBox({-0.3, 0.0, -0.3}, {0.3, 1.5, 0.3}, 1.27, true, false, true);
    REQUIRE(sneaking.has_value());
    CHECK(sneaking->min.y == doctest::Approx(1.02f));
    CHECK(sneaking->max.y == doctest::Approx(1.52f));

    // Standard mob (e.g. zombie): eyeHeight = 1.74 -> [65.49, 65.99].
    auto const mob = computeHeadshotBox({10.0, 64.0, -4.0}, {10.6, 65.95, -3.4}, 65.74, false, false, false);
    REQUIRE(mob.has_value());
    CHECK(mob->min.y == doctest::Approx(65.49f));
    CHECK(mob->max.y == doctest::Approx(65.99f));

    // Disjoint eye above AABB: still shows [1.25, 1.75] matching Java eyeY +/- 0.25 (only inverted bounds return nullopt).
    auto const smallMob = computeHeadshotBox({0.0, 0.0, 0.0}, {0.6, 0.5, 0.6}, 0.4, false, false, false);
    REQUIRE(smallMob.has_value());
    CHECK(smallMob->min.y == doctest::Approx(0.15f));
    CHECK(smallMob->max.y == doctest::Approx(0.65f));
}

TEST_CASE("HeadShotAABB config parser, custom box resolver, and edge beams work cleanly") {
    auto const single = parseHeadshotAabbEntry("minecraft:zombie [-0.35, 1.40, -0.35, 0.35, 2.00, 0.35]");
    REQUIRE(single.has_value());
    CHECK(single->first == "minecraft:zombie");
    CHECK(single->second.min.x == doctest::Approx(-0.35f));
    CHECK(single->second.max.y == doctest::Approx(2.00f));

    CHECK_FALSE(parseHeadshotAabbEntry("bad line").has_value());

    auto const entries = parseHeadshotConfigJson(R"({
        "headShotAABB": [
            "minecraft:creeper [-0.3, 1.2, -0.3, 0.3, 1.7, 0.3]",
            "invalid"
        ]
    })");
    auto const map = parseHeadshotAabbEntries(entries);
    CHECK(map.size() == 1);

    // Custom entry overrides default eye band and anchors at feet center.
    auto const customBox = resolveHeadshotBox(
        "minecraft:creeper", map, {9.7, 64.0, -4.3}, {10.3, 65.7, -3.7}, 65.4
    );
    REQUIRE(customBox.has_value());
    CHECK(customBox->min.x == doctest::Approx(9.7f));
    CHECK(customBox->min.y == doctest::Approx(65.2f));
    CHECK(customBox->max.y == doctest::Approx(65.7f));

    CHECK(isHeadshotHit("minecraft:creeper", map, {10.0, 65.5, -4.0}, {10.0, 64.0, -4.0}, 65.4));
    CHECK_FALSE(isHeadshotHit("minecraft:creeper", map, {10.0, 64.8, -4.0}, {10.0, 64.0, -4.0}, 65.4));

    auto const beams = boxEdgeBeamQuadVertices({0.0f, 0.0f, 0.0f}, {1.0f, 2.0f, 1.0f}, 0.01f);
    CHECK(beams.size() == 192);
}

TEST_CASE("HitMessage binary codec round-trips and rejects malformed input") {
    HitMessage const original{0, {123.456, 64.125, -789.5}, true, true};
    auto const bytes = encodeHit(original);
    REQUIRE(bytes.size() == EncodedHitSize);

    auto const decoded = decodeHit(bytes);
    REQUIRE(decoded.has_value());
    CHECK(decoded->dimension == 0);
    CHECK(decoded->entityHit == true);
    CHECK(decoded->headshot == true);
    CHECK(decoded->pos.x == doctest::Approx(123.456));
    CHECK(decoded->pos.y == doctest::Approx(64.125));
    CHECK(decoded->pos.z == doctest::Approx(-789.5));

    // Bad version / length / reserved flag bits.
    std::string badVersion = bytes;
    badVersion[0] = 2;
    CHECK_FALSE(decodeHit(badVersion).has_value());
    CHECK_FALSE(decodeHit(bytes.substr(0, 10)).has_value());

    std::string badFlags = bytes;
    badFlags[5] = 0x10;
    CHECK_FALSE(decodeHit(badFlags).has_value());
}

TEST_CASE("HitMarkerPool lifetime, alpha fade, and bounded capacity") {
    CHECK(alphaFactor(0) == doctest::Approx(1.0f));
    CHECK(alphaFactor(2500) == doctest::Approx(1.0f));
    CHECK(alphaFactor(2750) == doctest::Approx(0.5f));
    CHECK(alphaFactor(3000) == doctest::Approx(0.0f));
    CHECK(alphaFactor(3500) == doctest::Approx(0.0f));

    HitMarkerPool pool;
    pool.capacity = 4;
    for (int i = 0; i < 6; ++i) {
        pool.add(HitMarker{0, {double(i), 64.0, 0.0}, false, false, 1000 + i * 100}, 1000 + i * 100);
    }
    REQUIRE(pool.markers.size() == 4);
    CHECK(pool.markers.front().pos.x == doctest::Approx(2.0));
    CHECK(pool.markers.back().pos.x == doctest::Approx(5.0));

    // At t = 4250: markers created <= 1250 are expired (age >= 3000); 1300..1500 survive.
    pool.prune(4250);
    REQUIRE(pool.markers.size() == 3);
    CHECK(pool.markers.front().createdMs == 1300);

    pool.prune(4500);
    CHECK(pool.markers.empty());
}

TEST_CASE("Hitbox wireframe and solid quad generators produce expected vertex counts and bounds") {
    auto const wire = boxWireframeVertices({-0.04f, -0.04f, -0.04f}, {0.04f, 0.04f, 0.04f});
    CHECK(wire.size() == 24);

    auto const quads = boxSolidQuadVertices({-0.04f, -0.04f, -0.04f}, {0.04f, 0.04f, 0.04f});
    CHECK(quads.size() == 24);
    for (auto const& v : quads) {
        CHECK(std::abs(v.x) == doctest::Approx(0.04f));
        CHECK(std::abs(v.y) == doctest::Approx(0.04f));
        CHECK(std::abs(v.z) == doctest::Approx(0.04f));
    }

    CHECK(HeadshotWireColor.r == doctest::Approx(1.0f));
    CHECK(HeadshotWireColor.g == doctest::Approx(1.0f));
    CHECK(HeadshotWireColor.b == doctest::Approx(0.0f));
    CHECK(HeadshotWireColor.a == doctest::Approx(1.0f));
}
