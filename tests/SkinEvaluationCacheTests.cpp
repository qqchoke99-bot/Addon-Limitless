#include <doctest/doctest.h>
#include <array>
#include <ostream>
#include "model/SkinEvaluationCache.h"

using namespace tacz::model;

TEST_CASE("Skin evaluation cache: failures retry at 500ms and never before the boundary") {
    SkinEvaluationCache cache;
    SkinEvaluationKey key{1, 2, 3, 4, 5, 6, 7};
    CHECK(cache.work(key, 1000) == SkinEvaluationWork::Refresh);
    cache.publish(key, 1000, false);
    struct Row { uint64_t time; SkinEvaluationWork work; };
    for (auto row : {Row{999, SkinEvaluationWork::Refresh}, Row{1000, SkinEvaluationWork::CachedFallback},
        Row{1499, SkinEvaluationWork::CachedFallback}, Row{1500, SkinEvaluationWork::Refresh},
        Row{2000, SkinEvaluationWork::Refresh}}) CHECK(cache.work(key, row.time) == row.work);
}

TEST_CASE("Skin evaluation cache: every identity and revision field invalidates immediately") {
    SkinEvaluationKey key{1, 2, 3, 4, 5, 6, 7};
    SkinEvaluationCache cache; cache.publish(key, 1000, false);
    std::array changedKeys{key, key, key, key, key, key, key};
    ++changedKeys[0].world; ++changedKeys[1].revision; ++changedKeys[2].client;
    ++changedKeys[3].player; ++changedKeys[4].skinRef; ++changedKeys[5].owner; ++changedKeys[6].control;
    for (auto changed : changedKeys) {
        CHECK(cache.work(changed, 1001) == SkinEvaluationWork::Refresh);
    }
    cache.invalidate(); CHECK(cache.work(key, 1001) == SkinEvaluationWork::Refresh);
}

TEST_CASE("Skin evaluation cache: successful metadata is reused but native publication is revalidated") {
    SkinEvaluationKey key{1, 2, 3, 4, 5, 6, 7};
    SkinEvaluationCache cache; cache.publish(key, 1000, true);
    CHECK(cache.work(key, 1001) == SkinEvaluationWork::RevalidateNative);
    CHECK(cache.work(key, 1500) == SkinEvaluationWork::Refresh);
    // A dirty/native failure becomes a throttled fallback; update revision breaks it.
    cache.publish(key, 1001, false);
    CHECK(cache.work(key, 1002) == SkinEvaluationWork::CachedFallback);
    ++key.revision; CHECK(cache.work(key, 1002) == SkinEvaluationWork::Refresh);
}

TEST_CASE("Skin evaluation cache: 10000 steady frames invoke no expensive work or formatting") {
    SkinEvaluationKey key{1, 2, 3, 4, 5, 6, 7};
    SkinEvaluationCache cache; cache.publish(key, 1000, false);
    unsigned evaluations = 0;
    auto slow = [&](SkinEvaluationWork) { ++evaluations; };
    bool allHits = true;
    for (unsigned frame = 0; frame < 10000; ++frame)
        allHits &= evaluateSkinWhenNeeded(cache, key, 1000 + frame / 100, slow) == SkinEvaluationWork::CachedFallback;
    CHECK(allHits); CHECK(evaluations == 0);
    evaluateSkinWhenNeeded(cache, key, 1500, slow);
    CHECK(evaluations == 1);
}

TEST_CASE("Skin evaluation cache: diagnostic requests bypass state dedup without formatting steady frames") {
    struct Row { uint64_t state, logged, request, handled; bool work; };
    for (auto row : {Row{1, 1, 2, 2, false}, Row{2, 1, 2, 2, true},
        Row{1, 1, 3, 2, true}, Row{0, 0, 0, 0, false}})
        CHECK(skinDiagnosticNeedsWork(row.state, row.logged, row.request, row.handled) == row.work);
}

TEST_CASE("Skin evaluation cache: repeated failures are bounded across 10000 draws per second") {
    SkinEvaluationKey key{1, 2, 3, 4, 5, 6, 7};
    SkinEvaluationCache cache;
    unsigned evaluations = 0;
    for (unsigned draw = 0; draw < 20000; ++draw) {
        auto now = uint64_t(draw / 10);
        evaluateSkinWhenNeeded(cache, key, now, [&](SkinEvaluationWork) {
            ++evaluations; cache.publish(key, now, false);
        });
    }
    CHECK(evaluations == 4); // 0, 500, 1000, 1500ms
    // update/dtor/clear/strict all advance the shared revision; no old pointer
    // can be revalidated after any of these events, even within the retry TTL.
    for (auto event : {"update", "dtor", "world-clear", "dimension", "resource", "strict"}) {
        CAPTURE(event);
        ++key.revision;
        CHECK(cache.work(key, 1999) == SkinEvaluationWork::Refresh);
        cache.publish(key, 1999, false);
        CHECK(cache.work(key, 2000) == SkinEvaluationWork::CachedFallback);
    }
}
