// Compile-time regression checks against the actual packet types in both mod targets.
// Keep SDK-dependent headers out of the game-independent tacz-tests executable.
#include "net/AmmoStoragePackets.h"
#include "net/AmmoVisualPacket.h"
#include "net/BulletDebugHitPacket.h"
#include "net/BulletHolePacket.h"
#include "net/BulletPacket.h"
#include "net/GunPackets.h"
#include "net/ChargeInputPacket.h"
#include "net/CrawlConfigPacket.h"
#include "net/CrawlIntentPacket.h"
#include "net/HeadshotConfigPacket.h"
#include "net/HitFeedbackPacket.h"
#include "net/HudToastPacket.h"
#include "net/ReloadGunPacksPacket.h"
#include "net/UnloadPackets.h"
#include "net/MeleePackets.h"
#include "net/RefitPackets.h"
#include "net/WorkbenchPackets.h"

namespace tacz::net {
using ll::network::PacketSide;

static_assert(AimPacket::Side == PacketSide::Server && !AimPacket::Optional);
static_assert(ShootSprintPacket::Side == PacketSide::Server && !ShootSprintPacket::Optional);
static_assert(DrawPacket::Side == PacketSide::Server && !DrawPacket::Optional);
static_assert(ShootPacket::Side == PacketSide::Server && !ShootPacket::Optional);
static_assert(ChargeInputPacket::Side == PacketSide::Server && !ChargeInputPacket::Optional);
static_assert(CrawlConfigPacket::Side == PacketSide::Client && !CrawlConfigPacket::Optional);
static_assert(CrawlIntentPacket::Side == PacketSide::Server && CrawlIntentPacket::Optional);
static_assert(FireSelectPacket::Side == PacketSide::Server && !FireSelectPacket::Optional);
static_assert(BoltPacket::Side == PacketSide::Server && !BoltPacket::Optional);
static_assert(ReloadPacket::Side == PacketSide::Server && !ReloadPacket::Optional);
static_assert(CancelReloadPacket::Side == PacketSide::Server && !CancelReloadPacket::Optional);
static_assert(ZoomPacket::Side == PacketSide::Server && !ZoomPacket::Optional);
static_assert(ServerConfigSyncPacket::Side == PacketSide::Client && !ServerConfigSyncPacket::Optional);
static_assert(ServerConfigSyncPacket::PacketVersion == 2);
static_assert(ServerConfigUpdatePacket::Side == PacketSide::Server && ServerConfigUpdatePacket::Optional);
static_assert(ServerConfigUpdatePacket::PacketVersion == 1);
static_assert(SyncedShooterDataPacket::Side == PacketSide::Client && !SyncedShooterDataPacket::Optional);
static_assert(SyncedShooterDataPacket::PacketVersion == gun::sync::ProtocolRevision);
static_assert(ServerSoundPacket::Side == PacketSide::Client && !ServerSoundPacket::Optional);
static_assert(ServerSoundPacket::PacketVersion == 1);
static_assert(RequestShooterSyncPacket::Side == PacketSide::Server && !RequestShooterSyncPacket::Optional);
static_assert(RequestShooterSyncPacket::PacketVersion == 1);
static_assert(BulletPacket::Side == PacketSide::Client && !BulletPacket::Optional);
static_assert(BulletPlacementPacket::Side == PacketSide::Client && !BulletPlacementPacket::Optional);
static_assert(BulletHolePacket::Side == PacketSide::Client && !BulletHolePacket::Optional);
static_assert(AmmoVisualPacket::Side == PacketSide::Client && !AmmoVisualPacket::Optional);
static_assert(BulletDebugHitPacket::Side == PacketSide::Client && BulletDebugHitPacket::Optional);
static_assert(HeadshotConfigPacket::Side == PacketSide::Client && HeadshotConfigPacket::Optional);
static_assert(HitFeedbackPacket::Side == PacketSide::Client && !HitFeedbackPacket::Optional);
static_assert(HitFeedbackPacket::PacketVersion == 2);
static_assert(ReloadGunPacksPacket::Side == PacketSide::Client && ReloadGunPacksPacket::Optional);
static_assert(UnloadRequestPacket::Side == PacketSide::Server && UnloadRequestPacket::Optional);
static_assert(UnloadResultPacket::Side == PacketSide::Client && UnloadResultPacket::Optional);
static_assert(UnloadRequestPacket::PacketVersion == gun::unload::Revision && gun::unload::Revision == 2);
static_assert(UnloadResultPacket::PacketVersion == UnloadRequestPacket::PacketVersion);
static_assert(gun::sync::ProtocolRevision == 5); // explicit authority-scope schema
static_assert(RefitRequestPacket::Side == PacketSide::Server && RefitRequestPacket::Optional);
static_assert(RefitResultPacket::Side == PacketSide::Client && RefitResultPacket::Optional);
static_assert(RefitRequestPacket::PacketVersion == gun::refit::Revision && gun::refit::Revision == 3);
static_assert(RefitResultPacket::PacketVersion == RefitRequestPacket::PacketVersion);
static_assert(MeleeRequestPacket::Side == PacketSide::Server && MeleeRequestPacket::Optional);
static_assert(MeleeActionPacket::Side == PacketSide::Client && MeleeActionPacket::Optional);
static_assert(MeleeRequestPacket::PacketVersion == gun::melee::Revision && gun::melee::Revision == 1);
static_assert(MeleeActionPacket::PacketVersion == MeleeRequestPacket::PacketVersion);
static_assert(WorkbenchOpenPacket::Side == PacketSide::Client && WorkbenchOpenPacket::Optional);
static_assert(WorkbenchCraftRequestPacket::Side == PacketSide::Server && WorkbenchCraftRequestPacket::Optional);
static_assert(WorkbenchCraftResultPacket::Side == PacketSide::Client && WorkbenchCraftResultPacket::Optional);
static_assert(WorkbenchOpenPacket::PacketVersion == gun::workbench::ProtocolRevision && gun::workbench::ProtocolRevision == 1);
static_assert(WorkbenchCraftRequestPacket::PacketVersion == WorkbenchOpenPacket::PacketVersion);
static_assert(WorkbenchCraftResultPacket::PacketVersion == WorkbenchOpenPacket::PacketVersion);
static_assert(AmmoStorageOpenPacket::Side == PacketSide::Client && !AmmoStorageOpenPacket::Optional);
static_assert(AmmoStorageContentsPacket::Side == PacketSide::Client && !AmmoStorageContentsPacket::Optional);
static_assert(AmmoStorageClickPacket::Side == PacketSide::Server && !AmmoStorageClickPacket::Optional);
static_assert(AmmoStorageClosePacket::Side == PacketSide::Server && !AmmoStorageClosePacket::Optional);
static_assert(AmmoStorageInteractPacket::Side == PacketSide::Server && !AmmoStorageInteractPacket::Optional);
static_assert(AmmoStorageOpenPacket::PacketVersion == ammo_storage_detail::ProtocolRevision && ammo_storage_detail::ProtocolRevision == 2);
static_assert(AmmoStorageContentsPacket::PacketVersion == AmmoStorageOpenPacket::PacketVersion);
static_assert(AmmoStorageClickPacket::PacketVersion == AmmoStorageOpenPacket::PacketVersion);
static_assert(AmmoStorageClosePacket::PacketVersion == AmmoStorageOpenPacket::PacketVersion);
static_assert(AmmoStorageInteractPacket::PacketVersion == AmmoStorageOpenPacket::PacketVersion);
static_assert(AmmoBoxSlotActionPacket::Side == PacketSide::Server && !AmmoBoxSlotActionPacket::Optional);
static_assert(AmmoBoxSlotActionPacket::PacketVersion == 2);
static_assert(DisplaySlotRemovePacket::Side == PacketSide::Server && !DisplaySlotRemovePacket::Optional);
static_assert(DisplaySlotRemovePacket::PacketVersion == 1);
static_assert(HudToastPacket::Side == PacketSide::Client && !HudToastPacket::Optional);
static_assert(HudToastPacket::PacketVersion == 1);
} // namespace tacz::net
