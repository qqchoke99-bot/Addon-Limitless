#include <doctest/doctest.h>
#include <limits>
#include "gun/UnloadProtocol.h"
#include "gun/UnloadActions.h"
#include "gun/DrawRules.h"

using namespace tacz;
namespace u = gun::unload;
namespace {
u::Request request(uint64_t n = 1) { return {42, n, 3, "tacz:ak47"}; }
u::Result success(uint64_t n = 1) { return {42, n, u::Status::Success, "tacz:ak47", "tacz:ak47_display", 1}; }
gun::sync::Snapshot idle() {
    gun::sync::Snapshot s;
    for (auto k : {gun::sync::Key::ShootCoolDown, gun::sync::Key::DrawCoolDown, gun::sync::Key::MeleeCoolDown}) s.set({k, int64_t{0}});
    return s;
}
}

TEST_CASE("Unload request and result codecs roundtrip bounded canonical IDs and unsigned scope sequence") {
    for (auto number : {uint64_t{1}, uint64_t{42}, std::numeric_limits<uint64_t>::max()}) {
        auto r = request(number); r.scope = number;
        CHECK(u::decodeRequest(u::encode(r)) == r);
        auto s = success(number); s.scope = number;
        CHECK(u::decodeResult(u::encode(s)) == s);
    }
    auto r = request(); r.gunId = "a:" + std::string(u::MaxIdBytes - 2, 'x');
    CHECK(u::encode(r).size() == u::MaxRequestBytes); CHECK(u::decodeRequest(u::encode(r)) == r);
    auto s = success(); s.gunId = s.displayId = r.gunId;
    CHECK(u::encode(s).size() == u::MaxResultBytes); CHECK(u::decodeResult(u::encode(s)) == s);
    for (auto status : {u::Status::Cannot, u::Status::Unsupported, u::Status::NoAmmo, u::Status::Error}) {
        s = success(); s.status = status; s.displayId.clear(); CHECK(u::decodeResult(u::encode(s)) == s);
    }
}

TEST_CASE("Unload codecs reject every truncation and trailing bytes atomically") {
    auto r = u::encode(request()), s = u::encode(success());
    for (size_t i = 0; i < r.size(); ++i) CHECK_FALSE(u::decodeRequest(r.substr(0, i)));
    for (size_t i = 0; i < s.size(); ++i) CHECK_FALSE(u::decodeResult(s.substr(0, i)));
    CHECK_FALSE(u::decodeRequest(r + "x")); CHECK_FALSE(u::decodeResult(s + "x"));
    CHECK_FALSE(u::decodeRequest(std::string(u::MaxRequestBytes + 1, '\0')));
    CHECK_FALSE(u::decodeResult(std::string(u::MaxResultBytes + 1, '\0')));
}

TEST_CASE("Unload codecs reject zero scope sequence bad slot revision status and oversized lengths") {
    auto r = u::encode(request()), s = u::encode(success());
    for (int offset : {4, 12}) {
        auto bad = r; for (int i = 0; i < 8; ++i) bad[offset + i] = 0; CHECK_FALSE(u::decodeRequest(bad));
        bad = s; for (int i = 0; i < 8; ++i) bad[offset + i] = 0; CHECK_FALSE(u::decodeResult(bad));
    }
    for (int slot : {9, 255}) { auto bad = r; bad[20] = static_cast<char>(slot); CHECK_FALSE(u::decodeRequest(bad)); }
    auto bad = r; bad[0] = 1; CHECK_FALSE(u::decodeRequest(bad));
    bad = s; bad[0] = 0; CHECK_FALSE(u::decodeResult(bad));
    bad = s; bad[20] = 5; CHECK_FALSE(u::decodeResult(bad));
    for (auto bytes : {r, s}) {
        bytes[21] = '\xff'; bytes[22] = '\xff';
        CHECK_FALSE(u::decodeRequest(bytes)); CHECK_FALSE(u::decodeResult(bytes));
    }
}

TEST_CASE("Unload encoder and decoder reject malformed IDs including embedded NUL and noncanonical names") {
    for (auto id : {std::string{}, std::string("ak47"), std::string("tacz:AK47"), std::string("tacz:a\0b", 8),
        std::string(257, 'x'), std::string("tacz:"), std::string(":gun"), std::string("tacz:a:b")}) {
        auto r = request(); r.gunId = id; CHECK_THROWS_AS(u::encode(r), std::invalid_argument);
        auto s = success(); s.displayId = id; CHECK_THROWS_AS(u::encode(s), std::invalid_argument);
    }
    auto bytes = u::encode(request()); bytes[23] = 'T'; CHECK_FALSE(u::decodeRequest(bytes));
}

TEST_CASE("Unload ledger executes once and replays the identical cached result even after newer requests") {
    u::Ledger ledger; ledger.bind(42, 3, "tacz:ak47"); int calls = 0;
    for (auto n : {1, 2, 3, 1, 3, 2}) {
        auto result = ledger.handle(request(n), [&] { ++calls; return success(n); });
        REQUIRE(result); CHECK(*result == success(n));
    }
    CHECK(calls == 3); CHECK(ledger.size() == 3);
}

TEST_CASE("Unload ledger drops out-of-order unexecuted requests and all mismatched identity fields") {
    u::Ledger ledger; ledger.bind(42, 3, "tacz:ak47"); int calls = 0;
    REQUIRE(ledger.handle(request(5), [&] { ++calls; return success(5); }));
    CHECK_FALSE(ledger.handle(request(4), [&] { ++calls; return success(4); }));
    for (int field = 0; field < 4; ++field) {
        auto r = request(6);
        if (field == 0) r.scope = 43;
        if (field == 1) r.slot = 4;
        if (field == 2) r.gunId = "tacz:m870";
        if (field == 3) r.sequence = 0;
        CHECK_FALSE(ledger.handle(r, [&] { ++calls; return success(6); }));
    }
    CHECK(calls == 1);
}

TEST_CASE("Unload ledger caches error before a throwing callback so native partial success cannot replay") {
    u::Ledger ledger; ledger.bind(42, 3, "tacz:ak47"); int sideEffects = 0;
    auto run = [&]() -> u::Result { ++sideEffects; throw std::runtime_error("after return"); };
    auto first = ledger.handle(request(), run); REQUIRE(first); CHECK(first->status == u::Status::Error);
    CHECK(ledger.handle(request(), run) == first); CHECK(sideEffects == 1);
}

TEST_CASE("Unload ledger bounded cache never evicts a replayable execution") {
    u::Ledger ledger; ledger.bind(42, 3, "tacz:ak47"); size_t calls = 0;
    for (size_t i = 1; i <= u::Ledger::MaxRequests; ++i)
        REQUIRE(ledger.handle(request(i), [&] { ++calls; return success(i); }));
    CHECK_FALSE(ledger.handle(request(u::Ledger::MaxRequests + 1), [&] { ++calls; return success(); }));
    CHECK(ledger.handle(request(), [&] { ++calls; return success(); }) == success());
    CHECK(calls == u::Ledger::MaxRequests); CHECK(ledger.size() == u::Ledger::MaxRequests);
}

TEST_CASE("Unload ledger callback lifecycle invalidation never touches destroyed cache or returns old result") {
    for (bool throws : {false, true}) {
        u::Ledger ledger; ledger.bind(42, 3, "tacz:ak47");
        CHECK_FALSE(ledger.handle(request(), [&]() -> u::Result {
            ledger.invalidate();
            if (throws) throw std::runtime_error("life changed");
            return success();
        }));
        CHECK(ledger.size() == 0);
    }
}

TEST_CASE("Unload ledger invalidation cancels old scope on replacement death dimension or world end") {
    for (auto boundary : {"replacement", "death", "dimension", "leave"}) {
        CAPTURE(boundary);
        u::Ledger ledger; ledger.bind(42, 3, "tacz:ak47");
        REQUIRE(ledger.handle(request(), [] { return success(); }));
        ledger.invalidate(); int calls = 0;
        CHECK_FALSE(ledger.handle(request(), [&] { ++calls; return success(); }));
        ledger.bind(43, 3, "tacz:ak47");
        CHECK_FALSE(ledger.handle(request(), [&] { ++calls; return success(); })); CHECK(calls == 0);
    }
    // Demonstrate why current observeSelection is insufficient, NOT a fix:
    gun::HandSelection old{pack::ResourceId{"tacz", "ak47"}, 3}, replacement = old;
    CHECK(old == replacement); // distinct physical stacks have the same visible selection
}

TEST_CASE("Unload result cursor drops stale world scope sequence ID and duplicate notifications") {
    u::ResultCursor cursor; cursor.expect(7, request());
    CHECK_FALSE(cursor.accept(6, success()));
    for (int field = 0; field < 3; ++field) {
        auto result = success();
        if (field == 0) result.scope = 43;
        if (field == 1) result.sequence = 2;
        if (field == 2) result.gunId = "tacz:m870";
        CHECK_FALSE(cursor.accept(7, result));
    }
    CHECK(cursor.accept(7, success())); CHECK_FALSE(cursor.accept(7, success()));
    cursor.expect(8, request()); CHECK_FALSE(cursor.accept(7, success()));
    cursor.reset(); CHECK_FALSE(cursor.accept(8, success()));
}

TEST_CASE("Unload local gate mirrors every LocalPlayerUnload local rejection independently") {
    u::LocalGate base; base.gameplay = base.focused = base.alive = base.heldGun = base.index = true;
    REQUIRE(u::localIdle(base, idle()));
    for (auto field : {&u::LocalGate::gameplay, &u::LocalGate::focused, &u::LocalGate::alive, &u::LocalGate::heldGun, &u::LocalGate::index, &u::LocalGate::shootRecorded}) {
        auto g = base; g.*field = false; CHECK_FALSE(u::localIdle(g, idle()));
    }
    for (auto field : {&u::LocalGate::spectator, &u::LocalGate::stateLock, &u::LocalGate::charging, &u::LocalGate::bolting,
        &u::LocalGate::reloadStarting, &u::LocalGate::pendingBurst, &u::LocalGate::aiming, &u::LocalGate::sprinting}) {
        auto g = base; g.*field = true; CHECK_FALSE(u::localIdle(g, idle()));
    }
    auto g = base; g.aimingProgress = .001f; CHECK_FALSE(u::localIdle(g, idle()));
    g = base; g.shootCooldown = 1; CHECK_FALSE(u::localIdle(g, idle()));
}

TEST_CASE("Unload sync gate requires exact zero cooldown and no active reload bolt or sprint recovery") {
    REQUIRE_FALSE(u::syncBusy(idle()));
    CHECK(u::syncBusy(gun::sync::Snapshot{})); // unknown -1 is NOT idle
    for (auto key : {gun::sync::Key::ShootCoolDown, gun::sync::Key::DrawCoolDown, gun::sync::Key::MeleeCoolDown})
        for (int64_t value : {-1, 1}) { auto s = idle(); s.set({key, value}); CHECK(u::syncBusy(s)); }
    auto s = idle(); s.set({gun::sync::Key::IsBolting, true}); CHECK(u::syncBusy(s));
    s = idle(); s.set({gun::sync::Key::SprintTime, .01f}); CHECK(u::syncBusy(s));
    for (int ordinal = 1; ordinal <= 4; ++ordinal) {
        s = idle(); s.set({gun::sync::Key::ReloadState, gun::ReloadState{*gun::reloadStateFromOrdinal(ordinal), 0}}); CHECK(u::syncBusy(s));
    }
}

TEST_CASE("Unload server gate mirrors Java and explicitly includes extra Bedrock charge pending protections") {
    u::ServerGate base; base.alive = base.mainHand = base.sameHold = base.index = true;
    base.shootCooldown = base.drawCooldown = base.meleeCooldown = 0; REQUIRE(u::serverIdle(base));
    for (auto field : {&u::ServerGate::alive, &u::ServerGate::mainHand, &u::ServerGate::sameHold, &u::ServerGate::index}) {
        auto g = base; g.*field = false; CHECK_FALSE(u::serverIdle(g));
    }
    for (auto field : {&u::ServerGate::spectator, &u::ServerGate::reloading, &u::ServerGate::bolting, &u::ServerGate::meleePreparing,
        &u::ServerGate::aiming, &u::ServerGate::sprinting, &u::ServerGate::charging, &u::ServerGate::readyGrant, &u::ServerGate::pendingCycle}) {
        auto g = base; g.*field = true; CHECK_FALSE(u::serverIdle(g));
    }
    for (auto field : {&u::ServerGate::shootCooldown, &u::ServerGate::drawCooldown, &u::ServerGate::meleeCooldown})
        for (int64_t value : {-1, 1}) { auto g = base; g.*field = value; CHECK_FALSE(u::serverIdle(g)); }
    for (auto field : {&u::ServerGate::aimingProgress, &u::ServerGate::sprintTime}) {
        auto g = base; g.*field = .001f; CHECK_FALSE(u::serverIdle(g));
        g.*field = std::numeric_limits<float>::quiet_NaN(); CHECK_FALSE(u::serverIdle(g));
    }
}
