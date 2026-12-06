#include <doctest/doctest.h>
#include "gun/InputHandoff.h"
#include "gun/InputSwallow.h"
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

namespace {
struct RightButton {};
struct LeftButton {};
template<class Button> struct Hold {
    bool physical = false, swallowed = false, owned = false;
    unsigned releases = 0, presses = 0;
    bool event(bool down, bool gun, bool gameplay = true, bool synthetic = false) {
        if (synthetic) return false;
        physical = down && gameplay;
        auto d = tacz::gun::swallowDecision(down, down && gun && gameplay, swallowed);
        swallowed = d.pressSwallowed;
        owned = down && gun && gameplay;
        return d.cancel;
    }
    void frame(bool switchedToGun, bool gameplay = true, bool enabled = true, bool reentrant = false) {
        if (!gameplay) physical = owned = false;
        auto d = tacz::input::handoffDecision(physical, swallowed, switchedToGun, gameplay, enabled, reentrant);
        if (d.releaseVanilla) {
            ++releases;
            CHECK_FALSE(event(false, true, gameplay, true));
            CHECK(physical); // synthetic up leaves physical state intact
        }
        if (d.takeOver) { owned = swallowed = true; ++presses; }
    }
    void focusLost() { physical = owned = false; }
};
std::string source(char const* path) {
    std::ifstream in(std::filesystem::path(TACZ_PROJECT_DIR) / path, std::ios::binary);
    REQUIRE(in);
    return {std::istreambuf_iterator<char>(in), {}};
}
}

TEST_CASE_TEMPLATE("Mouse handoff transfers an empty-hand hold exactly once", B, RightButton, LeftButton) {
    Hold<B> b;
    CHECK_FALSE(b.event(true, false));
    b.frame(false);
    CHECK(b.releases == 0);
    b.frame(true);
    CHECK(b.owned);
    CHECK(b.swallowed);
    CHECK(b.releases == 1);
    CHECK(b.presses == 1);
    b.frame(true);
    CHECK(b.releases == 1);
    CHECK(b.event(false, true));
    CHECK_FALSE(b.physical);
    CHECK_FALSE(b.swallowed);
}
TEST_CASE_TEMPLATE("Gun hold switched to empty hand retains swallowed release", B, RightButton, LeftButton) {
    Hold<B> b;
    CHECK(b.event(true, true));
    b.frame(false);
    CHECK(b.releases == 0);
    CHECK(b.event(false, false));
    CHECK_FALSE(b.swallowed);
}
TEST_CASE_TEMPLATE("Released mouse cannot be handed off", B, RightButton, LeftButton) {
    Hold<B> b;
    CHECK_FALSE(b.event(true, false));
    CHECK_FALSE(b.event(false, false));
    b.frame(true);
    CHECK_FALSE(b.owned);
    CHECK(b.releases == 0);
}
TEST_CASE_TEMPLATE("Reentrant decision cannot emit another mouse release", B, RightButton, LeftButton) {
    Hold<B> b;
    b.event(true, false);
    b.frame(true, true, true, true);
    CHECK_FALSE(b.owned);
    CHECK(b.releases == 0);
    CHECK_FALSE(b.event(false, true, true, true));
    CHECK(b.physical);
    b.frame(true);
    CHECK(b.releases == 1);
}
TEST_CASE_TEMPLATE("Focus loss discards pre-input and keeps release pairing", B, RightButton, LeftButton) {
    Hold<B> b;
    b.event(true, false);
    b.focusLost();
    b.frame(true);
    CHECK_FALSE(b.owned);
    CHECK(b.releases == 0);
    b.event(false, true);
    b.event(true, true);
    b.focusLost();
    CHECK(b.event(false, false));
}
TEST_CASE_TEMPLATE("Entering and leaving UI never revives a held pre-input", B, RightButton, LeftButton) {
    Hold<B> b;
    b.event(true, false);
    b.frame(true, false);
    b.frame(true);
    CHECK_FALSE(b.owned);
    CHECK(b.releases == 0);
    CHECK_FALSE(b.event(true, false, false));
    b.frame(true);
    CHECK(b.releases == 0);
    CHECK_FALSE(b.event(false, true));
}
TEST_CASE_TEMPLATE("Rapid gun empty gun switches do not duplicate release or click", B, RightButton, LeftButton) {
    Hold<B> b;
    b.event(true, false);
    b.frame(true);
    b.frame(false);
    b.frame(true);
    b.frame(false);
    CHECK(b.releases == 1);
    CHECK(b.presses == 1);
    CHECK(b.event(false, false));
    CHECK_FALSE(b.event(true, false));
    b.frame(true);
    CHECK(b.releases == 2);
    CHECK(b.presses == 2);
}
TEST_CASE_TEMPLATE("Disabled handoff retains 0.4.61 vanilla release behavior", B, RightButton, LeftButton) {
    Hold<B> b;
    CHECK_FALSE(b.event(true, false));
    b.frame(true, true, false);
    CHECK_FALSE(b.owned);
    CHECK(b.releases == 0);
    CHECK_FALSE(b.event(false, true));
    CHECK(b.event(true, true));
    b.frame(false, true, false);
    CHECK(b.event(false, false));
}
TEST_CASE_TEMPLATE("Fresh press after UI or focus loss can transfer", B, RightButton, LeftButton) {
    Hold<B> b;
    b.event(true, false);
    b.focusLost();
    b.frame(true);
    b.event(false, false);
    b.event(true, false);
    b.frame(true);
    CHECK(b.owned);
    CHECK(b.releases == 1);
}
TEST_CASE("Handoff decision requires every gate for both outputs") {
    for (unsigned mask = 0; mask < 64; ++mask) {
        bool physical = mask & 1, swallowed = mask & 2, switched = mask & 4;
        bool gameplay = mask & 8, enabled = mask & 16, reentrant = mask & 32;
        auto d = tacz::input::handoffDecision(physical, swallowed, switched, gameplay, enabled, reentrant);
        bool expected = physical && !swallowed && switched && gameplay && enabled && !reentrant;
        CHECK(d.releaseVanilla == expected);
        CHECK(d.takeOver == expected);
    }
}
TEST_CASE("Native release uses existing SDK entry and synthetic guard before either handler") {
    auto native = source("src-client/client/gameplay/ClientInputHandoff.cpp");
    CHECK(native.find("Mouse::_instance()") != std::string::npos);
    CHECK(native.find("mouse.feed(button, MouseAction::DataUp, mouse._x, mouse._y, 0, 0, true)") != std::string::npos);
    CHECK(native.find("~ReleaseScope() { syntheticRelease = false; }") != std::string::npos);
    CHECK(native.find("LL_TYPE_INSTANCE_HOOK") == std::string::npos);
    CHECK(native.find("handoffEnabled{true}") != std::string::npos);
    auto shooter = source("src-client/client/gameplay/ClientShooter.cpp");
    auto listener = shooter.find("listeners[0] =");
    REQUIRE(listener != std::string::npos);
    auto body = shooter.substr(listener, 2200);
    CHECK(body.find("if (inputhandoff::synthetic()) return;") < body.find("ActionRight"));
    CHECK(body.find("physicalLeft = down && inGameplay()") != std::string::npos);
    CHECK(shooter.find("releaseVanilla(MouseAction::ActionLeft)") != std::string::npos);
    CHECK(shooter.find("if (decision.takeOver) { triggerDown = true; leftSwallowed = true; }") != std::string::npos);
    CHECK(shooter.find("aim::handoff(switchedToGun, gameplay)") != std::string::npos);
    CHECK(shooter.find("if (inputhandoff::enabled()) triggerDown = false;") != std::string::npos);
    auto aim = source("src-client/client/gameplay/ClientAim.cpp");
    CHECK(aim.find("physicalRight = down && gameplay") != std::string::npos);
    CHECK(aim.find("releaseVanilla(MouseAction::ActionRight)") != std::string::npos);
    CHECK(aim.find("toggleHandoffPending = true;") != std::string::npos);
    CHECK(aim.find("if (!allowed && !toggleHandoffPending)") != std::string::npos);
    CHECK(aim.find("if (!toggleHandoffPending) toggled = false;") != std::string::npos);
    CHECK(aim.find("if (usable) toggleHandoffPending = false;") != std::string::npos);
    CHECK(aim.find("if (!inputhandoff::enabled() || reset || resourcesChanged || !gameplay") != std::string::npos);
}
