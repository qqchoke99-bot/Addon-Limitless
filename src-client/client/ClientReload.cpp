#include "client/ClientReload.h"

#include <atomic>
#include <chrono>

#include <fmt/format.h>

#include "ll/api/io/Logger.h"
#include "ll/api/network/packet/Packet.h"
#include "ll/api/service/Bedrock.h"
#include "ll/api/thread/ClientThreadExecutor.h"
#include "mc/client/game/ClientInstance.h"

#include "client/animation/GunAnimation.h"
#include "client/gameplay/ClientRecoil.h"
#include "client/gameplay/ClientShooter.h"
#include "client/render/BulletHoles.h"
#include "client/render/GunRenderer.h"
#include "client/render/RuntimeParticles.h"
#include "client/render/TaczBlockRenderer.h"
#include "client/render/WorkbenchRenderer.h"
#include "client/sound/GunSound.h"
#include "client/ui/GunHud.h"
#include "client/ui/GunSmithTableScreen.h"
#include "client/ui/RefitScreen.h"
#include "mod/TaczMod.h"
#include "nbt/PackItem.h"
#include "net/ReloadGunPacksPacket.h"
#include "server/CreativeCatalog.h"

namespace tacz::client::reload {
namespace {

std::atomic<uint64_t> localReloadSequence{0};

ll::io::Logger& logger() { return TaczMod::getInstance().getSelf().getLogger(); }

void invalidateCachesOnClientThread() {
    refit::onPackReload();
    workbench::onPackReload();
    anim::clear();
    sound::clear();
    holes::clear();
    render::onPackReload();
    render::releaseRuntimeParticles();
    workbenchrender::onPackReload();
    blockrender::onPackReload();
    hud::onPackReload();
    recoil::requestClear();
    if (auto client = ll::service::getClientInstance()) {
        server::creative::onGunPacksReloadedClient(*client);
    }
}

class ReloadGunPacksHandler final : public ll::network::PacketHandlerBase<ReloadGunPacksHandler, net::ReloadGunPacksPacket> {
public:
    void handlePacket(NetworkIdentifier const&, NetEventCallback&, ll::network::PacketSide, net::ReloadGunPacksPacket const& packet) const {
        if (packet.sequence != 0) {
            uint64_t expected = packet.sequence;
            if (localReloadSequence.compare_exchange_strong(expected, 0, std::memory_order_acq_rel)) {
                return; // Integrated host already reloaded in-process.
            }
        }
        auto const seq = packet.sequence;
        ll::thread::ClientThreadExecutor::getDefault().execute([seq] {
            if (!shooter::worldToken()) return;
            auto const start = std::chrono::steady_clock::now();
            TaczMod::getInstance().reloadGunPacks();
            nbt::onPackReload();
            invalidateCachesOnClientThread();
            auto const elapsedUs = std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - start
            ).count();
            auto packs = TaczMod::getInstance().gunPacksSnapshot();
            logger().info(
                "[reload] Client reloaded gun packs (seq={}) in {:.2f} ms ({} packs, {} guns, {} ammo, {} attachments)",
                seq,
                static_cast<double>(elapsedUs) / 1000.0,
                packs->packs().size(),
                packs->guns().size(),
                packs->ammos().size(),
                packs->attachments().size()
            );
        });
    }
};

} // namespace

void onPackReload() {
    ll::thread::ClientThreadExecutor::getDefault().execute([] {
        invalidateCachesOnClientThread();
    });
}

void markLocalSequence(uint64_t sequence) {
    localReloadSequence.store(sequence, std::memory_order_release);
}

void resetLocalSequence() {
    localReloadSequence.store(0, std::memory_order_release);
}

} // namespace tacz::client::reload
