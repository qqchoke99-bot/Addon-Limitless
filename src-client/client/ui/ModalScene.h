#pragma once

#include <functional>
#include <memory>

#include "mc/deps/core/utility/NonOwnerPointer.h"

class AbstractScene;
class IClientInstance;
class ISceneStack;
class ScreenView;

namespace tacz::client::modal {

struct Callbacks {
    // Invoked after origin() inside UIScene::$onScreenExit when the active modal is popped.
    // Called without ModalScene's internal mutex held so screens can safely lock their own state.
    std::function<void()> onPopped;
};

void enable();
void disable();
bool ready();

bool isOpen();
bool isActive(AbstractScene const* scene);
bool isTop(IClientInstance& client, AbstractScene const* scene);
bool isRenderingModalView(ScreenView const& view);

Bedrock::NotNullNonOwnerPtr<ISceneStack> sceneStack(IClientInstance& client);

// Pushes a new transparent modal scene if hooks are ready and no other modal is open (mutually exclusive).
std::shared_ptr<AbstractScene> open(IClientInstance& client, Callbacks callbacks);

// Schedules popping `scene` if it is currently active and on top of `client`'s scene stack.
void scheduleClose(IClientInstance& client, AbstractScene const* scene);

// Releases modal ownership without popping (e.g. on ClientExitLevelEvent or teardown).
// If `expected` is non-null, clears only when `expected` is the currently active scene.
void clear(AbstractScene const* expected = nullptr);

} // namespace tacz::client::modal
