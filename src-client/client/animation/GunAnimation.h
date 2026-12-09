#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "model/Animation.h"
#include "model/GunModelRules.h"
#include "model/ShellEjection.h"
#include "model/MuzzleFlash.h"
#include "pack/ResourceId.h"
#include "gun/NativeCrawl.h"
#include "gun/Melee.h"
#include "pack/AttachmentAssets.h"

// Client adapter for TACZ's Lua animation state machine. All VM/controller logic is shared.
namespace tacz::client::anim {

bool held(std::optional<pack::ResourceId> const& gun, int slot = -1); // true on selection change
void update(); // called only from MinecraftGame::update, never a 50 ms client tick
void shoot();
void bolt();
bool hasStateMachine(); // frame-only presentation availability, never bolt permission
void reload();
void cancelReload();
void inspect();
void interruptInspect();
// Java LocalPlayerMelee: fired at local key accept (before the server reply).
void meleeStart(gun::melee::Source source,bool stock);
void fireSelect();
// M3 action acknowledgement hook; M4 owns clip/sound dispatch.
void meleeAction(bool accepted,gun::melee::Source source,uint64_t sequence);
void movementTick();
void captureMovementTick(); // capture each real tick, even with multiple ticks per frame
bool actionsBlocked();
bool aimAllowed(); // Java blocks put-away, not the draw/reload animation itself
// Frame-thread snapshot refreshed inside the existing local-player/world scope.
// Recoil copies it once per shot; no native pointer or curve-tail rescaling.
bool crawling(uint64_t world, uintptr_t client, uintptr_t player, pack::ResourceId const& gun);
void clear();

struct Snapshot {
    uint64_t frame = 0;
    uint64_t world = 0;
    std::optional<pack::ResourceId> gun;
    bool puttingAway = false;
    bool hideCrosshair = false;
    uintptr_t client = 0; // comparison-only render owner, also while keeping put-away item
    bool cameraAllowed = false;
    float cameraAim = 0, cameraZoom = 1;
    int scopeZoomNumber = 0;
    int ammoCount = 0;
    animation::Pose pose;
    model::GunRenderState renderState;
    pack::RenderAttachments attachments{};
    std::optional<int> gunLaserColor;
    std::array<std::optional<int>, gun::RenderAttachmentSlots> attachmentLaserColors{};
    uint64_t        revision = 0;
    uint64_t shellEpoch=0; // changes even on switching slots with the same gun ID
    int dimension=0;
    float muzzleFlashScale=1;
    pack::RenderAttachments slotAdapters{};
};
Snapshot snapshot();
std::optional<std::vector<model::shell::Request>> takeShellRequests(uint64_t world,uint64_t epoch);
void discardShellRequests(); // resource/pipeline reload: clears shell AND muzzle transit; leaves animation/sounds alone
void armShellDiagnostics(int count); // next 0..64 requests, 20 seconds, current world only
uint64_t presentedShot(pack::ResourceId const& gun,uint64_t expectedEpoch=0); // successful round; returns effect scope for burst follow-ups
bool effectScopeCurrent(uint64_t world,uint64_t epoch);
std::optional<model::muzzle::Request> takeMuzzleRequest(uint64_t world,uint64_t epoch);
std::vector<int64_t> takeWorldMuzzleShots(uint64_t world, pack::ResourceId const& gun, bool firstPerson = false);
void armMuzzleDiagnostics(int count);
struct HudState {
    uint64_t world=0;
    uintptr_t client=0;
    std::optional<pack::ResourceId> gun;
    bool puttingAway=false,hideCrosshair=false;
};
HudState hudState(); // lightweight: do not copy the entire bone pose on every UI pass

} // namespace tacz::client::anim
