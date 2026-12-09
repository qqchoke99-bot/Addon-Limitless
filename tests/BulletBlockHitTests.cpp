#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include "gun/BulletBlockHit.h"

namespace {
std::string readRepoFile(char const* relativePath) {
    std::ifstream in(std::filesystem::path(TACZ_PROJECT_DIR) / relativePath, std::ios::binary);
    REQUIRE(in);
    return {std::istreambuf_iterator<char>(in), {}};
}
} // namespace

TEST_CASE("Bullet block hit callback selection gates air, TargetBlock client-side, and vanilla blocks") {
    using namespace tacz::gun::blockhit;
    for (bool air : {false, true}) {
        for (bool target : {false, true}) {
            for (bool client : {false, true}) {
                auto const actual = selectCallback(air, target, client);
                CallbackKind expected = CallbackKind::VanillaProjectileHit;
                if (air) {
                    expected = CallbackKind::None;
                } else if (target) {
                    expected = client ? CallbackKind::None : CallbackKind::TargetBlock;
                }
                CHECK(actual == expected);
            }
        }
    }
}

TEST_CASE("Bullet block hit hole suppression blocks shattered air, target blocks, explosions, and invalid faces") {
    using namespace tacz::gun::blockhit;
    for (bool explosive : {false, true}) {
        for (bool airAfter : {false, true}) {
            for (bool wasTarget : {false, true}) {
                for (bool isTargetAfter : {false, true}) {
                    for (uint8_t face : {uint8_t{0}, uint8_t{5}, uint8_t{6}, uint8_t{255}}) {
                        bool const expected = !explosive && !airAfter && !wasTarget && !isTargetAfter && face < 6;
                        CHECK(shouldSendHole(explosive, airAfter, wasTarget, isTargetAfter, face) == expected);
                    }
                }
            }
        }
    }

    CHECK_FALSE(needsExplosionHistory(false, false));
    CHECK(needsExplosionHistory(true, false));
    CHECK(needsExplosionHistory(false, true));
    CHECK(needsExplosionHistory(true, true));
}

TEST_CASE("Bullet block hit TargetBlock header is exposed on both client and server without bullet.json projectile") {
    auto const bulletHoleHeader = readRepoFile("src/native/BulletHole.h");
    auto const targetInclude = bulletHoleHeader.find("#include \"mc/world/level/block/TargetBlock.h\"");
    REQUIRE(targetInclude != std::string::npos);
    CHECK(bulletHoleHeader.find("#ifndef TACZ_SERVER") == std::string::npos);
    CHECK(bulletHoleHeader.find("block.getTypeName()==\"minecraft:target\"") != std::string::npos);
    CHECK(bulletHoleHeader.find("TargetBlock::$vftable()") != std::string::npos);

    auto const bulletJson = readRepoFile("packs/behavior_packs/tacz_bp/entities/bullet.json");
    CHECK(bulletJson.find("minecraft:projectile") == std::string::npos);
}

TEST_CASE("Bullet block hit production wiring sets owner and dispatches callbacks post-unlock in Java order") {
    auto const src = readRepoFile("src-server/server/BulletSystem.cpp");

    // Zero new hooks and zero MCNAPI calls.
    CHECK(src.find("LL_TYPE_INSTANCE_HOOK") == std::string::npos);
    CHECK(src.find("LL_AUTO_TYPE_INSTANCE_HOOK") == std::string::npos);
    CHECK(src.find("MCNAPI") == std::string::npos);

    // 1. fire() sets projectile owner immediately after spawning tacz:bullet.
    auto const firePos = src.find("void fire(");
    REQUIRE(firePos != std::string::npos);
    auto const fireBody = src.substr(firePos);
    auto const spawnPos = fireBody.find("CommandUtils::spawnEntityAt(");
    auto const setOwnerPos = fireBody.find("actor->setOwner(shooter.getOrCreateUniqueID());");
    auto const placePos = fireBody.find("place(*actor, motion);");
    REQUIRE(spawnPos != std::string::npos);
    REQUIRE(setOwnerPos != std::string::npos);
    REQUIRE(placePos != std::string::npos);
    CHECK(spawnPos < setOwnerPos);
    CHECK(setOwnerPos < placePos);

    // 2. tick() publishes AmmoHitBlockEvent, honors cancel before queuing PendingBlockHit,
    //    and never invokes vanilla block projectile callbacks while holding mutex.
    auto const tickPos = src.find("bool tick(");
    auto const tickAllPos = src.find("void tickAll(");
    REQUIRE(tickPos != std::string::npos);
    REQUIRE(tickAllPos != std::string::npos);
    REQUIRE(tickPos < tickAllPos);
    auto const tickBody = src.substr(tickPos, tickAllPos - tickPos);
    auto const publishPos = tickBody.find("ll::event::EventBus::getInstance().publish(event);");
    auto const cancelPos = tickBody.find("if (event.isCancelled())");
    auto const queuePos = tickBody.find("pendingBlockHits.push_back(");
    REQUIRE(publishPos != std::string::npos);
    REQUIRE(cancelPos != std::string::npos);
    REQUIRE(queuePos != std::string::npos);
    CHECK(publishPos < cancelPos);
    CHECK(cancelPos < queuePos);
    CHECK(tickBody.find("_processHitByProjectileAtPos") == std::string::npos);
    CHECK(tickBody.find("onProjectileHit") == std::string::npos);

    // 3. tickAll() preserves tracer endpoint / removal packet under lock, captures explosionHistory
    //    when explosive block hits are queued, unlocks mutex, then dispatches PendingBlockHit.
    auto const tickAllEnd = src.find("\n} // namespace", tickAllPos);
    REQUIRE(tickAllEnd != std::string::npos);
    auto const tickAllBody = src.substr(tickAllPos, tickAllEnd - tickAllPos);
    auto const sendRemovalPos = tickAllBody.find("sendRemoval(level, *it,it->motion.pos!=previous);");
    auto const historyPos = tickAllBody.find("gun::blockhit::needsExplosionHistory(");
    auto const samplePos = tickAllBody.find("targetHistory.sample(");
    auto const unlockPos = tickAllBody.find("lock.unlock();");
    auto const dispatchCallPos = tickAllBody.find("dispatchBlockHits(level, pendingBlockHits, explosionHistory);");
    REQUIRE(sendRemovalPos != std::string::npos);
    REQUIRE(historyPos != std::string::npos);
    REQUIRE(samplePos != std::string::npos);
    REQUIRE(unlockPos != std::string::npos);
    REQUIRE(dispatchCallPos != std::string::npos);
    CHECK(sendRemovalPos < historyPos);
    CHECK(historyPos < samplePos);
    CHECK(samplePos < unlockPos);
    CHECK(unlockPos < dispatchCallPos);

    // 4. dispatchBlockHits() executes the exact post-unlock Java sequence:
    //    fetch actor & verify alive/dimension -> place -> TargetBlock::_processHitByProjectileAtPos /
    //    BlockType::onProjectileHit -> explodeAmmo OR re-check non-air before BulletHolePacket -> removeActor.
    auto const dispatchPos = src.find("void dispatchBlockHits(");
    REQUIRE(dispatchPos != std::string::npos);
    REQUIRE(dispatchPos < tickPos);
    auto const dispatchBody = src.substr(dispatchPos, tickPos - dispatchPos);
    auto const fetchPos = dispatchBody.find("level.fetchEntity(b.entity, false)");
    auto const guardPos = dispatchBody.find("!actor || actor->mRemoved || actor->getDimensionId() != b.dimension");
    auto const placeFinalPos = dispatchBody.find("placeBullet(*actor, b, true);");
    auto const struckPos = dispatchBody.find("auto const& struck = region.getBlock(hit.blockPos);");
    auto const targetCheckPos = dispatchBody.find("native::holeTarget(struck)");
    auto const clientSidePos = dispatchBody.find("region.getLevel().isClientSide()");
    auto const targetCallPos = dispatchBody.find("._processHitByProjectileAtPos(toVec3(hit.hitPos), region, hit.blockPos, *actor);");
    auto const vanillaCallPos = dispatchBody.find("struck.getBlockType().onProjectileHit(region, hit.blockPos, *actor);");
    auto const explodePos = dispatchBody.find("explodeAmmo(level,");
    auto const afterBlockPos = dispatchBody.find("auto const& after = region.getBlock(hit.blockPos);");
    auto const afterAirPos = dispatchBody.find("after.isAir()");
    auto const holePacketPos = dispatchBody.find("net::BulletHolePacket{hit.hole}.sendTo(viewer);");
    auto const removePos = dispatchBody.find("removeActor(*remaining, b);");
    REQUIRE(fetchPos != std::string::npos);
    REQUIRE(guardPos != std::string::npos);
    REQUIRE(placeFinalPos != std::string::npos);
    REQUIRE(struckPos != std::string::npos);
    REQUIRE(targetCheckPos != std::string::npos);
    REQUIRE(clientSidePos != std::string::npos);
    REQUIRE(targetCallPos != std::string::npos);
    REQUIRE(vanillaCallPos != std::string::npos);
    REQUIRE(explodePos != std::string::npos);
    REQUIRE(afterBlockPos != std::string::npos);
    REQUIRE(afterAirPos != std::string::npos);
    REQUIRE(holePacketPos != std::string::npos);
    REQUIRE(removePos != std::string::npos);
    CHECK(fetchPos < guardPos);
    CHECK(guardPos < placeFinalPos);
    CHECK(placeFinalPos < struckPos);
    CHECK(struckPos < targetCheckPos);
    CHECK(targetCheckPos < clientSidePos);
    CHECK(clientSidePos < targetCallPos);
    CHECK(targetCallPos < vanillaCallPos);
    CHECK(vanillaCallPos < explodePos);
    CHECK(explodePos < afterBlockPos);
    CHECK(afterBlockPos < afterAirPos);
    CHECK(afterAirPos < holePacketPos);
    CHECK(holePacketPos < removePos);
}
