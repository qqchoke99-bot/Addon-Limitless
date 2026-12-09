#include "client/ui/ModalScene.h"

#include <atomic>
#include <mutex>
#include <utility>

#include "ll/api/io/Logger.h"
#include "ll/api/memory/Hook.h"
#include "mc/client/game/IClientInstance.h"
#include "mc/client/gui/screens/SceneFactory.h"
#include "mc/client/gui/screens/UIScene.h"
#include "mc/client/gui/screens/interfaces/ISceneStack.h"

#include "mod/TaczMod.h"

class FrameRenderObject;
class ScreenContext;

namespace tacz::client::modal {
namespace {

auto& logger() { return TaczMod::getInstance().getSelf().getLogger(); }

std::recursive_mutex           mutex;
std::shared_ptr<AbstractScene> activeScene;
std::shared_ptr<AbstractScene> retiredScene;
Callbacks                      activeCallbacks;

bool                   hookBehind   = false;
bool                   hookExit     = false;
bool                   hookEntrance = false;
bool                   hookRender   = false;
int                    hookCodes[4] = {-1, -1, -1, -1};
std::atomic<bool>      hooksReady{false};
thread_local ScreenView* modalRenderView = nullptr;

LL_TYPE_INSTANCE_HOOK(ModalSceneRender, ll::memory::HookPriority::Normal, UIScene, &UIScene::$render, void, ScreenContext& context, FrameRenderObject const& object) {
    struct RestoreView {
        ScreenView* previous;
        ~RestoreView() { modalRenderView = previous; }
    } restore{modalRenderView};
    {
        std::lock_guard lock(mutex);
        modalRenderView = (activeScene.get() == reinterpret_cast<AbstractScene*>(this)) ? mScreenView.get() : nullptr;
    }
    origin(context, object);
}

LL_TYPE_INSTANCE_HOOK(ModalWorldBehind, ll::memory::HookPriority::Normal, UIScene, &UIScene::$renderGameBehind, bool) {
    std::lock_guard lock(mutex);
    if (activeScene.get() == reinterpret_cast<AbstractScene*>(this)) return true;
    return origin();
}

LL_TYPE_INSTANCE_HOOK(
    ModalSceneExit,
    ll::memory::HookPriority::Normal,
    UIScene,
    &UIScene::$onScreenExit,
    void,
    bool                           isPopping,
    bool                           doScreenTransitions,
    std::shared_ptr<AbstractScene> pushedScene
) {
    bool owned = false;
    {
        std::lock_guard lock(mutex);
        owned = activeScene.get() == reinterpret_cast<AbstractScene*>(this);
    }
    origin(isPopping, owned ? false : doScreenTransitions, std::move(pushedScene));
    if (owned && isPopping) {
        std::function<void()> onPopped;
        {
            std::lock_guard lock(mutex);
            if (activeScene.get() == reinterpret_cast<AbstractScene*>(this)) {
                onPopped        = std::move(activeCallbacks.onPopped);
                activeCallbacks = {};
                retiredScene    = std::move(activeScene);
            }
        }
        if (onPopped) onPopped();
    }
}

LL_TYPE_INSTANCE_HOOK(
    ModalSceneEntrance,
    ll::memory::HookPriority::Normal,
    UIScene,
    &UIScene::$onScreenEntrance,
    void,
    bool isRevisiting,
    bool doScreenTransitions
) {
    bool owned = false;
    {
        std::lock_guard lock(mutex);
        owned = activeScene.get() == reinterpret_cast<AbstractScene*>(this);
    }
    origin(isRevisiting, owned ? false : doScreenTransitions);
}

} // namespace

Bedrock::NotNullNonOwnerPtr<ISceneStack> sceneStack(IClientInstance& client) {
    return client.getSceneFactory().mUseClientInstanceStack ? client.getClientSceneStack() : client.getMainSceneStack();
}

void enable() {
    std::lock_guard lock(mutex);
    if (hookBehind || hookExit || hookEntrance || hookRender) return;
    int code = -1;
    try { code = ModalWorldBehind::hook(); } catch (...) { code = -1; }
    hookCodes[0] = code;
    hookBehind   = code == 0;

    code = -1;
    try { code = ModalSceneExit::hook(); } catch (...) { code = -1; }
    hookCodes[1] = code;
    hookExit     = code == 0;

    code = -1;
    try { code = ModalSceneEntrance::hook(); } catch (...) { code = -1; }
    hookCodes[2] = code;
    hookEntrance = code == 0;

    code = -1;
    try { code = ModalSceneRender::hook(); } catch (...) { code = -1; }
    hookCodes[3] = code;
    hookRender   = code == 0;

    hooksReady = hookBehind && hookExit && hookEntrance && hookRender;
    logger().info(
        "[modal] hooks renderGameBehind={} code={} onScreenExit={} code={} onScreenEntrance={} code={} render={} code={}",
        hookBehind,
        hookCodes[0],
        hookExit,
        hookCodes[1],
        hookEntrance,
        hookCodes[2],
        hookRender,
        hookCodes[3]
    );
}

void disable() {
    std::lock_guard lock(mutex);
    if (hookRender) ModalSceneRender::unhook();
    if (hookBehind) ModalWorldBehind::unhook();
    if (hookExit) ModalSceneExit::unhook();
    if (hookEntrance) ModalSceneEntrance::unhook();
    hookBehind = hookExit = hookEntrance = hookRender = false;
    hooksReady                                        = false;
    activeCallbacks                                   = {};
    activeScene.reset();
    retiredScene.reset();
}

bool ready() { return hooksReady.load(); }

bool isOpen() {
    std::lock_guard lock(mutex);
    return activeScene != nullptr;
}

bool isActive(AbstractScene const* scene) {
    if (!scene) return false;
    std::lock_guard lock(mutex);
    return activeScene.get() == scene;
}

bool isTop(IClientInstance& client, AbstractScene const* scene) {
    if (!scene) return false;
    std::lock_guard lock(mutex);
    if (activeScene.get() != scene) return false;
    return sceneStack(client)->getTopScene() == scene;
}

bool isRenderingModalView(ScreenView const& view) {
    return modalRenderView == &view;
}

std::shared_ptr<AbstractScene> open(IClientInstance& client, Callbacks callbacks) {
    std::shared_ptr<AbstractScene> created;
    {
        std::lock_guard lock(mutex);
        if (!hooksReady || activeScene) return nullptr;
        created = client.getSceneFactory().createCommonDialogInfoScreen("TACZ", "");
        if (!created) return nullptr;
        activeScene     = created;
        activeCallbacks = std::move(callbacks);
    }
    sceneStack(client)->pushScreen(created, false);
    return created;
}

void scheduleClose(IClientInstance& client, AbstractScene const* scene) {
    if (!isTop(client, scene)) return;
    sceneStack(client)->schedulePopScreen(1);
}

void clear(AbstractScene const* expected) {
    std::lock_guard lock(mutex);
    if (expected && activeScene.get() != expected) return;
    activeCallbacks = {};
    activeScene.reset();
}

} // namespace tacz::client::modal
