#include "mod/TaczMod.h"

#include "ll/api/mod/RegisterHelper.h"

#include "config/RuntimeConfig.h"

#include "server/BulletSystem.h"
#include "server/CollabPainting.h"
#include "server/CreativeCatalog.h"
#include "server/ServerProbe.h"
#include "server/Shooter.h"
#include "server/Refit.h"
#include "server/TaczBlocks.h"
#include "server/Workbench.h"
#include "server/HitInput.h"
#include "nbt/PackItem.h"
#include "nbt/StackLimitProbe.h"
#include "gun/MeleeProtocol.h"
#include "gun/AttachmentEffects.h"
#include "lua/ModifierScript.h"
#include "block/WorkbenchBlock.h"
#ifdef TACZ_CLIENT
#include "client/ClientProbe.h"
#include "client/BulletExperiment.h"
#include "client/gameplay/ClientShooter.h"
#include "client/render/BulletHoles.h"
#include "client/render/CollabPainting.h"
#include "client/render/GunRenderer.h"
#include "client/render/ScopeLensD3D12.h"
#include "client/render/ScopeTechProbe.h"
#include "client/render/TaczBlockRenderer.h"
#include "client/render/WorkbenchRenderer.h"
#include "client/render/SkinTextureSource.h"
#include "client/ui/AmmoStorageScreen.h"
#include "client/ui/GunHud.h"
#include "client/ui/GunSmithTableScreen.h"
#include "client/ui/ModalScene.h"
#include "client/ui/SettingsScreen.h"
#include "client/ui/RefitScreen.h"
#endif

namespace tacz {

TaczMod& TaczMod::getInstance() {
    static TaczMod instance;
    return instance;
}

TaczMod::TaczMod()
    : mSelf(*ll::mod::NativeMod::current()),
      mGunPacks(std::make_shared<pack::GunPackRegistry>()),
      mGunPacksRaw(mGunPacks.get()) {}

std::shared_ptr<pack::GunPackRegistry const> TaczMod::gunPacksSnapshot() const {
    std::lock_guard lock(mGunPacksMutex);
    return mGunPacks;
}

bool TaczMod::load() {
    gun::modifierScriptEval() = &lua::evalModifierScript;
    lua::setModifierScriptLog([this](std::string const& message) { getSelf().getLogger().warn("[modifier] {}", message); });
    auto const cfgDir = getSelf().getModDir() / "config";
    config::initializeServer(cfgDir);
#ifdef TACZ_CLIENT
    config::initializeClient(cfgDir);
    getSelf().getLogger().info("Loading TACZ {} (client)...", TACZ_VERSION);
    // Capture weak native skin identities before the dressing room / world initializes.
    // This observer never queries client/world services or uploads anything at the menu.
    client::render::enableSkinTextureSource();
    client::hud::load();
#else
    getSelf().getLogger().info("Loading TACZ {} (server)...", TACZ_VERSION);
#endif
    block::workbench::load();
    reloadGunPacks();
    server::creative::load();
    server::probe::load();
    return true;
}

void TaczMod::reloadGunPacks() {
    std::lock_guard reloadLock(mReloadMutex);
    auto& logger = getSelf().getLogger();
    // Build the fresh immutable registry completely off the reader/swap lock.
    auto next = std::make_shared<pack::GunPackRegistry>();
    next->loadFolder(
        gunPackDir(),
        [&](std::string const& msg) { logger.info("{}", msg); },
        [&](std::string const& msg) { logger.warn("{}", msg); }
    );
    {
        std::lock_guard lock(mGunPacksMutex);
        if (mGunPacks && mGunPacks->generation() > 0) {
            mRetiredPacks.push_back(std::move(mGunPacks));
        }
        mGunPacks = std::move(next);
        mGunPacksRaw.store(mGunPacks.get(), std::memory_order_release);
        // Invalidate captured melee source values atomically with the new registry.
        gun::melee::packEpoch.fetch_add(1, std::memory_order_acq_rel);
    }
}

bool TaczMod::enable() {
    getSelf().getLogger().debug("Enabling...");
    nbt::enablePackItems();
    nbt::enableStackLimitProbe();
    server::probe::enable();
    server::hitinput::enable();
    server::bullet::enable();
    server::shooter::enable();
    server::refit::enable();
    block::workbench::enable();
    server::workbench::enable();
    server::blocks::enable();
    server::collabpainting::enable();
#ifdef TACZ_CLIENT
    client::probe::enable();
    client::shooter::enable();
    client::bullet::enable();
    client::render::enable();
    client::scopelens::enable();
    client::scopeprobe::enable();
    client::collabpainting::enable();
    client::blockrender::enable();
    client::holes::enable();
    client::hud::enable();
    client::modal::enable();
    client::refit::enable();
    client::workbench::enable();
    client::ammostorage::enable();
    client::settings::enable();
#endif
    return true;
}

bool TaczMod::disable() {
    getSelf().getLogger().debug("Disabling...");
    nbt::disableStackLimitProbe();
    nbt::disablePackItems();
#ifdef TACZ_CLIENT
    client::settings::disable();
    client::ammostorage::disable();
    client::workbench::disable();
    client::refit::disable();
    client::modal::disable();
    client::hud::disable();
    client::holes::disable();
    client::blockrender::disable();
    client::collabpainting::disable();
    client::scopeprobe::disable();
    client::scopelens::disable();
    client::render::disable();
    client::shooter::disable();
    client::bullet::disable();
    client::probe::disable();
#endif
    server::collabpainting::disable();
    server::blocks::disable();
    server::workbench::disable();
    block::workbench::disable();
    server::refit::disable();
    server::shooter::disable();
    server::hitinput::disable();
    server::bullet::disable();
    server::probe::disable();
    server::creative::disable();
    return true;
}

bool TaczMod::unload() {
    getSelf().getLogger().debug("Unloading...");
#ifdef TACZ_CLIENT
    client::hud::disable();
    client::refit::disable();
    client::render::disableSkinTextureSource();
#endif
    server::probe::disable();
    server::creative::disable();
    block::workbench::disable();
    lua::setModifierScriptLog({});
    gun::modifierScriptEval() = nullptr;
    return true;
}

} // namespace tacz

LL_REGISTER_MOD(tacz::TaczMod, tacz::TaczMod::getInstance());
