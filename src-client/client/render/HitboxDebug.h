#pragma once

class BaseActorRenderContext;
class LevelRendererPlayer;

namespace tacz::client::hitboxdebug {

void enable();
void disable();
void clear();
void tick();
void draw(LevelRendererPlayer&, BaseActorRenderContext&);
bool lamiumItemDetailsEnabled();

} // namespace tacz::client::hitboxdebug
