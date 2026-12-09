#include <doctest/doctest.h>
#include <cmath>
#include <limits>
#include "model/HeatHud.h"

using namespace tacz::model::heatHud;

TEST_CASE("HeatHud: overheat frame floor matches Java (1, 0.1, 0.1) and (1, 1, 0.1)") {
    CHECK(frameColor(false, 0) == 0xFFFFFF);
    CHECK(frameColor(false, 15) == 0xFFFFFF);
    CHECK(frameColor(true, 0) == 0xFF1A1A);
    CHECK(frameColor(true, 9) == 0xFF1A1A);
    CHECK(frameColor(true, 10) == 0xFFFF1A);
    CHECK(frameColor(true, 19) == 0xFFFF1A);
    CHECK(frameColor(true, 20) == 0xFF1A1A);
}

TEST_CASE("HeatHud: bar color and label match HeatBarOverlay") {
    CHECK(color(0.0f, false, 0) == 0xFFFFFF);
    CHECK(color(0.39f, false, 0) == 0xFFFFFF);
    CHECK(color(0.65f, false, 0) == 0xFFFF00);
    CHECK(color(1.0f, false, 0) == 0xFF0000);
    CHECK(color(0.5f, true, 0) == 0xFF0000);
    CHECK(color(0.5f, true, 10) == 0xFFFF00);

    CHECK(label(0.0f, false) == "0.0%");
    CHECK(label(0.125f, false) == "12.5%");
    CHECK(label(1.0f, false) == "100.0%");
    CHECK(label(0.5f, true) == "!OVERHEAT!");
}

TEST_CASE("HeatHud: centerPos reproduces Java integer-truncation cooldown tremble") {
    float s = scale(0.875f, 0.0f);
    CHECK(s == doctest::Approx(0.85f));

    auto const p1 = centerPos(427.0f, 240.0f, 0.875f);
    CHECK(p1.x == doctest::Approx(static_cast<float>(static_cast<int>(427.0f / 0.875f) / 2) * 0.875f));
    CHECK(p1.y == doctest::Approx(static_cast<float>(static_cast<int>(240.0f / 0.875f) / 2) * 0.875f));

    auto const p2 = centerPos(427.0f, 240.0f, 0.85f);
    CHECK(p2.x != doctest::Approx(p1.x));
    CHECK(std::abs(p2.x - 213.5f) <= 1.0f);

    // Invalid scale guard
    auto const fallback = centerPos(400.0f, 200.0f, 0.0f);
    CHECK(fallback.x == doctest::Approx(200.0f));
    CHECK(fallback.y == doctest::Approx(100.0f));
    auto const nanFallback = centerPos(400.0f, 200.0f, std::numeric_limits<float>::quiet_NaN());
    CHECK(nanFallback.x == doctest::Approx(200.0f));
    CHECK(nanFallback.y == doctest::Approx(100.0f));
}
