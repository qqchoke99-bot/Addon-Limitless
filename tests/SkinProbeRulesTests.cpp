#include <doctest/doctest.h>
#include <array>
#include <limits>
#include <ostream>

#include "model/SkinProbeRules.h"

using namespace tacz::model;

TEST_CASE("Skin probe: strings validate length capacity and SSO before data") {
    struct Case { uint64_t size, capacity; bool valid; };
    for (auto const& c : {Case{0,15,true}, {15,15,true}, {16,16,true}, {0,32,true},
        {2048,2048,true}, {2049,4096,false}, {16,15,false}, {0,0,false},
        {1,14,false}, {1,1048576,true}, {1,1048577,false},
        {std::numeric_limits<uint64_t>::max(),15,false}}) {
        CAPTURE(c.size);
        CAPTURE(c.capacity);
        CHECK(stringLooksValid(c.size,c.capacity) == c.valid);
    }
}

TEST_CASE("Skin probe: RGBA image dimensions and byte counts are bounded") {
    struct Case { uint64_t width, height, bytes; bool valid; };
    for (auto const& c : {Case{0,0,0,true}, {64,64,16384,true}, {128,128,65536,true},
        {256,256,262144,true}, {4096,4096,67108864,true}, {4097,64,0,false},
        {64,4097,0,false}, {64,64,0,true}, {0,64,0,false}, {64,0,0,false},
        {64,64,16383,false}, {0,0,4,false}, {std::numeric_limits<uint64_t>::max(),1,0,false}}) {
        CAPTURE(c.width);
        CAPTURE(c.height);
        CAPTURE(c.bytes);
        CHECK(imageLooksValid(c.width,c.height,c.bytes) == c.valid);
    }
}

TEST_CASE("Skin probe: image scalar enum and depth limits") {
    struct Case { uint32_t format, depth, usage, alpha; bool valid; };
    for (auto const& c : {Case{0,0,0,0,true}, {5,1,2,2,true}, {6,1,2,2,false},
        {4,2,1,1,false}, {4,1,3,1,false}, {4,1,1,3,false}})
        CHECK(imageScalarsLookValid(c.format,c.depth,c.usage,c.alpha) == c.valid);
}

TEST_CASE("Skin probe: address ranges reject null nonempty and wrapping") {
    auto const max = std::numeric_limits<uintptr_t>::max();
    struct Case { uintptr_t address; size_t bytes; bool valid; };
    for (auto const& c : {Case{0,0,true}, {0,1,false}, {1,1,true},
        {max,0,true}, {max,1,false}, {max-16,16,true}, {max-16,17,false}})
        CHECK(addressRangeLooksValid(c.address,c.bytes) == c.valid);
}

TEST_CASE("Skin probe: only committed readable unguarded memory regions pass") {
    for (uint32_t mode : {0x02u,0x04u,0x08u,0x20u,0x40u,0x80u}) {
        CHECK(regionLooksReadable(0x1000,mode));
        CHECK(regionLooksReadable(0x1000,mode | 0x200)); // NOCACHE is not GUARD.
        CHECK_FALSE(regionLooksReadable(0x1000,mode | 0x100));
        CHECK_FALSE(regionLooksReadable(0x2000,mode));
        CHECK_FALSE(regionLooksReadable(0x10000,mode));
    }
    for (uint32_t mode : {0u,1u,0x10u,0x12u}) CHECK_FALSE(regionLooksReadable(0x1000,mode));
}

TEST_CASE("Skin probe: vector triples validate ordering stride and count without subtraction UB") {
    struct Case { uintptr_t begin, end, capacity; size_t stride; bool valid; };
    for (auto const& c : {Case{0,0,0,8,true}, {100,100,100,8,true}, {100,116,124,8,true},
        {100,99,124,8,false}, {100,124,116,8,false}, {0,8,8,8,false},
        {100,101,108,8,false}, {100,108,109,8,false}, {100,100,100,0,false},
        {100,8292,8292,8,true}, {100,8300,8300,8,false}, {100,100,8300,8,false}})
        CHECK(vectorRangeLooksValid(c.begin,c.end,c.capacity,c.stride) == c.valid);
    CHECK(vectorLooksValid(0));
    CHECK(vectorLooksValid(1024));
    CHECK_FALSE(vectorLooksValid(1025));
}

TEST_CASE("Skin probe: arm bool and Json raw tags reject invalid representations") {
    for (unsigned raw = 0; raw <= 255; ++raw) {
        CHECK(armSizeLooksValid(raw) == (raw <= 2));
        CHECK(boolLooksValid(raw) == (raw <= 1));
        CHECK(jsonTypeLooksValid(raw) == (raw <= 7));
    }
}

TEST_CASE("Skin probe: first failure follows native storage offsets rather than display order") {
    using S = SkinProbeStatus;
    struct Case { S full, id, geometry, patch; std::string_view first; };
    for (auto const& c : {Case{S::Ok,S::Ok,S::Ok,S::Ok,"none"},
        {S::Invalid,S::Invalid,S::Ok,S::Ok,"mId"},
        {S::Unreadable,S::Ok,S::Ok,S::Ok,"mFullId"},
        {S::Ok,S::Ok,S::Invalid,S::Unreadable,"mResourcePatch"},
        {S::Ok,S::Ok,S::Invalid,S::Ok,"mDefaultGeometryName"}}) {
        std::array<SkinProbeFieldResult,4> fields{{{"mFullId",32,c.full}, {"mId",0,c.id},
            {"mDefaultGeometryName",96,c.geometry}, {"mResourcePatch",64,c.patch}}};
        CHECK(firstInvalidSkinProbeField(fields) == c.first);
        CHECK(skinProbeSummary(fields) == "firstInvalidField=" + std::string(c.first));
    }
    CHECK(firstInvalidSkinProbeField({}) == "none");
}

TEST_CASE("Skin probe: field status names retain invalid versus unreadable") {
    CHECK(skinProbeStatusName(SkinProbeStatus::Ok) == "ok");
    CHECK(skinProbeStatusName(SkinProbeStatus::Invalid) == "invalid");
    CHECK(skinProbeStatusName(SkinProbeStatus::Unreadable) == "unreadable");
}
