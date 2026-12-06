#include <doctest/doctest.h>
#include <cmath>
#include "gun/AttachmentEffects.h"
#include "lua/ModifierScript.h"

using namespace tacz;

namespace {
// Production installs the same pointer in TaczMod::load.
[[maybe_unused]] bool const installed = (gun::modifierScriptEval() = &lua::evalModifierScript, true);
double run(char const* script, double x, double r) { return lua::evalModifierScript(script, x, r); }
gun::StaticModifier scripted(char const* function, double addend = 0, double percent = 0, double multiplier = 1) {
    nlohmann::json raw{{"addend", addend}, {"percent", percent}, {"multiplier", multiplier}, {"function", function}};
    return gun::staticModifier(&raw);
}
}

TEST_CASE("modifier script reads x and r and writes y like AttachmentScriptManager") {
    CHECK(run("if (x > 20) then y = r + 5 else y = x * 3 end", 10, 7) == 30);
    CHECK(run("if (x > 20) then y = r + 5 else y = x * 3 end", 30, 7) == 12);
    CHECK(run("y = 1", 99, 0) == 1);
    CHECK(run("if (x > 2) then y = x + 2 else y = x end", 5, 0) == 7);
    CHECK(run("if (x > 2) then y = x + 2 else y = x end", 1, 0) == 1);
}

TEST_CASE("modifier script source is lower-cased before it is compiled") {
    CHECK(run("IF (X > 2) THEN Y = X + 2 ELSE Y = X END", 5, 0) == 7);
    CHECK(run("Y = R * 2", 0, 4) == 8);
}

TEST_CASE("modifier script keeps the value when it yields no number, fails or does not compile") {
    CHECK(run("", 5, 1) == 5);
    CHECK(run("return 0", 5, 1) == 5);          // y never assigned
    CHECK(run("y = 'text'", 5, 1) == 5);         // not a LuaNumber
    CHECK(run("y = nil", 5, 1) == 5);
    CHECK(run("this is not lua", 5, 1) == 5);    // compile error
    CHECK(run("y = missing.field", 5, 1) == 5);  // runtime error
    CHECK(run("error('boom')", 5, 1) == 5);
    CHECK(run("y = 3", 5, 1) == 3);              // a failing chunk does not poison the next one
}

TEST_CASE("modifier script state does not leak between evaluations") {
    CHECK(run("y = 9", 1, 1) == 9);
    CHECK(run("local unused = 1", 4, 1) == 4); // y was reset to nil
}

TEST_CASE("modifier script runaway loops are stopped and the value is kept") {
    CHECK(run("while true do end", 5, 1) == 5);
    CHECK(run("y = 2", 5, 1) == 2);
}

TEST_CASE("modifier script sandbox removes the unsafe globals") {
    for (char const* global : {"collectgarbage", "dofile", "loadfile", "load", "print", "getmetatable", "os", "io", "require", "package", "debug"}) {
        CAPTURE(global);
        auto script = std::string("if ") + global + " == nil then y = 1 else y = 2 end";
        CHECK(run(script.c_str(), 0, 0) == 1);
    }
    CHECK(run("y = math.floor(x) + #string.rep('a', 3)", 2.7, 0) == 5);
}

TEST_CASE("evaluateModifiers applies each function after the arithmetic part with the default value as r") {
    CHECK(gun::evaluateModifiers(10, {scripted("y = x + 1")}) == 11);
    // (10 + 2) * 1.5 * 2 = 36, then the function sees x = 36 and r = 10.
    CHECK(gun::evaluateModifiers(10, {scripted("y = x - r", 2, .5, 2)}) == 26);
    // Two modifiers: arithmetic is aggregated first, functions then run in list order.
    // (10 + 1 + 1) = 12, then x * 2 = 24, then + 100 = 124.
    CHECK(gun::evaluateModifiers(10, {scripted("y = x * 2", 1), scripted("y = x + 100", 1)}) == 124);
    CHECK(gun::evaluateModifiers(10, {scripted("y = r")}) == 10);
    CHECK(gun::evaluateModifiers(10, {}) == 10);
}

TEST_CASE("evaluateModifiers reproduces the scripts shipped in the user's packs") {
    auto const bayonet = "if (x > 20) then y = r + 5 else y = x * 3 end";
    CHECK(gun::evaluateModifiers(.2, {scripted(bayonet)}) == doctest::Approx(.6));
    CHECK(gun::evaluateModifiers(25, {scripted(bayonet)}) == 30);
    CHECK(gun::evaluateModifiers(1.5, {scripted("y = 1")}) == 1);
}

TEST_CASE("a non-finite script result falls back to the default value") {
    CHECK(gun::evaluateModifiers(10, {scripted("y = 1/0")}) == 10);
    CHECK(gun::evaluateModifiers(10, {scripted("y = 0/0")}) == 10);
}
