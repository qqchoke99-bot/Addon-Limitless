#include <doctest/doctest.h>
#include "gun/RefitProtocol.h"

using namespace tacz::gun::refit;

namespace {
Request install() { return {Kind::Install, 7, 2, "tacz:ak47", 11}; }
Request installVirtual() { return installVirtualRequest(9, 2, "tacz:aug", 0, "tacz:scope_aug_default"); }
Request unloadScope() { return {Kind::Unload, 8, 0, "tacz:hk416d", 3}; }
}

TEST_CASE("refit request round trips both kinds") {
    for (auto const& request : {install(), installVirtual(), unloadScope()}) {
        auto bytes = encode(request);
        CHECK(bytes.size() <= MaxRequestBytes);
        auto decoded = decodeRequest(bytes);
        REQUIRE(decoded);
        CHECK(*decoded == request);
    }
}

TEST_CASE("refit request validation") {
    auto bad = install(); bad.sequence = 0; CHECK_FALSE(valid(bad));
    bad = install(); bad.gunSlot = 9; CHECK_FALSE(valid(bad));
    bad = install(); bad.gunSlot = -1; CHECK_FALSE(valid(bad));
    bad = install(); bad.gunId = "not a valid id"; CHECK_FALSE(valid(bad));
    bad = install(); bad.gunId.clear(); CHECK_FALSE(valid(bad));
    bad = install(); bad.arg = 36; CHECK_FALSE(valid(bad));
    bad = install(); bad.arg = -1; CHECK_FALSE(valid(bad));
    bad = install(); bad.arg = bad.gunSlot; CHECK_FALSE(valid(bad)); // the gun cannot be its own attachment
    bad = unloadScope(); bad.arg = 6; CHECK_FALSE(valid(bad));       // index 6 is NONE, not a refit slot
    bad = unloadScope(); bad.arg = -1; CHECK_FALSE(valid(bad));
    CHECK_THROWS_AS(encode(bad), std::invalid_argument);
    CHECK(valid(install()));
    CHECK(valid(unloadScope()));
}

TEST_CASE("refit request decode rejects malformed input") {
    auto good = encode(install());
    CHECK_FALSE(decodeRequest({}));
    for (size_t cut = 0; cut < good.size(); ++cut) CHECK_FALSE(decodeRequest(std::string_view(good).substr(0, cut)));
    CHECK_FALSE(decodeRequest(good + std::string(1, '\0'))); // trailing byte
    auto wrongRevision = good; wrongRevision[0] = char(Revision + 1); CHECK_FALSE(decodeRequest(wrongRevision));
    auto wrongKind = good; wrongKind[4] = char(6); CHECK_FALSE(decodeRequest(wrongKind));
    CHECK_FALSE(decodeRequest(std::string(MaxRequestBytes + 1, 'x')));
    auto longId = install(); longId.gunId = "tacz:" + std::string(MaxIdBytes, 'a');
    CHECK_FALSE(valid(longId));
}

TEST_CASE("refit result round trips and rejects malformed input") {
    for (auto status : {Status::Success, Status::Refused, Status::NoSpace, Status::Stale, Status::Error})
        for (auto kind : {Kind::Install, Kind::Unload}) {
            Result result{42, kind, status};
            auto bytes = encode(result);
            CHECK(bytes.size() == ResultBytes);
            auto decoded = decodeResult(bytes);
            REQUIRE(decoded);
            CHECK(*decoded == result);
        }
    auto good = encode(Result{1, Kind::Unload, Status::NoSpace});
    for (size_t cut = 0; cut < good.size(); ++cut) CHECK_FALSE(decodeResult(std::string_view(good).substr(0, cut)));
    CHECK_FALSE(decodeResult(good + std::string(1, '\0')));
    auto badStatus = good; badStatus[13] = char(5); CHECK_FALSE(decodeResult(badStatus));
    auto badKind = good; badKind[12] = char(9); CHECK_FALSE(decodeResult(badKind));
    CHECK_THROWS_AS(encode(Result{0, Kind::Install, Status::Success}), std::invalid_argument);
}

TEST_CASE("refit type index maps the six refit slots only") {
    CHECK(typeIndex("SCOPE") == 0);
    CHECK(typeIndex("EXTENDED_MAG") == 5);
    CHECK_FALSE(typeIndex("NONE"));
    CHECK_FALSE(typeIndex("scope"));
    CHECK(typeOf(0) == std::string_view("SCOPE"));
    CHECK(typeOf(5) == std::string_view("EXTENDED_MAG"));
    CHECK_FALSE(typeOf(6));
    CHECK_FALSE(typeOf(-1));
}

TEST_CASE("sequence guard executes each request once and only moves forward") {
    SequenceGuard guard;
    CHECK_FALSE(guard.accept(0));
    CHECK(guard.accept(5));
    CHECK_FALSE(guard.accept(5)); // replay
    CHECK_FALSE(guard.accept(4)); // reordered
    CHECK(guard.accept(6));
    guard.reset();
    CHECK(guard.accept(1));
}

TEST_CASE("pending request matches only its own sequence and kind") {
    Pending pending;
    CHECK_FALSE(pending.busy());
    CHECK_FALSE(pending.accept(Result{7, Kind::Install, Status::Success})); // nothing in flight
    CHECK(pending.expect(install()));
    CHECK(pending.busy());
    CHECK_FALSE(pending.expect(unloadScope())); // one at a time
    CHECK_FALSE(pending.accept(Result{9, Kind::Install, Status::Success})); // other sequence
    CHECK_FALSE(pending.accept(Result{7, Kind::Unload, Status::Success})); // other kind
    CHECK(pending.busy());
    auto done = pending.accept(Result{7, Kind::Install, Status::Refused});
    REQUIRE(done);
    CHECK(*done == install());
    CHECK_FALSE(pending.busy());
    CHECK_FALSE(pending.accept(Result{7, Kind::Install, Status::Refused})); // delivered once
    auto invalid = install(); invalid.sequence = 0;
    CHECK_FALSE(pending.expect(invalid));
    pending.expect(install());
    pending.reset();
    CHECK_FALSE(pending.busy());
}
