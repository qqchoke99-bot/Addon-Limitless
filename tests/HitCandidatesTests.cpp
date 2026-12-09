#include <doctest/doctest.h>
#include "gun/HitCandidates.h"
#include "gun/BulletHit.h"
#include "gun/HitInput.h"

using namespace tacz;

TEST_CASE("Hit candidates merge chunk actors and players once by pointer in source order") {
    struct Actor { int id; } mob{1}, player{2}, simulatedPlayer{3};
    std::vector<Actor*> candidates;
    for (auto* actor : {&mob, &player, &mob, static_cast<Actor*>(nullptr)})
        gun::appendHitCandidate(candidates, actor);
    REQUIRE(candidates.size() == 2);
    CHECK(candidates[0] == &mob); CHECK(candidates[1] == &player);
    CHECK_FALSE(gun::appendHitCandidate(candidates, &player));
    CHECK(gun::appendHitCandidate(candidates, &simulatedPlayer));
    CHECK_FALSE(gun::appendHitCandidate(candidates, &simulatedPlayer));
    REQUIRE(candidates.size() == 3);
    CHECK(candidates[2] == &simulatedPlayer);
    // No cross-tick pointer cache: a new scan can include the same actors again.
    candidates.clear(); CHECK(gun::appendHitCandidate(candidates, &player));
    CHECK_FALSE(gun::appendHitCandidate(candidates, static_cast<Actor*>(nullptr)));
}

TEST_CASE("Hit candidates include players even when the chunk source is empty") {
    struct Actor {} player, simulatedPlayer;
    std::vector<Actor*> candidates;
    CHECK(gun::appendHitCandidate(candidates, &player));
    CHECK(gun::appendHitCandidate(candidates, &simulatedPlayer));
    CHECK_FALSE(gun::appendHitCandidate(candidates, &player));
    CHECK(candidates.size() == 2);
    // A fresh empty source does not invent a candidate.
    candidates.clear(); CHECK(candidates.empty());
}

TEST_CASE("Merged player candidate uses prior displacement and clips the reported segment before the block") {
    struct Actor { int64_t id; } player{42};
    std::vector<Actor*> candidates;
    REQUIRE(gun::appendHitCandidate(candidates, &player));
    CHECK_FALSE(gun::appendHitCandidate(candidates, &player));
    gun::DisplacementHistory history;
    glm::dvec3 feet{26.708, 100, 46.70};
    history.sample({{player.id, {feet, 0}}});
    gun::HitboxTarget target{{{26.408, 100, 46.40}, {27.008, 101.8, 47.0}},
        history.velocity(candidates.front()->id, feet, 0), true, false, false};
    CHECK(target.velocity == glm::dvec3{0});
    glm::dvec3 from{28.70, 101.62, 44.57}, end{26.41, 101.35, 47.0};
    auto hit = gun::clip(gun::fixedHitbox(target), from, end);
    REQUIRE(hit);
    CHECK(glm::length(*hit - from) < glm::length(end - from));
    CHECK(gun::isHeadshot(hit->y, 101.62));
    // Prior PRE sample remains readable during the hit pass. Movement is not
    // silently zeroed just because this actor came from the player source.
    target.velocity = history.velocity(player.id, feet + glm::dvec3{0.1, 0, 0}, 0);
    CHECK(target.velocity.x == doctest::Approx(0.1));
    auto moving = gun::fixedHitbox(target);
    CHECK(moving.min.x == doctest::Approx(target.box.min.x - 0.2));
    CHECK(moving.max.x == doctest::Approx(target.box.max.x - 0.1));
    CHECK(history.velocity(player.id, feet, 1) == glm::dvec3{0});
    history.sample({{player.id, {feet + glm::dvec3{0.1, 0, 0}, 0}}});
    CHECK(history.velocity(player.id, feet + glm::dvec3{0.1, 0, 0}, 0) == glm::dvec3{0});
}
