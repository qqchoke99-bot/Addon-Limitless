#pragma once

// M5 — the gun runtime, assembled from the ported TaCZ core.
//
// Every rule this file calls already exists in `src/core/gun` and is byte-for-byte
// parity with the Windows port (fire-mode cycling, trigger cooldowns, bolt/chamber
// handling, inaccuracy and spread, recoil sampling, heat, reload timing, bullet
// motion and damage). What was missing is the thing that *drives* those rules from
// a game tick: something that owns "which gun is out, how many rounds are in it,
// how hot is it, when can it shoot again", and that produces a description of the
// shot for whatever layer actually spawns the entity/plays the sound/shakes the
// camera.
//
// Keeping that driver here — platform-independent, no Minecraft types — means it is
// unit-testable on the host and the Android bridge only has to translate two
// structs in and out (`PlayerGunContext`, `ShotEvent`).
//
// Not modelled here (needs the engine, see docs/ROADMAP.md):
//   * aiming down sights, sprinting, crawl/slide state — supplied as inputs,
//   * NBT persistence of the ammo/heat/fire-mode — supplied as save/restore,
//   * entity spawning, sound playback, camera recoil — emitted as data.

#include <algorithm>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <random>
#include <string>
#include <vector>

#include <glm/glm.hpp>

#include "gun/GunStats.h"
#include "gun/HeatRules.h"
#include "gun/InventoryShotPlan.h"
#include "gun/InstalledAttachments.h"
#include "gun/RecoilPush.h"
#include "gun/Reload.h"
#include "gun/ReloadFeedPlan.h"
#include "gun/ShootRules.h"
#include "gun/ShootTiming.h"
#include "pack/GunData.h"
#include "pack/PackItems.h"

namespace tacz::pack { class GunPackRegistry; }

namespace tacz::gun {

// Extended-mag level as a distinct type so 0..3 clamping happens at the boundary.
enum class Level : unsigned char { None = 0, One = 1, Two = 2, Three = 3 };
inline Level LevelOf(int value) { return static_cast<Level>(std::min(std::max(value, 0), 3)); }

// What the bridge can observe about the shooter at the moment of a trigger pull.
struct PlayerGunContext {
    bool   aiming   = false;
    bool   sneaking = false;
    bool   crawling = false;
    bool   sprinting = false;
    bool   onGround = true;
    bool   inWater  = false;
    double speedPerTick = 0;      // horizontal speed, blocks/tick (for InaccuracyType)
    int64_t nowMs   = 0;          // client tick clock, ms
};

// One projectile the caller must spawn.
struct ProjectileSpec {
    glm::dvec3 position {0};      // eye position of the shooter
    glm::dvec3 velocity {0};      // blocks per tick, spread already applied
    BulletDamage damage;          // resolved damage table for the gun
    pack::BulletData bullet;      // life, gravity, pierce, knockback, tracer...
    int        pelletIndex = 0;   // 0..bulletAmount-1
};

// Everything one trigger pull produced. The bridge selects the sound from the gun's
// display, handles projectiles, and applies recoil to the camera.
struct ShotEvent {
    bool                          fired = false;
    ShotCheck                     check = ShotCheck::Ok;  // NoAmmo / NeedBolt explain `fired == false`
    pack::ResourceId              gunId;
    std::vector<ProjectileSpec>   projectiles;
    float                         recoilPitch = 0;
    float                         recoilYaw   = 0;
    float                         inaccuracy   = 0;
    int64_t                       cooldownMs   = 0;  // until the next pull is allowed
    bool                          overheated   = false;
    int                           magazineAfter = 0;
};

// A gun held by one player: the mutable half of TaCZ's ShooterDataHolder that does
// not need the engine.
class GunRuntime {
public:
    GunRuntime() = default;
    // A runtime bound straight to a loaded gun, at full magazine.
    GunRuntime(pack::GunData const& data, pack::ItemIdentity const& identity);

    // Bind to a gun item. `ammo` is the persisted magazine state, if any.
    void hold(pack::GunData const& data, pack::ItemIdentity const& identity,
        std::optional<GunAmmo> const& ammo = std::nullopt);

    void release() { held_.reset(); }

    [[nodiscard]] bool holding() const { return held_.has_value(); }
    [[nodiscard]] pack::ItemIdentity const& identity() const { return held_->identity; }
    [[nodiscard]] pack::GunData const& data() const { return *held_->data; }
    [[nodiscard]] std::optional<FireMode> fireMode() const { return held_->fireMode; }
    [[nodiscard]] GunAmmo const& ammo() const { return held_->ammo; }
    [[nodiscard]] HeatState const& heat() const { return held_->heat; }
    [[nodiscard]] ReloadState const& reload() const { return held_->reload; }

    // Installed attachments drive rpm, damage, magazine size and inaccuracy.
    void setAttachments(InstalledAttachments const& attachments);
    // A verified caller-owned registry and current same-stack snapshot enable
    // the original TaCZ attachment calculators. Null disables that path.
    // The registry must outlive this runtime; changing stacks must rebind it.
    void setAttachmentRegistry(pack::GunPackRegistry const* packs) { attachmentPacks_ = packs; }
    [[nodiscard]] bool usesSilencedSound() const;
    // RpmModifier cache value: 1 means no attachment changes the fire rate.
    void setRpmModifier(double multiplier) { rpmModifier_ = multiplier; }
    // Extended-mag level 0..3 (Java AttachmentDataUtils.extendedMagLevel).
    void setExtendedMagLevel(int level) { extendedMagLevel_ = LevelOf(level); }

    // AbstractGunItem.fireSelect: advance to the next mode in the gun's list.
    FireMode cycleFireMode();
    void setFireMode(std::optional<FireMode> mode);

    // Reload starts only if the gun is not already reloading and can feed.
    bool startReload(int64_t nowMs);
    void cancelReload();
    // Advances self-buffered timers (heat cooling, reload countdown). Returns true when the
    // reload finished this tick.
    // A feed callback returns the state it has already committed atomically to
    // the same gun and reserve inventory. Missing/failed callback leaves ammo
    // unchanged: never fabricate a reload while the engine bridge is unavailable.
    using CommitReloadFeed = std::function<std::optional<GunAmmo>(ReloadFeedRequest const&)>;
    bool tick(int64_t nowMs, bool inWater = false, CommitReloadFeed const& commitFeed = {});

    // Inventory-fed guns require a transaction which validates the held stack and
    // commits both reserve and chamber together. nullopt means unavailable/stale.
    using CommitInventoryShot = std::function<std::optional<InventoryShotPlan>(InventoryShotRequest const&)>;
    // The trigger. `direction` is the shooter's look vector; spread is applied here.
    ShotEvent tryShoot(glm::dvec3 const& eyePosition, glm::dvec3 const& direction,
        PlayerGunContext const& context, CommitInventoryShot const& commitInventory = {});

    // A scheduled round in the already accepted burst. It consumes one round but
    // does not restart the trigger cooldown; the preparation-time inaccuracy is
    // retained across rounds. Caller owns selection/lifetime and scheduling checks.
    ShotEvent tryBurstFollowUp(glm::dvec3 const& eyePosition, glm::dvec3 const& direction,
        PlayerGunContext const& context, float preparedInaccuracy,
        CommitInventoryShot const& commitInventory = {});

    // Persisted item NBT: magazine + chamber, heat and the selected fire mode.
    [[nodiscard]] nlohmann::json saveState() const;
    bool restoreState(nlohmann::json const& state);

    // Deterministic seeding so host tests can replay a shot.
    void seedRng(std::uint64_t seed) { rng_.seed(seed); }

    // The reload a shot/bolt action is waiting on, in ms (0 when not reloading).
    [[nodiscard]] int64_t reloadRemainingMs() const { return held_->reload.countDown; }

private:
    struct Held {
        pack::GunData const*       data = nullptr;
        pack::ItemIdentity         identity {};
        std::optional<FireMode>    fireMode;
        GunAmmo                    ammo {};
        HeatState                  heat {};
        ReloadState                reload {};
        InstalledAttachments       attachments {};
        std::optional<int64_t>     lastShotMs;
        int64_t                    reloadEndsMs = -1;
        std::optional<int64_t>     lastHeatMs; // initialized on draw; reset on trigger
    };

    ShotEvent shootRound(glm::dvec3 const& eyePosition, glm::dvec3 const& direction,
        PlayerGunContext const& context, std::optional<float> burstInaccuracy,
        CommitInventoryShot const& commitInventory);
    [[nodiscard]] std::optional<int> attachmentRpm() const;
    [[nodiscard]] int magazineCapacity() const;
    void applyRecoil(float& pitch, float& yaw, std::optional<FireMode> mode);

    std::optional<Held> held_;
    pack::GunPackRegistry const* attachmentPacks_ = nullptr; // borrowed, session-owned
    std::mt19937_64     rng_ { 0x5441435aULL }; // "TACZ"
    double              rpmModifier_      = 1.0;
    Level               extendedMagLevel_ = Level(0);
};

// One place that turns a catalog entry into an item identity, so the Android bridge and
// the host tests agree on what a held gun is.
[[nodiscard]] pack::ItemIdentity identityFor(pack::ResourceId const& gunId);

} // namespace tacz::gun
