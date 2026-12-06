#include "client/render/CollabPainting.h"

#include <atomic>
#include <type_traits>

#include "ll/api/memory/Hook.h"
#include "mc/world/actor/Motif.h"
#include "mc/world/actor/Painting.h"
#include "mod/TaczMod.h"
#include "model/CollabPainting.h"
#include "server/CollabPainting.h"

namespace tacz::client::collabpainting {
namespace {

auto& logger() { return TaczMod::getInstance().getSelf().getLogger(); }

std::atomic<bool> loggedClientInit{false};

using ClientInitFn = void (Painting::*)(int, std::string const&);
static_assert(std::is_same_v<decltype(&Painting::clientInitialize), ClientInitFn>);

LL_TYPE_INSTANCE_HOOK(
    PaintingClientInitHook,
    ll::memory::HookPriority::Normal,
    Painting,
    &Painting::clientInitialize,
    void,
    int                dir,
    std::string const& motifName
) {
    server::collabpainting::ensureBloodStrikeMotifRegistered();
    origin(dir, motifName);
    if (model::painting::isBloodStrikeMotif(motifName) && !loggedClientInit.exchange(true)) {
        Motif const* m = this->mMotif;
        logger().info(
            "[collab-painting] clientInitialize motifName='{}' resolved='{}' size={}x{}",
            motifName,
            m ? m->mName.get() : "<null>",
            m ? m->mWidth : 0,
            m ? m->mHeight : 0
        );
    }
}

bool clientInitHooked = false;

} // namespace

void enable() {
    server::collabpainting::ensureBloodStrikeMotifRegistered();
    clientInitHooked = PaintingClientInitHook::hook() == 0;
    logger().info("[collab-painting] client hook clientInitialize={}", clientInitHooked);
}

void disable() {
    if (clientInitHooked) PaintingClientInitHook::unhook(), clientInitHooked = false;
}

} // namespace tacz::client::collabpainting
