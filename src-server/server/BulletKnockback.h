#pragma once
#include <glm/glm.hpp>
class Actor;
namespace tacz::server {
// Uses the victim's runtime ID and processed input tick for owner notification.
void sendBulletMotion(Actor& target, glm::dvec3 velocity);
}
