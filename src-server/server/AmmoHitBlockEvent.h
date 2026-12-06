#pragma once
#include "ll/api/event/Cancellable.h"
#include "model/BulletHole.h"
class Actor;
class BlockSource;
namespace tacz::server {
class AmmoHitBlockEvent final:public ll::event::Cancellable<ll::event::Event> {
public:
    Actor& projectile;
    BlockSource& region;
    model::hole::Message const& impact;
    AmmoHitBlockEvent(Actor& actor,BlockSource& source,model::hole::Message const& hit)
        :projectile(actor),region(source),impact(hit) {}
};
}
