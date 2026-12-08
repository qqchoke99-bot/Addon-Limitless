#include <doctest/doctest.h>
#include <limits>
#include "model/KillAmount.h"

using namespace tacz::model::killamount;

TEST_CASE("KillAmount: inactive, single and double-digit formatting, and reset") {
    KillAmountState state;
    CHECK_FALSE(state.sample(1000, 3000).visible);

    state.markKill(1000, 3000);
    auto s1 = state.sample(1000, 3000);
    REQUIRE(s1.visible);
    CHECK(s1.text == "\xE2\x98\xA0 x 01");
    CHECK(s1.alpha == doctest::Approx(1.0f));

    for (int i = 2; i <= 10; ++i) {
        state.markKill(1000 + i * 100, 3000);
    }
    auto s10 = state.sample(2000, 3000);
    REQUIRE(s10.visible);
    CHECK(s10.text == "\xE2\x98\xA0 x 10");

    state.reset();
    CHECK_FALSE(state.sample(2000, 3000).visible);
}

TEST_CASE("KillAmount: timeout expiry and streak reset") {
    KillAmountState state;
    state.markKill(1000, 3000);
    state.markKill(4000, 3000); // exact boundary (elapsed == timeoutMs) continues streak
    CHECK(state.count == 2);
    CHECK(state.sample(7000, 3000).visible);
    CHECK_FALSE(state.sample(7001, 3000).visible);

    state.markKill(7001, 3000); // elapsed > timeoutMs resets streak
    CHECK(state.count == 1);
    auto s = state.sample(7001, 3000);
    REQUIRE(s.visible);
    CHECK(s.text == "\xE2\x98\xA0 x 01");

    // Backwards clock guard
    CHECK_FALSE(state.sample(7000, 3000).visible);
}

TEST_CASE("KillAmount: alpha stays 1.0 for first 2/3 of timeout then fades to 15/255") {
    KillAmountState state;
    state.markKill(0, 3000);

    CHECK(state.sample(0, 3000).alpha == doctest::Approx(1.0f));
    CHECK(state.sample(2000, 3000).alpha == doctest::Approx(1.0f));

    // Midpoint of fade window [2000, 3000] -> halfway from 1.0 to 15/255
    float const expectedMid = 1.0f - 0.5f * (240.0f / 255.0f);
    CHECK(state.sample(2500, 3000).alpha == doctest::Approx(expectedMid));

    // End of timeout -> 15.0f / 255.0f
    CHECK(state.sample(3000, 3000).alpha == doctest::Approx(15.0f / 255.0f));
}

TEST_CASE("KillAmount: HSV color shifts from yellow-orange to red at 30+ kills") {
    KillAmountState state;
    state.markKill(100, 3000);
    auto const c1 = state.sample(100, 3000).rgb24;
    CHECK(((c1 >> 16) & 0xFFu) == 255);
    CHECK(((c1 >> 8) & 0xFFu) > 200);
    CHECK((c1 & 0xFFu) == 63);

    for (int i = 2; i <= 15; ++i) {
        state.markKill(100 + i, 3000);
    }
    auto const c15 = state.sample(120, 3000).rgb24;
    CHECK(((c15 >> 8) & 0xFFu) < ((c1 >> 8) & 0xFFu));

    for (int i = 16; i <= 30; ++i) {
        state.markKill(100 + i, 3000);
    }
    auto const c30 = state.sample(140, 3000).rgb24;
    CHECK(c30 == 0xFF3F3F);

    state.markKill(145, 3000); // 31st kill clamps at hue = 0
    CHECK(state.sample(145, 3000).rgb24 == 0xFF3F3F);
}

TEST_CASE("KillAmount: duration config clamping") {
    CHECK(clampDurationSeconds(3.0) == doctest::Approx(3.0));
    CHECK(clampDurationSeconds(0.01) == doctest::Approx(0.1));
    CHECK(clampDurationSeconds(120.0) == doctest::Approx(60.0));
    CHECK(clampDurationSeconds(std::numeric_limits<double>::quiet_NaN()) == doctest::Approx(3.0));
    CHECK(durationMsFromSeconds(3.0) == 3000);
    CHECK(durationMsFromSeconds(0.0) == 100);
    CHECK(durationMsFromSeconds(999.0) == 60000);
}
