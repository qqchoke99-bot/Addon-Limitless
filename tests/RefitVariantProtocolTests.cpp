#include <doctest/doctest.h>
#include "gun/RefitProtocol.h"

using namespace tacz::gun::refit;

namespace {
Request variant(std::string id = "tacz:deltapoint_rifle") { return setVariantRequest(3, 1, "tacz:ak47", 0, std::move(id)); }
Request adapter(std::string id = "tacz:riser_rail_mid") { return setAdapterRequest(4, 0, "tacz:ak47", 0, std::move(id)); }
Request laserGun() { return setLaserColorRequest(5, 2, "tacz:ak47", LaserGunTarget, int32_t(0xFFFF8000u)); }
Request laserSlot() { return setLaserColorRequest(6, 2, "tacz:ak47", 4, int32_t(0xFF00FF00u)); }
Request installVirtual(std::string id = "tacz:scope_aug_default") { return installVirtualRequest(7, 2, "tacz:aug", 0, std::move(id)); }
}

TEST_CASE("revision 3 requests round trip every kind") {
    CHECK(Revision == 3);
    for (auto const& request : {variant(), variant(""), adapter(), adapter(""), laserGun(), laserSlot(), installVirtual()}) {
        auto bytes = encode(request);
        CHECK(bytes.size() <= MaxRequestBytes);
        auto decoded = decodeRequest(bytes);
        REQUIRE(decoded);
        CHECK(*decoded == request);
    }
}

TEST_CASE("revision 2 request validation per kind") {
    auto bad = variant(); bad.arg = 6; CHECK_FALSE(valid(bad));
    bad = variant(); bad.id = "Not Valid"; CHECK_FALSE(valid(bad));
    bad = variant(); bad.value = 1; CHECK_FALSE(valid(bad));
    bad = adapter(); bad.arg = -1; CHECK_FALSE(valid(bad));
    bad = adapter(); bad.id = std::string(MaxIdBytes + 1, 'a'); CHECK_FALSE(valid(bad));
    bad = laserGun(); bad.arg = 7; CHECK_FALSE(valid(bad));
    bad = laserGun(); bad.arg = -1; CHECK_FALSE(valid(bad));
    bad = laserGun(); bad.id = "tacz:x"; CHECK_FALSE(valid(bad));
    CHECK(valid(laserGun()));
    CHECK(valid(laserSlot()));
    auto install = Request{Kind::Install, 1, 0, "tacz:ak47", 5};
    install.id = "tacz:x"; CHECK_FALSE(valid(install));
    install = Request{Kind::Install, 1, 0, "tacz:ak47", 5}; install.value = 3; CHECK_FALSE(valid(install));
    bad = Request{Kind::Unknown, 1, 0, "tacz:ak47", 0}; CHECK_FALSE(valid(bad));
    CHECK_THROWS_AS(encode(bad), std::invalid_argument);
}

TEST_CASE("an unknown kind or a malformed body is rejected with a readable header, never as a request") {
    auto good = encode(variant());
    auto unknown = good; unknown[4] = char(9);
    auto decoded = decode(unknown);
    CHECK_FALSE(decoded.request);
    REQUIRE(decoded.rejected);
    CHECK(decoded.rejected->sequence == 3);
    CHECK(decoded.rejected->kind == Kind::Unknown);
    auto truncated = good.substr(0, good.size() - 3);
    decoded = decode(truncated);
    CHECK_FALSE(decoded.request);
    REQUIRE(decoded.rejected);
    CHECK(decoded.rejected->kind == Kind::SetVariant);
    auto invalidArg = encode(variant()); invalidArg[HeaderBytes + 1 + 2 + 9] = char(77); // slot type index 77
    decoded = decode(invalidArg);
    CHECK_FALSE(decoded.request);
    REQUIRE(decoded.rejected);
    CHECK(decoded.rejected->kind == Kind::SetVariant);
    // No readable header: nothing to answer.
    CHECK_FALSE(decode(good.substr(0, HeaderBytes - 1)).rejected);
    auto wrongRevision = good; wrongRevision[0] = char(Revision - 1);
    decoded = decode(wrongRevision);
    CHECK_FALSE(decoded.request); CHECK_FALSE(decoded.rejected);
    auto zeroSequence = good; for (size_t i = 5; i < 13; ++i) zeroSequence[i] = 0;
    decoded = decode(zeroSequence);
    CHECK_FALSE(decoded.request); CHECK_FALSE(decoded.rejected);
    CHECK_FALSE(decode(std::string(MaxRequestBytes + 1, 'x')).rejected);
    // An old revision-1 payload is not mistaken for a revision-2 request.
    std::string old = good; old[0] = char(1);
    CHECK_FALSE(decode(old).rejected);
}

TEST_CASE("revision 3 results carry the new kinds and Unknown errors") {
    for (auto kind : {Kind::Install, Kind::Unload, Kind::SetVariant, Kind::SetAdapter, Kind::SetLaserColor, Kind::InstallVirtual})
        for (auto status : {Status::Success, Status::Refused, Status::NoSpace, Status::Stale, Status::Error}) {
            Result result{9, kind, status};
            auto decoded = decodeResult(encode(result));
            REQUIRE(decoded);
            CHECK(*decoded == result);
        }
    Result unknown{9, Kind::Unknown, Status::Error};
    auto decoded = decodeResult(encode(unknown));
    REQUIRE(decoded);
    CHECK(*decoded == unknown);
    CHECK_FALSE(valid(Result{9, Kind::Unknown, Status::Success}));
    CHECK_THROWS_AS(encode(Result{9, Kind::Unknown, Status::Success}), std::invalid_argument);
}

TEST_CASE("pending accepts an Unknown-kind error for its own sequence only") {
    Pending pending;
    REQUIRE(pending.expect(adapter()));
    CHECK_FALSE(pending.accept(Result{4, Kind::SetVariant, Status::Success}));
    CHECK_FALSE(pending.accept(Result{99, Kind::Unknown, Status::Error}));
    CHECK(pending.busy());
    auto done = pending.accept(Result{4, Kind::Unknown, Status::Error});
    REQUIRE(done);
    CHECK(done->kind == Kind::SetAdapter);
    CHECK_FALSE(pending.busy());
    REQUIRE(pending.expect(variant()));
    CHECK(pending.accept(Result{3, Kind::SetVariant, Status::Success}));
}

TEST_CASE("request builders map slot constants and the gun colour target") {
    auto request = setLaserColorRequest(1, 0, "tacz:ak47", LaserGunTarget, 5);
    CHECK(valid(request));
    CHECK(*typeOf(2) == std::string_view("STOCK"));
    CHECK(typeIndex("LASER") == 4);
}
