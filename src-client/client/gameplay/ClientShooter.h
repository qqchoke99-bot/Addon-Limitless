#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include "gun/Reload.h"
#include "gun/InteractKey.h"
#include "pack/GunData.h"
#include "gun/HeatRules.h"
#include "pack/ResourceId.h"

class IClientInstance;
class Player;

// Client side of gun operation, after TACZ's ShootKey / LocalPlayerShoot / LocalPlayerFireSelect
// / LocalPlayerReload: while a gun is held, the left mouse button is the trigger (vanilla attack
// is suppressed), G switches the fire mode and R reloads. Holding the trigger fires at the
// gun's rate in AUTO (and in BURST with continuous_shoot); SEMI and BURST need a new press per
// pull. The client plays its own sounds right away (shoot, dry fire, fire select, and the reload
// animation's sound keyframes via the Lua animation controller) and tells the server, which
// decides and reports the reload state. H inspects the held gun.
namespace tacz::client::shooter {

// Zero outside ClientJoinLevelEvent..ClientExitLevelEvent; changes on every rejoin.
uint64_t worldToken();
bool ownsClient(IClientInstance const* client); // cached identity only, no native service access
bool inGameplay();
void configureUnloadKey(std::string const& text);
void configureMeleeKey(std::string const& text);
void configureCrawlKey(std::string const& text);
void configureInteract(gun::interact::InteractConfig const& cfg);
gun::interact::InteractConfig interactConfig();

struct InteractTarget {
    bool                              valid       = false;
    bool                              isWorkbench = false;
    gun::interact::InteractTargetKind kind        = gun::interact::InteractTargetKind::None;
};
InteractTarget currentInteractTarget();
void inputFocusLost();
bool tooltipShiftHeld(); // physical key state, foreground process + active world guarded
// The refit screen's S button: switches the held gun's fire mode at the next frame, like G but also while the
// screen is open. Refused (like Java fireSelect) while the state lock or a charge is active.
void requestFireSelect();
// The mode to display for a gun: the locally predicted one for a short while after a switch, else `actual`.
std::optional<pack::FireMode> displayedFireMode(pack::ResourceId const& gun, int slot, std::optional<pack::FireMode> actual);
void inventoryAction(Player const& player,int slot);
void carriedItemSent(IClientInstance const* client);

void enable();
void disable();

// Thread-safe projections of the local-player and remote-player synced views, reset at world end.
gun::ReloadStateType reloadState();
float syncedAimingProgress();
float syncedAimingProgress(uint64_t runtimeId);
bool syncedIsAiming();
gun::HeatState syncedHeat(pack::ResourceId const& gun, int slot, gun::HeatState fallback = {});

struct AnimationTiming {
    bool charging = false;
    float chargeProgress = 0, maxCharge = 0, chargeThreshold = 0;
    int64_t interval = 0;
    int64_t cooldown = 0;
    int64_t lastShootTimestamp = -1;
    int fireMode = 3;
};
// Client frame thread only; timestamps returned to scripts use system milliseconds, as TACZ.
AnimationTiming animationTiming();
void adjustShootInterval(int64_t delta);

} // namespace tacz::client::shooter
