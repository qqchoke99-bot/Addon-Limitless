#include <doctest/doctest.h>
#include <ostream>

#include "model/SkinThreadReport.h"

using namespace tacz::model;

TEST_CASE("Skin threads: owner state never uses removed thread markers") {
    for (bool present : {false, true}) {
        SkinThreadMarkers m{present, 3, false};
        CHECK(skinThreadState(m) == (present ? "removed-by-0.4.72" : "owner-missing"));
    }
}

TEST_CASE("Skin threads: render observation does not restore removed owner evidence") {
    for (bool present : {false, true}) for (bool observed : {false, true}) {
        SkinThreadMarkers m{present, 3, observed};
        CHECK(skinThreadRenderState(m) == (present ? "removed-by-0.4.72" : "owner-missing"));
    }
}

TEST_CASE("Skin threads: owner identity requires both pointer and control block") {
    struct Case { bool present, control, pointer; std::string_view state; };
    for (auto const& c : {
        Case{false, true, true, "owner-comparison-unavailable"},
        Case{true, true, true, "same-owner-object-as-path1"},
        Case{true, true, false, "same-control-block-different-pointer"},
        Case{true, false, true, "same-pointer-different-control-block"},
        Case{true, false, false, "different-owner-object"}})
        CHECK(skinThreadOwnerRelation(c.present, c.control, c.pointer) == c.state);
}

TEST_CASE("Skin threads: report labels removed SDK fields explicitly") {
    SkinThreadMarkers m{true, 3, true};
    CHECK(formatSkinThreadMarkers(m) == "implPresent=1 useCount=3 initialized=removed-by-0.4.72 ownerThreadHash=removed-by-0.4.72 threadCheckIndex=removed-by-0.4.72 sameCommand=removed-by-0.4.72 state=removed-by-0.4.72 renderObserved=1 sameRender=removed-by-0.4.72 renderState=removed-by-0.4.72");
    CHECK(formatSkinThreadMarkers({}).find("state=owner-missing") != std::string::npos);
}
