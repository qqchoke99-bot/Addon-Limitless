#include <doctest/doctest.h>
#include "gun/InputSwallow.h"
#include <fstream>
#include <filesystem>
#include <iterator>
#include <string>

using namespace tacz;

namespace {
struct Button {
    bool latch = false;
    bool event(bool down, bool swallowPress) {
        auto d = gun::swallowDecision(down, swallowPress, latch);
        latch = d.pressSwallowed;
        return d.cancel;
    }
};
std::string source(char const* relative) {
    auto path = std::filesystem::path(TACZ_PROJECT_DIR) / relative;
    std::ifstream in(path, std::ios::binary);
    REQUIRE(in);
    return {std::istreambuf_iterator<char>(in), {}};
}
}

TEST_CASE("Empty-hand press then switching to a gun must let the release reach vanilla") {
    Button b;
    CHECK_FALSE(b.event(true, false));  // empty hand: vanilla gets the press
    CHECK_FALSE(b.event(false, true));  // gun held now: release must still pass through
    CHECK_FALSE(b.latch);
}

TEST_CASE("Gun-held press and release are both swallowed") {
    Button b;
    CHECK(b.event(true, true));
    CHECK(b.event(false, true));
    CHECK_FALSE(b.latch);
}

TEST_CASE("Press with a gun then switching to empty hand still swallows the release") {
    Button b;
    CHECK(b.event(true, true));
    CHECK(b.event(false, false));
    CHECK_FALSE(b.latch);
}

TEST_CASE("Release without a preceding press passes through") {
    Button b;
    CHECK_FALSE(b.event(false, true));
    CHECK_FALSE(b.event(false, false));
}

TEST_CASE("Fast repress keeps each press and release paired") {
    Button b;
    CHECK(b.event(true, true));
    CHECK(b.event(false, true));
    CHECK(b.event(true, true));
    CHECK(b.event(false, true));
    CHECK_FALSE(b.event(true, false));
    CHECK_FALSE(b.event(false, true));
}

TEST_CASE("Repeated down events follow the latest press decision") {
    Button b;
    CHECK(b.event(true, true));
    CHECK_FALSE(b.event(true, false));  // second down passes: only this press is vanilla-held
    CHECK_FALSE(b.event(false, true));
    Button c;
    CHECK_FALSE(c.event(true, false));
    CHECK(c.event(true, true));
    CHECK(c.event(false, false));
}

TEST_CASE("Open UI press is not swallowed and its release passes") {
    Button b;
    CHECK_FALSE(b.event(true, false));  // gameplay=false folds into swallowPress=false
    CHECK_FALSE(b.event(false, false));
}

TEST_CASE("Mouse handlers route both buttons through swallowDecision and keep ADS and trigger bookkeeping") {
    auto aim = source("src-client/client/gameplay/ClientAim.cpp");
    auto mouse = aim.find("bool mouse(bool down, bool gameplay, bool gunHeld)");
    REQUIRE(mouse != std::string::npos);
    auto body = aim.substr(mouse, 520);
    CHECK(body.find("gun::swallowDecision(") != std::string::npos);
    CHECK(body.find("++togglePresses") != std::string::npos);
    CHECK(body.find("rightDown.exchange(down && gameplay)") != std::string::npos);

    auto shooter = source("src-client/client/gameplay/ClientShooter.cpp");
    auto left = shooter.find("ActionLeft) return;");
    REQUIRE(left != std::string::npos);
    auto lbody = shooter.substr(left, 900);
    CHECK(lbody.find("triggerDown = false; triggerReleased = true;") != std::string::npos);
    CHECK(lbody.find("gun::swallowDecision(") != std::string::npos);
    CHECK(lbody.find("if (swallowPress) triggerDown = true;") != std::string::npos);
    CHECK(lbody.find("if (down) triggerDown = true;") == std::string::npos);
}
