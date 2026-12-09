#pragma once
#include <cstdint>
#include "model/CampfireTrail.h"
class IClientInstance;
class ParticleSystemInterface;
namespace ParticleSystem { class ParticleEmitterActual; }

namespace tacz::client::campfiretrail {
enum class Result { Submitted, Dropped, Native, Deadline };
model::campfiretrail::Route route(model::ammo::ParticleConfig const& config);
bool dropRemainingIfFull(unsigned remaining);
void rememberNativeAppend(int life);
Result submit(IClientInstance& client,ParticleSystemInterface* system,model::ammo::Candidate const& candidate,int life,unsigned routeSample=0);
Result submit(IClientInstance& client,ParticleSystemInterface* system,model::ammo::Candidate const& candidate,int life,unsigned routeSample,uint32_t reservedToken,int ageOffsetTicks,int64_t deadlineMs=0);
uint32_t reserveReplay(int life);
void cancelReserved(uint32_t token);
void initializeDiagnostics();
void tick(IClientInstance& client,uint64_t tick);
void clear();
void resourceReload(bool inProgress);
struct Capture { uint32_t token=0; unsigned sample=0; };
Capture capture(ParticleSystem::ParticleEmitterActual& emitter) noexcept;
void observed(uint32_t token,bool appended) noexcept;
} // namespace tacz::client::campfiretrail
