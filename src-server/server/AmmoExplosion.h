#pragma once

#include <glm/glm.hpp>

#include "gun/HitInput.h"
#include "mc/legacy/ActorUniqueID.h"
#include "pack/GunData.h"

class Level;

namespace tacz::server {
// Own only values/IDs across the bullet lock boundary. Resolve actors again on the
// same server tick, and leave the bullet alive until native callbacks have finished.
struct AmmoExplosion {
    ActorUniqueID bullet, shooter, directTarget;
    int dimension;
    glm::dvec3 position;
    pack::ExplosionData data;
};
void explodeAmmo(Level&, AmmoExplosion const&, gun::DisplacementHistory const&);
} // namespace tacz::server
