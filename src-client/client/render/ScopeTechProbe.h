#pragma once

class BaseActorRenderContext;

namespace tacz::client::scopeprobe {

void enable();
void disable();
void releaseWorld();
void onLightingMode(int lighting); // 0=Normal, 1=RTX, 2=Deferred
void onRenderFrameState(int lighting, bool arkeActive, bool adsActive);
void drawFirstPersonStencilTest(BaseActorRenderContext& context, int lighting);

} // namespace tacz::client::scopeprobe
