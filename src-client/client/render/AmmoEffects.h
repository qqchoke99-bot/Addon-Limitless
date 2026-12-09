#pragma once
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <glm/glm.hpp>
#include "mc/comprehensive/ParticleType.h"
class Actor;
class BaseActorRenderContext;
class Block;
class BlockPos;
class ClientLevel;
class Level;
class LevelRendererPlayer;
namespace tacz::client::ammo {
struct HitParticleSpec {
    glm::dvec3               position{};
    glm::dvec3               velocity{}; // Java blocks/tick (multiplied by 20 for Bedrock blocks/sec)
    std::optional<int>       lifetimeTicks;
    std::optional<glm::vec3> color;
    std::optional<float>     scale;
};
size_t spawnTerrainHitParticles(Level& level, BlockPos const& blockPos, Block const& block, std::span<HitParticleSpec const> specs);
bool   spawnStandardHitParticle(Level& level, ParticleType type, HitParticleSpec const& spec, int data = 0);
void enable();
void disable();
void clear();
void beginTick(ClientLevel&);
void endTick(ClientLevel&);
void driverArrived(uint64_t serial,uint64_t runtime,int64_t unique,int age);
void beforeDrive(uint64_t serial,uint64_t runtime,int64_t unique,Actor*,glm::dvec3 position,glm::dvec3 velocity,int age,bool firstAllowed=true);
void afterDrive(uint64_t serial,uint64_t runtime,int64_t unique,glm::dvec3 previous,glm::dvec3 position,glm::dvec3 velocity,int age);
enum class FirstCancel { Correction, Removed, Expired };
void cancelFirst(uint64_t serial,uint64_t runtime,int64_t unique,FirstCancel);
void draw(LevelRendererPlayer&,BaseActorRenderContext&);
}
