#pragma once

#include <optional>
#include <string>

#include "pack/GunData.h"
#include "gun/ShooterInaccuracy.h"
#include "gun/HitInput.h"
#include "gun/ScriptSpread.h"

class Player;

// Server-driven bullets: each shot spawns a tacz:bullet entity (behavior pack) that the mod
// simulates every server tick and places every five ticks (plus spawn/final endpoint).
// Per tick the authoritative path is ray-traced against
// blocks and entities; entity hits deal TACZ damage (distance falloff, headshot, armour
// ignore, pierce). Accepted damage sends hit/kill feedback to the shooter.
// Explosion ammo uses server damage/fuses and native effects. Not yet: player latency rewind.
namespace tacz::server::bullet {

void enable();
void disable();
void reloadHeadshotConfig();
std::string experimentStatus();
void armDiagnostic(Player& player, unsigned bullets);
// initialData/draw and entity lifecycle reset this entity's tracer sequence.
void resetTracer(Player& player);

struct RoundAim {
    gun::AuthInputRing input;
    gun::RoundAim aim;
    glm::dvec2 rotation{0}; // same snapshot as aim, shared by every scripted pellet
};
// Resolve once after heat, shared by recoil push, all pellets and diagnostics.
RoundAim roundAim(Player& shooter);

// Fires one round (bullet_amount pellets) from the shooter's eyes along their view direction,
// each pellet with TACZ's spread for `inaccuracy.value`.
// inaccuracy retains its preparation-time input/type/count for diagnostics; its
// movement is not resampled here or added to projectile velocity.
void fire(Player& shooter,pack::ResourceId const& gunId, pack::GunData const& gun, std::optional<pack::FireMode> mode,
    gun::RoundInaccuracy const& inaccuracy, RoundAim const& round,
    gun::CycleSpread const* scriptedSpread = nullptr);

} // namespace tacz::server::bullet
