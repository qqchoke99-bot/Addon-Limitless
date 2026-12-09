#include <doctest/doctest.h>
#include <array>
#include <ostream>
#include <string_view>
#include "model/SkinPixelRules.h"
#include "model/SkinEvaluationCache.h"

using namespace tacz::model;
namespace {
SkinPixelHeader rgba(uint32_t size = 64) { return {4, size, size, 1, 1, 2, uint64_t(size) * size * 4}; }
}

TEST_CASE("Skin pixels: classic RGBA8 sizes and known usage alpha values") {
    for (auto size : {64u, 128u}) for (uint8_t usage : {0, 1, 2}) for (uint8_t alpha : {0, 1, 2}) {
        auto h = rgba(size); h.usage = usage; h.alpha = alpha;
        CHECK(skinPixelRejection(h) == nullptr);
        h.depth = 0; CHECK(skinPixelRejection(h) == nullptr); // existing probe accepts 0/1
    }
}

TEST_CASE("Skin pixels: malformed headers are rejected before allocating or reading bytes") {
    struct Row { SkinPixelHeader h; char const* reason; };
    auto valid = rgba();
    auto bytes = valid; --bytes.bytes;
    auto format = valid; format.format = 3;
    auto size = valid; size.width = 65;
    auto limit = valid; limit.bytes = maxSkinPixelBytes + 1;
    auto depth = valid; depth.depth = 2;
    auto usage = valid; usage.usage = 3;
    auto alpha = valid; alpha.alpha = 255;
    auto legacy = valid; legacy.height = 32; legacy.bytes = 64 * 32 * 4;
    auto huge = valid; huge.width = huge.height = 0xffffffff; huge.bytes = 0;
    for (auto row : {Row{bytes, "pixels-byte-count-mismatch"}, Row{format, "pixels-format-not-rgba8"},
        Row{size, "pixels-size-unsupported"}, Row{limit, "pixels-byte-limit"},
        Row{depth, "pixels-scalars-invalid"}, Row{usage, "pixels-scalars-invalid"},
        Row{alpha, "pixels-scalars-invalid"}, Row{legacy, "legacy-skin-default-arms"},
        Row{huge, "pixels-size-unsupported"}})
        CHECK(std::string_view(skinPixelRejection(row.h)) == row.reason);
    CHECK_FALSE(addressRangeLooksValid(0, valid.bytes));
    CHECK_FALSE(addressRangeLooksValid(UINTPTR_MAX - 8, valid.bytes));
}

TEST_CASE("Skin pixels: FNV1a hashes bytes deterministically and changes with content") {
    std::array<uint8_t, 4> a{1, 2, 3, 4}, b = a;
    CHECK(skinPixelHash({}) == 14695981039346656037ull);
    CHECK(skinPixelHash(a) == skinPixelHash(b));
    ++b[3]; CHECK(skinPixelHash(a) != skinPixelHash(b));
}

TEST_CASE("Skin pixels: deduplicate upload and release exactly once on replacement or teardown") {
    SkinPixelUploadState state;
    SkinPixelUploadKey key{1, 2, 3, 4, 5, 6, 64, 64, true, false};
    REQUIRE(state.needsUpload(key)); state.publish(key);
    for (unsigned frame = 0; frame < 10000; ++frame) {
        if (state.needsUpload(key)) state.publish(key);
    }
    CHECK(state.uploads == 1); CHECK(state.releases == 0);
    auto changed = key; ++changed.hash;
    REQUIRE(state.needsUpload(changed)); CHECK(state.release()); state.publish(changed);
    CHECK(state.uploads == 2); CHECK(state.releases == 1);
    CHECK(state.release()); CHECK_FALSE(state.release());
    CHECK(state.uploads == state.releases);
}

TEST_CASE("Skin pixels: owner epoch dimensions fallback and width invalidate uploaded pixels") {
    SkinPixelUploadKey key{1, 2, 3, 4, 5, 6, 64, 64, true, false};
    SkinPixelUploadState state; state.publish(key);
    std::array changed{key,key,key,key,key,key,key,key,key,key};
    ++changed[0].world; ++changed[1].revision; ++changed[2].resource; ++changed[3].hash;
    ++changed[4].owner; ++changed[5].control; ++changed[6].width; ++changed[7].height;
    changed[8].slim = false; changed[9].fallback = true;
    for (auto const& current : changed) CHECK(state.needsUpload(current));
}

TEST_CASE("Skin pixels: owned successful snapshot has no TTL refresh but failures retain 500ms retry") {
    SkinEvaluationCache cache;
    SkinEvaluationKey key{1,2,3,4,5,6,7};
    cache.publish(key, 1000, true, true);
    CHECK(cache.work(key, 100000) == SkinEvaluationWork::RevalidateNative); // scalar dirty gate only
    ++key.revision; CHECK(cache.work(key, 100001) == SkinEvaluationWork::Refresh);
    cache.publish(key, 100001, false, true);
    CHECK(cache.work(key, 100500) == SkinEvaluationWork::CachedFallback);
    CHECK(cache.work(key, 100501) == SkinEvaluationWork::Refresh);
}
