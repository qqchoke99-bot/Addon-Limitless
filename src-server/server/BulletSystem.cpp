#include "server/BulletSystem.h"
#include "server/Shooter.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>
#include <random>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

#include <fmt/format.h>
#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

#include "ll/api/event/EventBus.h"
#include "ll/api/event/ListenerBase.h"
#include "ll/api/event/player/PlayerJoinEvent.h"
#include "ll/api/event/server/ServerStoppingEvent.h"
#include "ll/api/event/world/ServerLevelTickEvent.h"
#include "ll/api/io/Logger.h"
#include "ll/api/service/Bedrock.h"

#include "mc/deps/core/math/Vec2.h"
#include "mc/deps/core/math/Vec3.h"
#include "mc/deps/core/string/HashedString.h"
#include "mc/deps/ecs/gamerefs_entity/GameRefsEntity.h"
#include "mc/deps/shared_types/legacy/actor/ActorDamageCause.h"
#include "mc/deps/vanilla_components/ActorDataDirtyFlagsComponent.h"
#include "mc/deps/vanilla_components/SubBBsComponent.h"
#include "mc/entity/components/SynchedActorDataComponent.h"
#include "mc/legacy/ActorUniqueID.h"
#include "mc/server/commands/CommandUtils.h"
#include "mc/world/actor/Actor.h"
#include "mc/world/actor/ActorCategory.h"
#include "mc/world/actor/ActorType.h"
#include "mc/world/actor/monster/EnderDragon.h"
#include "mc/world/actor/ActorDamageByChildActorSource.h"
#include "mc/world/actor/ActorDamageSource.h"
#include "mc/world/actor/ActorDataIDs.h"
#include "mc/world/actor/ActorDefinitionIdentifier.h"
#include "mc/world/actor/ActorEvent.h"
#include "mc/world/actor/ActorHurtResult.h"
#include "mc/world/actor/DataItem.h"
#include "mc/world/actor/HurtParameters.h"
#include "mc/world/actor/SynchedActorDataEntityWrapper.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/item/ItemStack.h"
#include "mc/world/level/BlockDestroySound.h"
#include "mc/world/level/BlockPos.h"
#include "mc/world/level/BlockSource.h"
#include "mc/world/level/Level.h"
#include "mc/world/level/ShapeType.h"
#include "mc/world/level/block/Block.h"
#include "mc/world/level/block/BlockChangeContext.h"
#include "mc/world/level/block/FireBlock.h"
#include "mc/world/level/block/TargetBlock.h"
#include "mc/world/phys/AABB.h"
#include "mc/world/phys/HitResult.h"
#include "mc/world/phys/HitResultType.h"

#include "debug/RenderDebug.h"
#include "gun/BulletBlockHit.h"
#include "gun/BulletHit.h"
#include "gun/BulletPhysics.h"
#include "gun/ConfigListMatcher.h"
#include "gun/TracerCounter.h"
#include "gun/GunStats.h"
#include "gun/ShootRules.h"
#include "pack/AttachmentEffects.h"
#include "config/RuntimeConfig.h"
#include "mod/TaczMod.h"
#include "net/HitFeedbackPacket.h"
#include "server/HitInput.h"
#include "gun/BulletExperiment.h"
#include "native/BulletWater.h"
#include "model/TaczBlocks.h"
#include "net/BulletPacket.h"
#include "server/TaczBlocks.h"
#include "gun/HitCandidates.h"
#include "net/AmmoVisualPacket.h"
#include "mc/legacy/ActorRuntimeID.h"
#include "server/AmmoHitBlockEvent.h"
#include "native/BulletHole.h"
#include "model/HitboxDebug.h"
#include "net/BulletDebugHitPacket.h"
#include "net/HeadshotConfigPacket.h"
#include "net/HudToastPacket.h"
#include "net/BulletHolePacket.h"
#include "nbt/GunItem.h"
#include "ll/api/event/EventBus.h"
#include "gun/Explosion.h"
#include "server/AmmoExplosion.h"
#include "server/BulletKnockback.h"
#include "gun/BulletKnockback.h"
#include "mc/world/attribute/AttributeInstance.h"
#include "mc/world/attribute/AttributeInstanceConstRef.h"
#include "mc/world/attribute/SharedAttributes.h"

namespace tacz::server::bullet {
namespace {

using Cause = SharedTypes::Legacy::ActorDamageCause;

ll::io::Logger& logger() { return TaczMod::getInstance().getSelf().getLogger(); }

struct Bullet {
    ActorUniqueID     entity;
    ActorUniqueID     shooter;
    gun::BulletMotion motion;
    glm::dvec3        origin;
    gun::BulletDamage damage;
    int               pierce = 1;
    float             knockback = 0;
    bool              igniteEntity = false;
    bool              igniteBlock  = false;
    int               igniteSeconds = 0;
    int               serial = 0;
    pack::ResourceId  gunId;
    std::string ammoId,displayId;
    bool explosive=false,tracer=false;
    float tracerSize=1;
    pack::ExplosionData explosion;
    int explosionDelay=0;
    uint64_t runtime = 0;
    int dimension = 0;
    std::vector<ActorUniqueID> viewers;
    bool experimentDiagnostic = false, placed = false, water = false;
    unsigned observedTicks = 0, placements = 0;
};

std::mutex          mutex;
std::vector<Bullet> bullets;
std::mutex tracerMutex; // lifecycle resets can run inside native damage callbacks
std::unordered_map<int64_t,uint64_t> tracerCounts;
int                 nextSerial = 1;
gun::DisplacementHistory targetHistory;
Level const* historyLevel = nullptr;

std::array<ll::event::ListenerPtr, 3> listeners;
std::mutex                            headshotMutex;
std::vector<std::string>              headshotEntries;
model::hitboxdebug::HeadshotBoxMap    headshotCustomBoxes;

bool isDestroyableBlock(Block const& block, model::config::ServerGameplayConfig const& cfg) {
    return gun::configlist::matchesBlockList(
        block.getTypeName(),
        [&](std::string_view tag) { return block.hasTag(HashedString{tag}); },
        cfg.destroyBlocks
    );
}

bool isBulletDamageIgnored(Actor const& actor, model::config::ServerGameplayConfig const& cfg) {
    if (!cfg.enableBulletDamageIgnoreList) return false;
    return gun::configlist::matchesEntityList(
        actor.getTypeName(),
        [&](std::string_view tag) {
            return actor.hasFamily(HashedString{tag}) || actor.hasTag(std::string(tag));
        },
        cfg.bulletDamageIgnoreList
    );
}

BlockPos adjacentFacePos(BlockPos const& pos, uint8_t face) {
    switch (face) {
    case 0: return {pos.x, pos.y - 1, pos.z};
    case 1: return {pos.x, pos.y + 1, pos.z};
    case 2: return {pos.x, pos.y, pos.z - 1};
    case 3: return {pos.x, pos.y, pos.z + 1};
    case 4: return {pos.x - 1, pos.y, pos.z};
    case 5: return {pos.x + 1, pos.y, pos.z};
    default: return pos;
    }
}

std::vector<std::string> loadHeadshotConfigLocked() {
    headshotEntries.clear();
    headshotCustomBoxes.clear();
    try {
        auto const path = TaczMod::getInstance().getSelf().getModDir() / "config" / "headshot_aabb.json";
        if (std::ifstream in{path, std::ios::binary}; in) {
            std::ostringstream ss;
            ss << in.rdbuf();
            headshotEntries     = model::hitboxdebug::parseHeadshotConfigJson(ss.str());
            headshotCustomBoxes = model::hitboxdebug::parseHeadshotAabbEntries(headshotEntries);
        } else {
            std::filesystem::create_directories(path.parent_path());
            std::ofstream out{path, std::ios::binary};
            out << nlohmann::json{{"headShotAABB", nlohmann::json::array()}}.dump(2) << '\n';
        }
    } catch (std::exception const& e) {
        logger().warn("[headshot-config] failed to load config/headshot_aabb.json: {}", e.what());
    }
    return headshotEntries;
}

model::hitboxdebug::HeadshotBoxMap snapshotHeadshotBoxes() {
    std::lock_guard lock(headshotMutex);
    return headshotCustomBoxes;
}

std::vector<std::string> snapshotHeadshotEntries() {
    std::lock_guard lock(headshotMutex);
    return headshotEntries;
}
uint64_t experimentTick = 0;
struct DiagnosticArm { gun::bullet::DiagnosticBudget budget; };
std::unordered_map<int64_t, DiagnosticArm> experimentArms;

Vec3       toVec3(glm::dvec3 v) { return {static_cast<float>(v.x), static_cast<float>(v.y), static_cast<float>(v.z)}; }
glm::dvec3 toGlm(Vec3 const& v) { return {v.x, v.y, v.z}; }

// Not called: inherits the shooter's full real Bedrock movement (grounded Y
// excluded). This does not match Java server-side getDeltaMovement(), normally
// ~0 horizontally while walking, sprinting or flying. Retained compiled for review.
[[maybe_unused]] glm::dvec3 unusedFullBedrockShooterInheritance(Player& shooter) {
    auto inherited = toGlm(shooter.getPosDelta());
    if (shooter.isOnGround()) inherited.y = 0;
    return inherited;
}

void place(Actor& actor, gun::BulletMotion const& motion) {
    auto rot = motion.rotation();
    if (debug::bulletMoveMode == 1) {
        actor.teleport(toVec3(motion.pos), actor.getDimensionId(), Vec2{rot.x, rot.y});
    } else {
        actor.moveTo(toVec3(motion.pos), Vec2{rot.x, rot.y});
    }
}

void placeBullet(Actor& actor, Bullet& b, bool final = false) {
    if (!gun::bullet::placeDue(b.motion.age, final)) return;
    gun::bullet::Placement stamp;
    stamp.serial = b.serial; stamp.runtime = b.runtime; stamp.unique = b.entity.rawID; stamp.dimension = b.dimension;
    stamp.age = final ? static_cast<int>(b.observedTicks) : b.motion.age;
    stamp.pos = glm::vec3(b.motion.pos);
    // Ordered metadata precedes any native movement caused by this placement.
    // Never infer a position's age from the receiving client's tick phase.
    for (auto id : b.viewers) if (auto* viewer = actor.getLevel().fetchEntity(id,false); viewer && viewer->isPlayer())
        net::BulletPlacementPacket{stamp}.sendTo(*static_cast<Player*>(viewer));
    place(actor, b.motion); b.placed = true; ++b.placements;
}
void removeActor(Actor& actor, Bullet& b) {
    if (!b.placed) placeBullet(actor, b, true); // final authoritative endpoint, even between scheduled placements
    actor.remove();
}
void sendVisual(Level& level,Bullet const& b,bool removed=false,bool moved=false) {
    model::ammo::Message m;
    m.serial=b.serial; m.runtime=b.runtime; m.unique=b.entity.rawID; m.owner=b.shooter.rawID;
    m.dimension=b.dimension; m.age=b.motion.age; m.life=b.motion.life;
    m.velocity=b.motion.vel; m.ammo=b.ammoId; m.gun=b.gunId.toString(); m.display=b.displayId; m.removed=removed;
    m.tracer=b.tracer;
    m.tracerSize=b.tracerSize;
    if (removed && moved) m.tracerEnd=b.motion.pos;
    // A superset of native trackers, including clients joining or entering range
    // later. Metadata alone never creates an actor or extends native residency.
    level.forEachPlayer([&](Player& viewer) {
        if (viewer.getDimensionId()==b.dimension) net::AmmoVisualPacket{m}.sendTo(viewer);
        return true;
    });
}
void sendRemoval(Level& level, Bullet const& b,bool moved) {
    sendVisual(level,b,true,moved);
    gun::bullet::Message m;
    m.kind = gun::bullet::Kind::Remove; m.serial = b.serial; m.runtime = b.runtime;
    m.unique = b.entity.rawID; m.dimension = b.dimension; m.motion = b.motion;
    for (auto id : b.viewers) if (auto* viewer = level.fetchEntity(id, false); viewer && viewer->isPlayer())
        net::BulletPacket{m}.sendTo(*static_cast<Player*>(viewer));
}

void sendDebugHit(Level& level, int dimension, glm::dvec3 pos, bool entityHit, bool headshot) {
    if (level.isClientSide()) return;
    net::BulletDebugHitPacket const packet(
        model::hitboxdebug::HitMessage{dimension, pos, entityHit, headshot}
    );
    level.forEachPlayer([&](Player& player) {
        if (player.getDimensionId() != dimension) return true;
        auto const playerPos = player.getPosition();
        glm::dvec3 const delta{playerPos.x - pos.x, playerPos.y - pos.y, playerPos.z - pos.z};
        if (glm::dot(delta, delta) <= 128.0 * 128.0) {
            packet.sendTo(player);
        }
        return true;
    });
}
void experimentSummary(Bullet& b, char const* reason) {
    if (!b.experimentDiagnostic) return;
    logger().info("[bullet-exp-server-summary] serial={} ticks={} placements={} endpoint=({:.6f},{:.6f},{:.6f}) reason={}",
        b.serial,b.observedTicks,b.placements,b.motion.pos.x,b.motion.pos.y,b.motion.pos.z,reason);
    b.experimentDiagnostic = false;
}
void experimentLog(Bullet& b, Actor const* actor, bool alive) {
    if (!b.experimentDiagnostic) return;
    if (b.observedTicks <= 400) {
        auto p = actor ? toGlm(actor->getPosition()) : b.motion.pos;
        logger().info("[bullet-exp-server] serial={} age={} tick={} sim=({:.6f},{:.6f},{:.6f}) actor=({:.6f},{:.6f},{:.6f}) placed={} sync=every5 moveMode={} water={} alive={}",
            b.serial,b.motion.age,experimentTick,b.motion.pos.x,b.motion.pos.y,b.motion.pos.z,p.x,p.y,p.z,b.placed,
            debug::bulletMoveMode.load(),b.water,alive);
    }
    if (!alive || b.observedTicks >= 400) {
        experimentSummary(b,alive ? "diagnostic-window" : "removed");
    }
}

// TACZ splits each hit into an armour-reduced part and an armour-piercing part. Bedrock has no
// bullet damage type, so the piercing part uses the first cause the game does not reduce by
// armour; it is picked once at runtime instead of assuming which causes bypass armour.
Cause piercingCause() {
    static std::optional<Cause> chosen;
    if (!chosen) {
        for (Cause candidate : {Cause::Magic, Cause::Override, Cause::Void}) {
            ActorDamageSource source(candidate, {});
            if (!source.isReducedByArmorReduction()) {
                chosen = candidate;
                break;
            }
        }
        if (!chosen) {
            chosen = Cause::Projectile;
            logger().warn("No damage cause bypasses armour; armour_ignore has no effect");
        }
        logger().info("Armour-piercing bullet damage uses cause {}", static_cast<int>(*chosen));
    }
    return *chosen;
}

// TACZ BlockRayTrace: PassThroughBlocks config + blocks tagged tacz:bullet_ignore
// (iron bars, fences, fence gates, leaves) let bullets through.
bool bulletPassesThrough(Block const& block, model::config::ServerGameplayConfig const& cfg) {
    if (!cfg.passThroughBlocks.empty()
        && gun::configlist::matchesBlockList(
            block.getTypeName(),
            [&](std::string_view tag) { return block.hasTag(HashedString{tag}); },
            cfg.passThroughBlocks
        )) {
        return true;
    }
    std::string_view name = block.getTypeName();
    if (auto colon = name.find(':'); colon != std::string_view::npos) name.remove_prefix(colon + 1);
    return name == "iron_bars" || name.ends_with("fence") || name.ends_with("fence_gate")
        || name.find("leaves") != std::string_view::npos;
}

// One hurt() call. TACZ clears the target's hurt cooldown before each part so full-auto fire
// is not swallowed by invulnerability frames.
bool applyDamage(Actor& target, Actor const& bulletActor, Actor const* shooter, float amount, Cause cause, bool knockback) {
    if (amount <= 0) return false;
    target.mInvulnerableTime = 0;
    target.mLastHurt         = 0;
    HurtParameters params(knockback, false);
    if (shooter) {
        ActorDamageByChildActorSource source(bulletActor, *shooter, cause);
        return static_cast<bool>(target.hurt(source, amount, params));
    }
    ActorDamageSource source(cause, {});
    return static_cast<bool>(target.hurt(source, amount, params));
}

// TACZ EntityUtil PROJECTILE_TARGETS plus the owner / same-vehicle exclusions.
bool isTarget(Actor& candidate, Actor const& bulletActor, Actor const* shooter) {
    if (&candidate == &bulletActor || &candidate == shooter) return false;
    std::string const& typeName = candidate.getTypeName();
    if (typeName == "tacz:bullet") return false;
    if (candidate.hasCategory(ActorCategory::Item)) return false;
    bool const shootableNonMob = (typeName == "tacz:target_minecart")
        || candidate.hasCategory(ActorCategory::Boat)
        || candidate.hasCategory(ActorCategory::Minecart)
        || candidate.isType(ActorType::EnderCrystal)
        || candidate.isType(ActorType::Painting)
        || candidate.isType(ActorType::LeashKnot)
        || candidate.isType(ActorType::ShulkerBullet)
        || candidate.isType(ActorType::LargeFireball);
    if (!shootableNonMob && !candidate.hasCategory(ActorCategory::Mob)) return false;
    if (candidate.mRemoved || candidate.isDead() || !candidate.isAlive() || candidate.isSpectator()) return false;
    if (shooter) {
        Actor* vehicle = shooter->getVehicle();
        if (vehicle && (&candidate == vehicle || candidate.getVehicle() == vehicle)) return false;
    }
    return true;
}

struct EntityHit {
    Actor*     actor;
    glm::dvec3 pos;
    double     distance; // from the segment start, for ordering
    bool       headshot;
    AABB*      hitPart = nullptr;
};

struct PendingExplosion {
    Bullet bullet;
    ActorUniqueID target{};
    bool headshot=false;
};
struct PendingBlockHit {
    Bullet               bullet;
    BlockPos             blockPos;
    glm::dvec3           hitPos;
    model::hole::Message hole;
};
void queueExplosion(Bullet& b,glm::dvec3 position,std::vector<PendingExplosion>& pending,
    ActorUniqueID target={},bool headshot=false) {
    b.motion.pos=position;
    pending.push_back({b,target,headshot});
}

void dispatchBlockHits(
    Level&                          level,
    std::vector<PendingBlockHit>&   hits,
    gun::DisplacementHistory const& explosionHistory
) {
    for (auto& hit : hits) {
        auto& b = hit.bullet;
        auto* actor = level.fetchEntity(b.entity, false);
        if (!actor || actor->mRemoved || actor->getDimensionId() != b.dimension) continue;
        placeBullet(*actor, b, true);
        sendDebugHit(level, b.dimension, hit.hole.hit, false, false);
        auto& region = actor->getDimensionBlockSource();
        bool wasTarget = false;
        if (region.hasChunksAt(hit.blockPos, 0, false)) {
            auto const& struck = region.getBlock(hit.blockPos);
            bool const air = struck.isAir();
            wasTarget = !air && native::holeTarget(struck);
            if (!air && model::blocks::isTargetBlockName(struck.getTypeName())) {
                float const totalDamage = b.damage.atDistance(glm::length(hit.hitPos - b.origin));
                blocks::onTargetBulletHit(
                    level,
                    region,
                    hit.blockPos,
                    struck,
                    hit.hole.face,
                    hit.hitPos,
                    totalDamage,
                    level.fetchEntity(b.shooter, false)
                );
            } else {
                switch (gun::blockhit::selectCallback(air, wasTarget, region.getLevel().isClientSide())) {
                case gun::blockhit::CallbackKind::TargetBlock:
                    static_cast<TargetBlock const&>(struck.getBlockType())
                        ._processHitByProjectileAtPos(toVec3(hit.hitPos), region, hit.blockPos, *actor);
                    break;
                case gun::blockhit::CallbackKind::VanillaProjectileHit:
                    struck.getBlockType().onProjectileHit(region, hit.blockPos, *actor);
                    break;
                case gun::blockhit::CallbackKind::None:
                    break;
                }
            }
            auto const serverCfg = config::serverConfig();
            if (!b.explosive && !air && !wasTarget && serverCfg.destroyGlass && isDestroyableBlock(struck, serverCfg)) {
                float const hardness = struck.getDestroySpeed(ItemStack::EMPTY_ITEM());
                if (hardness >= 0.0f && static_cast<double>(hardness) <= serverCfg.destroyBlockHardnessThreshold) {
                    level.destroyBlock(region, hit.blockPos, false, BlockChangeContext{}, BlockDestroySound::Play);
                }
            }
            if (!b.explosive && b.igniteBlock && hit.hole.face <= 5) {
                level.spawnParticleEffect("minecraft:lava_particle", toVec3(hit.hitPos), &actor->getDimension());
                BlockPos const offsetPos = adjacentFacePos(hit.blockPos, hit.hole.face);
                if (region.hasChunksAt(offsetPos, 0, false) && region.getBlock(offsetPos).isAir()
                    && FireBlock::isValidFireLocation(region, offsetPos)) {
                    if (auto fire = Block::tryGetFromRegistry(HashedString{"minecraft:fire"})) {
                        region.setBlock(offsetPos, *fire, 3, nullptr, BlockChangeContext{});
                        thread_local std::mt19937 lavaRng{std::random_device{}()};
                        std::uniform_real_distribution<double> offsetDist(-1.0, 1.0);
                        for (int p = 0; p < 4; ++p) {
                            Vec3 const pPos{
                                static_cast<float>(hit.hitPos.x + offsetDist(lavaRng)),
                                static_cast<float>(hit.hitPos.y),
                                static_cast<float>(hit.hitPos.z + offsetDist(lavaRng))
                            };
                            level.spawnParticleEffect("minecraft:lava_particle", pPos, &actor->getDimension());
                        }
                    }
                }
            }
        }
        if (b.explosive) {
            explodeAmmo(level, {b.entity, b.shooter, {}, b.dimension, hit.hitPos, b.explosion}, explosionHistory);
        } else if (region.hasChunksAt(hit.blockPos, 0, false)) {
            auto const& after = region.getBlock(hit.blockPos);
            bool const airAfter = after.isAir();
            if (gun::blockhit::shouldSendHole(
                    b.explosive, airAfter, wasTarget, !airAfter && native::holeTarget(after), hit.hole.face
                )) {
                double const sendDist = static_cast<double>(config::serverConfig().bulletHitBlockEffectSendDistance);
                level.forEachPlayer([&](Player& viewer) {
                    if (viewer.getOrCreateUniqueID() == b.shooter
                        || model::hole::recipient(viewer.getDimensionId(), toGlm(viewer.getFeetPos()), hit.hole, sendDist)) {
                        net::BulletHolePacket{hit.hole}.sendTo(viewer);
                    }
                    return true;
                });
            }
        }
        if (auto* remaining = level.fetchEntity(b.entity, false); remaining && !remaining->mRemoved) {
            removeActor(*remaining, b);
        }
    }
}

std::vector<EntityHit> findEntityHits(
    BlockSource& region,
    Actor const& bulletActor,
    Actor const* shooter,
    glm::dvec3   from,
    glm::dvec3   to,
    Bullet const& bullet
) {
    std::vector<EntityHit> hits;
    auto bounds=gun::bulletScanBox(from,bullet.motion.vel);
    AABB scan{toVec3(bounds.min), toVec3(bounds.max)};
    std::vector<Actor*> candidates;
    for (Actor* candidate : region.getEntities(scan, 2.5f)) gun::appendHitCandidate(candidates, candidate);
    // LL getEntities scans chunk entities, not players. Stay in the bullet's
    // dimension/scan box and merge before the unchanged target/hitbox checks.
    // tickAll already owns mutex; this synchronous callback acquires no locks.
    bulletActor.getLevel().forEachPlayer([&](Player& player) {
        if (player.getDimensionId() == bulletActor.getDimensionId() && scan.intersects(player.getAABB()))
            gun::appendHitCandidate<Actor>(candidates, &player);
        return true;
    });
    auto const customBoxes = snapshotHeadshotBoxes();
    auto const serverCfg = config::serverConfig();
    for (Actor* candidate : candidates) {
        if (!candidate || !isTarget(*candidate, bulletActor, shooter)) continue;
        if (isBulletDamageIgnored(*candidate, serverCfg)) continue;

        auto const vel = targetHistory.velocity(
            candidate->getOrCreateUniqueID().rawID, toGlm(candidate->getPosition()), candidate->getDimensionId()
        );
        auto clipBox = [&](AABB const& rawAabb, bool& outHeadshot) -> std::optional<glm::dvec3> {
            glm::dvec3 boxMin{toGlm(rawAabb.min)};
            glm::dvec3 boxMax{toGlm(rawAabb.max)};
            if (candidate->getTypeName() == "tacz:target_minecart") {
                double const cx = (boxMin.x + boxMax.x) * 0.5;
                double const cz = (boxMin.z + boxMax.z) * 0.5;
                boxMin          = {cx - 0.375, boxMin.y, cz - 0.375};
                boxMax          = {cx + 0.375, boxMin.y + 2.4, cz + 0.375};
            }
            gun::HitboxTarget target{
                {boxMin, boxMax}, vel, candidate->isPlayer(), candidate->isSneaking(), candidate->getVehicle() != nullptr
            };
            auto const fixed = gun::fixedHitbox(target, serverCfg.serverHitboxOffset);
            auto       pos   = gun::clip(fixed, from, to);
            if (!pos) return std::nullopt;
            glm::dvec3 const shift    = fixed.min - toGlm(rawAabb.min);
            glm::dvec3 const localHit = *pos - shift;
            glm::dvec3 const feetPos{
                (double(rawAabb.min.x) + double(rawAabb.max.x)) * 0.5,
                double(rawAabb.min.y),
                (double(rawAabb.min.z) + double(rawAabb.max.z)) * 0.5
            };
            outHeadshot = candidate->hasCategory(ActorCategory::Mob)
                       && candidate->getTypeName() != "tacz:target_minecart"
                       && model::hitboxdebug::isHeadshotHit(
                              candidate->getTypeName(),
                              customBoxes,
                              localHit,
                              feetPos,
                              candidate->getEyePos().y
                          );
            return pos;
        };

        std::optional<glm::dvec3> bestPos;
        double                    bestDist = std::numeric_limits<double>::max();
        bool                      bestHead = false;
        AABB*                     bestPart = nullptr;

        if (candidate->isType(ActorType::Dragon)) {
            auto& dragon = static_cast<EnderDragon&>(*candidate);
            std::array<AABB*, 8> const parts{
                static_cast<AABB*>(dragon.mHead),
                static_cast<AABB*>(dragon.mNeck),
                static_cast<AABB*>(dragon.mBody),
                static_cast<AABB*>(dragon.mTail1),
                static_cast<AABB*>(dragon.mTail2),
                static_cast<AABB*>(dragon.mTail3),
                static_cast<AABB*>(dragon.mWing1),
                static_cast<AABB*>(dragon.mWing2)
            };
            bool anyPart = false;
            for (AABB* part : parts) {
                if (!part) continue;
                anyPart = true;
                bool ignoredHead = false;
                if (auto p = clipBox(*part, ignoredHead)) {
                    double const d = glm::length(*p - from);
                    if (d < bestDist) {
                        bestDist = d;
                        bestPos  = p;
                        bestHead = (part == static_cast<AABB*>(dragon.mHead));
                        bestPart = part;
                    }
                }
            }
            if (!anyPart) {
                bool head = false;
                if (auto p = clipBox(candidate->getAABB(), head)) {
                    bestPos  = p;
                    bestDist = glm::length(*p - from);
                    bestHead = head;
                }
            }
        } else if (auto subBBs = candidate->getEntityContext().tryGetComponent<SubBBsComponent>();
                   subBBs && !subBBs->mSubBBs->empty()) {
            for (AABB& part : *subBBs->mSubBBs) {
                bool head = false;
                if (auto p = clipBox(part, head)) {
                    double const d = glm::length(*p - from);
                    if (d < bestDist) {
                        bestDist = d;
                        bestPos  = p;
                        bestHead = head;
                        bestPart = &part;
                    }
                }
            }
        } else {
            bool head = false;
            if (auto p = clipBox(candidate->getAABB(), head)) {
                bestPos  = p;
                bestDist = glm::length(*p - from);
                bestHead = head;
            }
        }

        if (bestPos) {
            hits.push_back({candidate, *bestPos, bestDist, bestHead, bestPart});
        }
    }
    std::ranges::sort(hits, {}, &EntityHit::distance);
    return hits;
}

void reportHit(Actor const*, std::string const& info) {
    logger().info("{}", info);
}

void setSynchedActorInt(Actor& actor, ActorDataIDs id, int value) {
    auto const key   = static_cast<ushort>(id);
    auto&      items = *actor.mEntityData->mData->mData->mItemsArray;
    for (auto const& item : items) {
        if (item && item->getId() == key && item->setData(int{value})) {
            if (key < 142) {
                actor.mEntityData->mData->mData->mDirtyFlags->set(key);
                actor.mEntityData->mDirtyFlags->mDirtyFlags->set(key);
            }
            break;
        }
    }
}

void hitEntity(Bullet& b, Actor&, Actor* shooter, EntityHit const& hit) {
    Actor& target = *hit.actor;
    double fromMuzzle = glm::length(hit.pos - b.origin);
    if (target.getTypeName() == "tacz:target_minecart") {
        float const totalDamage = b.damage.atDistance(fromMuzzle);
        auto&       level       = target.getLevel();
        setSynchedActorInt(target, ActorDataIDs::Hurt, 10);
        setSynchedActorInt(target, ActorDataIDs::HurtDir, -1);
        setSynchedActorInt(target, ActorDataIDs::StructuralIntegrity, 30);
        blocks::trackTargetMinecartHurt(target, 30);
        target._sendDirtyActorData();
        level.broadcastActorEvent(target, ActorEvent::Hurt, 0, std::nullopt);

        blocks::broadcastTargetHitSound(level, b.dimension, BlockPos{target.getPosition()});

        shooter = level.fetchEntity(b.shooter, false);
        if (shooter && shooter->isPlayer()) {
            auto&        sp   = static_cast<Player&>(*shooter);
            auto const   sPos = sp.getPosition();
            double const dist = glm::length(toGlm(target.getPosition()) - glm::dvec3{sPos.x, sPos.y, sPos.z});
            net::HitFeedbackPacket{b.gunId.toString(), b.displayId, false, false}.sendTo(sp);
            net::HudToastPacket{
                "message.tacz.target_minecart.hit",
                {fmt::format("{:.1f}", totalDamage), fmt::format("{:.2f}", dist)}
            }
                .sendTo(sp);
        }
        reportHit(
            shooter,
            fmt::format("[bullet #{}] hit tacz:target_minecart at {:.1f} m: {:.2f}", b.serial, fromMuzzle, totalDamage)
        );
        return;
    }
    auto   split      = b.damage.onHit(fromMuzzle, hit.headshot);
    bool const isMob  = target.hasCategory(ActorCategory::Mob);
    int    before     = isMob ? target.getHealth() : 0;
    bool modern=gun::bulletknockback::enabled.load(std::memory_order_relaxed);
    auto targetId=target.getOrCreateUniqueID();
    auto& level=target.getLevel();
    // Apply ignite before damage so one-shot kills die burning (cooked drops) + spawn Java LAVA particle.
    if (b.igniteEntity && b.igniteSeconds > 0) {
        target.setOnFire(b.igniteSeconds, true);
        level.spawnParticleEffect("minecraft:lava_particle", target.getEyePos(), &target.getDimension());
    }
    bool const useMagicDamage = target.isType(ActorType::EnderMan);
    Cause const normalCause   = useMagicDamage ? Cause::Magic : Cause::Projectile;
    Cause const pierceCause   = useMagicDamage ? Cause::Magic : piercingCause();
    auto damagePart=[&](float amount,Cause cause,bool legacyKnockback,char const* part) {
        auto* victim=level.fetchEntity(targetId,false);
        auto* projectile=level.fetchEntity(b.entity,false);
        auto* attacker=level.fetchEntity(b.shooter,false);
        if (!victim || !projectile || victim->getDimensionId()!=b.dimension) return false;
        if (hit.hitPart) victim->mLastHitBB = hit.hitPart;
        auto before=toGlm(victim->getPosDelta());
        auto direction=attacker ? toGlm(attacker->getPosition())-toGlm(victim->getPosition()) : glm::dvec3{0};
        bool applied=applyDamage(*victim,*projectile,attacker,amount,cause,!modern && legacyKnockback);
        victim=level.fetchEntity(targetId,false); // native hurt/plugin callbacks may retire it
        if (!victim || victim->getDimensionId()!=b.dimension) return applied;
        if (!victim->hasCategory(ActorCategory::Mob)) return applied;
        bool grounded=victim->isOnGround();
        double resistance=0;
        auto ratio=gun::bulletknockback::ratio(direction,glm::dvec3{0},glm::dvec2{0});
        if (b.knockback>0 && gun::bulletknockback::applyPart(modern,applied,attacker!=nullptr,amount)) {
            auto attribute=victim->getAttribute(SharedAttributes::KNOCKBACK_RESISTANCE());
            if (auto* value=attribute.mPtr) resistance=value->mCurrentValue;
            static std::mt19937 knockbackRng{std::random_device{}()};
            std::uniform_real_distribution<double> unit(0,1);
            while (glm::dot(ratio,ratio)<1.0e-4)
                ratio={(unit(knockbackRng)-unit(knockbackRng))*.01,(unit(knockbackRng)-unit(knockbackRng))*.01};
            if (auto velocity=gun::bulletknockback::velocity(toGlm(victim->getPosDelta()),b.knockback,resistance,ratio,grounded))
                sendBulletMotion(*victim,*velocity);
        }
        if (gun::bulletknockback::takeDiagnostic()) {
            auto after=toGlm(victim->getPosDelta());
            logger().info("[bullet-knockback] serial={} tick={} gun={} target={} part={} modern={} amount={} applied={} strength={} resistance={} ground={} ratio=({},{}) before=({},{},{}) after=({},{},{})",
                b.serial,experimentTick,b.gunId.toString(),targetId.rawID,part,modern,amount,applied,b.knockback,resistance,grounded,
                ratio.x,ratio.y,before.x,before.y,before.z,after.x,after.y,after.z);
        }
        return applied;
    };
    bool normal=damagePart(split.normal,normalCause,b.knockback>0,"normal");
    bool piercing=damagePart(split.armorPiercing,pierceCause,false,"piercing");
    auto* remaining=level.fetchEntity(targetId,false);
    if (!remaining || remaining->getDimensionId()!=b.dimension) return;
    int  after  = isMob ? remaining->getHealth() : 0;
    bool killed = remaining->isDead() || !remaining->isAlive();
    shooter=level.fetchEntity(b.shooter,false);
    if (isMob && (normal || piercing) && shooter && shooter->isPlayer())
        net::HitFeedbackPacket{b.gunId.toString(),b.displayId,hit.headshot,killed}.sendTo(*static_cast<Player const*>(shooter));

    AABB const& aabb = remaining->getAABB();
    reportHit(
        shooter,
        fmt::format(
            "[bullet #{}] hit {}{} at {:.1f} m: {:.2f} + {:.2f} piercing (applied {}/{}), hp {} -> {}{} "
            "| hit y {:.2f} above feet, eye {:.2f}",
            b.serial,
            remaining->getTypeName(),
            hit.headshot ? " (HEAD)" : "",
            fromMuzzle,
            split.normal,
            split.armorPiercing,
            normal,
            piercing,
            before,
            after,
            killed ? " KILLED" : "",
            hit.pos.y - aabb.min.y,
            remaining->getEyePos().y - aabb.min.y
        )
    );
}

// Advances one bullet by a tick. Returns false when it should be removed.
bool tick(
    Level&                         level,
    Bullet&                        b,
    std::string&                   reason,
    std::vector<PendingExplosion>& pending,
    std::vector<PendingBlockHit>&  pendingBlockHits
) {
    ++b.observedTicks; b.placed = false; b.water = false;
    Actor* actor = level.fetchEntity(b.entity, false);
    if (!actor) {
        reason = "entity gone";
        return false;
    }
    Actor* shooter = level.fetchEntity(b.shooter, false);
    auto&  region  = actor->getDimensionBlockSource();
    if (b.explosive && gun::explosion::fuseDue(b.explosionDelay)) {
        queueExplosion(b,b.motion.pos,pending);
        reason="explosion fuse";
        return false;
    }
    auto   from    = b.motion.pos;
    auto   to      = b.motion.next();
    if (!region.hasChunksAt(BlockPos{toVec3(to)}, 0, false)) {
        reason = "unloaded chunk";
        removeActor(*actor, b);
        return false;
    }
    // Blocks first (collision shape, fluids ignored: TACZ ClipContext COLLIDER / NONE); entities
    // are then only looked for up to the block hit.
    double distance = glm::length(to - from);
    auto const serverCfg = config::serverConfig();
    auto   blockHit = region.clip(
        toVec3(from),
        toVec3(to),
        false,
        ShapeType::Collision,
        (static_cast<int>(distance) + 1) * 2,
        false,
        false,
        nullptr,
        [&serverCfg](BlockSource const&, Block const& block, bool) { return !bulletPassesThrough(block, serverCfg); },
        false
    );
    bool hitBlock = blockHit.mType == HitResultType::Tile;
    auto end      = hitBlock ? toGlm(blockHit.mPos) : to;

    for (auto const& hit : findEntityHits(region, *actor, shooter, from, end, b)) {
        sendDebugHit(actor->getLevel(), b.dimension, hit.pos, true, hit.headshot);
        if (b.explosive) {
            if (hit.actor->getTypeName() == "tacz:target_minecart") {
                hitEntity(b, *actor, shooter, hit);
                b.motion.pos = hit.pos;
                reason = "stopped in " + hit.actor->getTypeName();
                removeActor(*actor, b);
                return false;
            }
            queueExplosion(b,hit.pos,pending,hit.actor->getOrCreateUniqueID(),hit.headshot);
            reason="explosion entity";
            return false;
        }
        hitEntity(b, *actor, shooter, hit);
        if (gun::explosion::stopsAfterEntity(b.explosive,--b.pierce)) {
            b.motion.pos = hit.pos;
            reason = "stopped in " + hit.actor->getTypeName();
            removeActor(*actor, b);
            return false;
        }
    }
    if (hitBlock) {
        model::hole::Message hole;
        hole.dimension=b.dimension; hole.block={blockHit.mBlock.x,blockHit.mBlock.y,blockHit.mBlock.z};
        hole.hit=end; hole.face=static_cast<uint8_t>(blockHit.mFacing);
        hole.incendiary=b.igniteEntity || b.igniteBlock;
        hole.gun=b.gunId.toString(); hole.ammo=b.ammoId; hole.display=b.displayId;
        AmmoHitBlockEvent event{*actor,region,hole};
        ll::event::EventBus::getInstance().publish(event);
        // Java cancellation returns before block-hit effects and bullet discard.
        if (event.isCancelled()) {
            b.water=native::bulletInWater(region,b.motion.pos);
            bool alive=b.motion.step(b.water);
            if (alive) placeBullet(*actor,b); else { reason="lifetime"; removeActor(*actor,b); }
            return alive;
        }
        // Defer vanilla block projectile callbacks, explosion/bullet hole, and actor removal
        // until after mutex unlock so block callbacks cannot deadlock on BulletSystem::mutex.
        b.motion.pos = end;
        pendingBlockHits.push_back({b, blockHit.mBlock, end, std::move(hole)});
        reason = b.explosive
            ? "explosion block"
            : fmt::format("hit block ({}, {}, {})", blockHit.mBlock.x, blockHit.mBlock.y, blockHit.mBlock.z);
        return false;
    }
    b.water = native::bulletInWater(region, b.motion.pos);
    bool alive = b.motion.step(b.water);
    if (alive) placeBullet(*actor, b);
    if (!alive) {
        reason = "expired";
        removeActor(*actor, b);
    }
    return alive;
}

void tickAll(Level& level) {
    std::vector<PendingExplosion> pending;
    std::vector<PendingBlockHit>  pendingBlockHits;
    std::unique_lock lock(mutex);
    ++experimentTick;
    std::erase_if(experimentArms, [](auto const& entry) { return experimentTick >= entry.second.budget.until; });
    if (historyLevel != &level) { targetHistory.clear(); historyLevel = &level; }
    // Snapshot this PRE checkpoint before damage can move/kill a target; keep
    // the PRIOR checkpoint available until all bullets have been tested.
    gun::DisplacementHistory::Samples positions;
    auto sample = [&](Actor& actor) {
        if (positions.size() < gun::DisplacementHistory::Limit
            && (actor.hasCategory(ActorCategory::Mob) || actor.getTypeName() == "tacz:target_minecart")
            && actor.isAlive() && !actor.isDead())
            positions.emplace(actor.getOrCreateUniqueID().rawID,
                gun::DisplacementHistory::Position{toGlm(actor.getPosition()), actor.getDimensionId()});
    };
    level.forEachPlayer([&](Player& player) { sample(player); return true; });
    for (auto const& entity : level.getEntities()) if (auto actor = entity.tryUnwrap()) sample(*actor);
    for (auto it = bullets.begin(); it != bullets.end();) {
        sendVisual(level,*it); // pre-movement velocity, as Java's particle/pose tick
        auto previous=it->motion.pos;
        std::string reason;
        bool alive = tick(level, *it, reason, pending, pendingBlockHits);
        if (it->experimentDiagnostic) experimentLog(*it, level.fetchEntity(it->entity, true), alive);
        if (alive) {
            ++it;
            continue;
        }
        logger().info(
            "[bullet #{}] {} after {} ticks, {:.1f} blocks from the muzzle",
            it->serial,
            reason,
            it->motion.age,
            glm::length(it->motion.pos - it->origin)
        );
        sendRemoval(level, *it,it->motion.pos!=previous);
        it = bullets.erase(it);
    }
    // Whole-map replacement drops despawned actors at the next checkpoint;
    // getOrCreateUniqueID avoids sharing the unassigned legacy sentinel (-1).
    gun::DisplacementHistory explosionHistory;
    bool const hasExplosiveBlockHit = std::ranges::any_of(
        pendingBlockHits, [](PendingBlockHit const& hit) { return hit.bullet.explosive; }
    );
    if (gun::blockhit::needsExplosionHistory(!pending.empty(), hasExplosiveBlockHit)) {
        explosionHistory = targetHistory;
    }
    targetHistory.sample(std::move(positions));
    lock.unlock();
    // Native explosions, vanilla block projectile callbacks, and their damage/block/plugin
    // callbacks may re-enter fire or shooter state. Only values/IDs cross this boundary;
    // no bullet mutex held.
    for (auto& request:pending) {
        auto& b=request.bullet;
        auto* actor=level.fetchEntity(b.entity,false);
        if (!actor || actor->getDimensionId()!=b.dimension) continue;
        placeBullet(*actor,b,true);
        auto* shooter=level.fetchEntity(b.shooter,false);
        if (auto* target=level.fetchEntity(request.target,false);target && target->getDimensionId()==b.dimension)
            hitEntity(b,*actor,shooter,{target,b.motion.pos,0,request.headshot});
        explodeAmmo(level,{b.entity,b.shooter,request.target,b.dimension,b.motion.pos,b.explosion},explosionHistory);
    }
    dispatchBlockHits(level, pendingBlockHits, explosionHistory);
}

} // namespace

std::string experimentStatus() {
    std::lock_guard lock(mutex);
    return fmt::format("server sync=every5 moveMode={} speedScale={} active={}",debug::bulletMoveMode.load(),
        debug::bulletSpeedScale.load(),bullets.size());
}
void resetTracer(Player& player) {
    std::lock_guard lock(tracerMutex);
    tracerCounts.erase(player.getOrCreateUniqueID().rawID);
}
void armDiagnostic(Player& player, unsigned count) {
    std::lock_guard lock(mutex);
    for (auto& b : bullets) if (b.shooter == player.getOrCreateUniqueID()) experimentSummary(b,"rearm");
    experimentArms[player.getOrCreateUniqueID().rawID].budget.arm(count, experimentTick);
}

RoundAim roundAim(Player& shooter) {
    // Resolve afresh per round, not once per trigger/task. Raw auth input has
    // already arrived but Bedrock has not necessarily applied its queued motion.
    auto input = hitinput::snapshot(shooter);
    auto rotation = shooter.getRotation();
    double eyeHeight = gun::javaEyeHeight(shooter.isSneaking(), shooter.isSwimming(), shooter.isGliding(), shooter.isCrawling());
    auto cycleRotation = input.awaitingTeleportAck || !input.latest ? glm::dvec2{rotation.x, rotation.z} : input.latest->rot;
    return {input, gun::roundAim(input, toGlm(shooter.getFeetPos()), {rotation.x, rotation.z}, eyeHeight), cycleRotation};
}

void fire(Player& shooter,pack::ResourceId const& gunId, pack::GunData const& gun, std::optional<pack::FireMode> mode,
    gun::RoundInaccuracy const& inaccuracy, RoundAim const& round,
    gun::CycleSpread const* scriptedSpread) {
    static std::mt19937 rng{std::random_device{}()};
    auto   origin    = round.aim.origin;
    auto   direction = round.aim.direction;
    // The shooter's AttachmentCacheProperty: the installed attachments' modifiers on speed, damage, pierce and knockback.
    auto const serverCfg = config::serverConfig();
    gun::DamageConfig const damageCfg{
        static_cast<float>(serverCfg.damageBaseMultiplier),
        static_cast<float>(serverCfg.headShotBaseMultiplier),
        static_cast<float>(serverCfg.armorIgnoreBaseMultiplier)
    };
    auto held = nbt::readGun(shooter.getSelectedItem());
    auto const& packs = TaczMod::getInstance().gunPacks();
    auto const installed = held ? held->attachments : gun::InstalledAttachments{};
    auto shot = pack::attachmentShot(packs, gun, installed, mode, damageCfg);
    double speed     = shot.speedPerTick * debug::bulletSpeedScale.load()
                     * (serverCfg.globalBulletSpeedModifier / static_cast<double>(gun::GlobalBulletSpeedModifier));
    auto   damage    = shot.damage;
    int    pellets   = pack::attachmentBulletAmount(packs, gun, installed);
    auto const ignite = pack::attachmentIgnite(packs, gun, installed);
    auto const attExplosion = pack::attachmentExplosion(packs, gun, installed);
    // Step 1 decision: zero, not the uncalled full-Bedrock-motion adapter above.
    auto inherited = gun::pendingShooterInheritance();

    for (int i = 0; i < pellets; ++i) {
        if (scriptedSpread && i >= static_cast<int>(scriptedSpread->offsets.size())) break;
        auto offset = scriptedSpread ? scriptedSpread->offsets[i] : std::nullopt;
        auto custom = offset ? gun::scriptedSpreadDirection(round.rotation, *offset) : std::nullopt;
        if (offset && !custom) break;
        bool tracer=false;
        if (gun.bullet.tracerCountInterval>=0) {
            std::lock_guard lock(tracerMutex);
            tracer=gun::tracer::next(tracerCounts[shooter.getOrCreateUniqueID().rawID],gun.bullet.tracerCountInterval);
        }
        auto velocity = custom ? *custom * speed + inherited
            : gun::spreadVelocity(direction, speed, inaccuracy.value, rng) + inherited;
        auto motion   = gun::BulletMotion::launchWithVelocity(gun.bullet, origin, velocity);
        ActorUniqueID id{};
        Actor*        actor = CommandUtils::spawnEntityAt(
            shooter.getDimensionBlockSource(),
            toVec3(origin),
            ActorDefinitionIdentifier("tacz:bullet"),
            id,
            &shooter
        );
        if (!actor) {
            logger().warn("Cannot spawn tacz:bullet; is the TACZ behavior pack loaded?");
            return;
        }
        actor->setOwner(shooter.getOrCreateUniqueID());
        place(*actor, motion);

        std::lock_guard lock(mutex);
        Bullet b;
        b.entity        = actor->getOrCreateUniqueID();
        b.shooter       = shooter.getOrCreateUniqueID();
        b.tracer        = tracer;
        b.tracerSize    = gun.bullet.tracerSize;
        // One observation per cycle after its first projectile exists; reuse UID.
        if (i == 0) tacz::server::shooter::diagnosticShot(b.shooter.rawID);
        b.motion        = motion;
        b.origin        = origin;
        b.damage        = damage;
        b.pierce        = shot.pierce;
        b.knockback     = shot.knockback;
        b.igniteEntity  = ignite.entity && serverCfg.igniteEntity;
        b.igniteBlock   = ignite.block && serverCfg.igniteBlock;
        b.igniteSeconds = gun.bullet.igniteEntityTime;
        b.serial        = nextSerial++;
        b.gunId         = gunId;
        b.ammoId=gun.ammoId ? gun.ammoId->toString() : "";
        if (held && held->displayId)
            b.displayId=held->displayId->toString();
        b.explosive=attExplosion.has_value();
        if (b.explosive) {
            b.explosion=*attExplosion;
            b.explosion.damage = std::max(0.0f, b.explosion.damage * damageCfg.damageBase);
            b.explosion.radius = std::max(0.0f, b.explosion.radius);
            b.explosionDelay=gun::explosion::delayTicks(b.explosion.delay);
            b.pierce=1;
        }
        b.runtime       = actor->getRuntimeID().rawID;
        b.dimension     = actor->getDimensionId();
        b.placements    = 1;
        if (auto arm = experimentArms.find(b.shooter.rawID); arm != experimentArms.end())
            b.experimentDiagnostic = arm->second.budget.take(experimentTick);
        gun::bullet::Message spawn;
        spawn.serial = b.serial; spawn.runtime = b.runtime; spawn.unique = b.entity.rawID;
        spawn.dimension = b.dimension; spawn.motion = motion;
        shooter.getLevel().forEachPlayer([&](Player& viewer) {
            if (viewer.getDimensionId() == actor->getDimensionId()
                && glm::length(toGlm(viewer.getPosition()) - motion.pos) <= 80.0) {
                b.viewers.push_back(viewer.getOrCreateUniqueID());
                net::BulletPacket{spawn}.sendTo(viewer);
            }
            return true;
        });
        if (b.experimentDiagnostic)
            logger().info("[bullet-exp-server] serial={} age=0 phase=spawn runtime={} placed=true viewers={} sim=({:.6f},{:.6f},{:.6f})",
                b.serial,b.runtime,b.viewers.size(),motion.pos.x,motion.pos.y,motion.pos.z);
        bullets.push_back(std::move(b));
        sendVisual(shooter.getLevel(),bullets.back());
        logger().info(
            "[bullet #{}] fired at {:.2f} blocks/tick (x{:.2f}), inaccuracy {:.2f}, life {} ticks, damage {:.1f} at the muzzle",
            bullets.back().serial,
            glm::length(motion.vel),
            debug::bulletSpeedScale.load(),
            inaccuracy.value,
            motion.life,
            damage.atDistance(0)
        );
    }
}

void reloadHeadshotConfig() {
    std::vector<std::string> entries;
    size_t                   parsedCount = 0;
    {
        std::lock_guard lock(headshotMutex);
        entries     = loadHeadshotConfigLocked();
        parsedCount = headshotCustomBoxes.size();
    }
    logger().info("[headshot-config] loaded {} HeadShotAABB entry/entries ({} valid)", entries.size(), parsedCount);
    if (auto level = ll::service::getLevel()) {
        level->forEachPlayer([&entries](Player& player) {
            if (!player.isClientSide()) {
                net::HeadshotConfigPacket{entries}.sendTo(player);
            }
            return true;
        });
    }
}

void enable() {
    reloadHeadshotConfig();
    auto& bus    = ll::event::EventBus::getInstance();
    listeners[0] = bus.emplaceListener<ll::event::ServerLevelTickEvent>([](ll::event::ServerLevelTickEvent& event) {
        tickAll(event.level());
        blocks::tick(event.level());
    });
    // The world is going away: its entities, and with them our handles, are no longer valid.
    listeners[1] = bus.emplaceListener<ll::event::ServerStoppingEvent>([](ll::event::ServerStoppingEvent&) {
        std::lock_guard lock(mutex);
        for (auto& b : bullets) experimentSummary(b,"server-stop");
        bullets.clear();
        { std::lock_guard tracerLock(tracerMutex); tracerCounts.clear(); }
        experimentArms.clear();
        targetHistory.clear(); historyLevel = nullptr;
    });
    listeners[2] = bus.emplaceListener<ll::event::PlayerJoinEvent>([](ll::event::PlayerJoinEvent& event) {
        auto& player = event.self();
        if (player.isClientSide()) return;
        net::HeadshotConfigPacket{snapshotHeadshotEntries()}.sendTo(player);
    });
}

void disable() {
    auto& bus = ll::event::EventBus::getInstance();
    for (auto& listener : listeners) {
        if (listener) bus.removeListener(listener);
        listener = nullptr;
    }
    std::lock_guard lock(mutex);
    for (auto& b : bullets) experimentSummary(b,"disable");
    bullets.clear();
    { std::lock_guard tracerLock(tracerMutex); tracerCounts.clear(); }
    experimentArms.clear();
    targetHistory.clear(); historyLevel = nullptr;
}

} // namespace tacz::server::bullet
