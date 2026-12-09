// Glue between the per-tick engine hook and the platform-independent gun runtime.
//
// `ClientInstance::update` fires every client tick. The session keeps one
// `GunRuntime` for the local player, feeds it the trigger state and steps every live
// projectile, and reports what happened through the logger. The parts that need real
// engine data — the held item, the player's eye position and look vector, spawning an
// entity, playing a sound, applying camera recoil — are behind `EnginePort`, so the
// tick loop itself is host-testable and the remaining work is a small, explicit list
// of engine calls rather than an unknown.

#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <glm/glm.hpp>

#include "android/SessionInput.h"
#include "gun/Ballistics.h"
#include "gun/GunRuntime.h"
#include "pack/GunPackLoader.h"

namespace tacz::android {

// Everything the session needs from the engine. Implemented on device by
// `AndroidEnginePort`; a test implementation poses as a player.
class EnginePort {
public:
    virtual ~EnginePort() = default;

    // Whether this port can actually inspect held items. An unsupported bridge
    // must not report an empty result as proof that the player holds no gun.
    virtual bool supportsHeldGunDetection() const { return true; }
    // The gun in the player's main hand, resolved to a pack entry. Nullopt when the
    // held item is not a TaCZ gun, or when detection is unsupported.
    virtual std::optional<tacz::pack::ResourceId> heldGun() = 0;
    // Stable selected inventory-slot identity, scoped to the current player/world.
    // Empty means the bridge cannot provide one yet; it must never invent a value.
    // A slot token does not distinguish replacement of a stack in the same slot.
    virtual std::optional<std::uint64_t> heldGunSlot() { return std::nullopt; }
    // A verified snapshot of the installed attachment IDs on the *same* hold.
    // An empty array means no attachments; nullopt means unsupported/unavailable.
    // Native adapters must reject stale or ambiguous stack/slot revisions. A
    // port's capability is stable for its lifetime; transient failures are nullopt.
    virtual bool supportsAttachmentSnapshots() const { return false; }
    virtual std::optional<gun::InstalledAttachments> heldGunAttachments() { return std::nullopt; }
    // The held gun's NBT (ammo, heat, attachments); may be empty.
    virtual nlohmann::json heldGunNbt() = 0;
    // Native implementation must verify that the same stack/slot revision is
    // still selected before writing; stale writes must be rejected. A feed
    // transaction must advance the observed revision before any later store.
    virtual void storeHeldGunNbt(nlohmann::json const& nbt) = 0;
    // Must validate the same held stack and atomically commit both reserve and
    // gun state. Unsupported bridges return nullopt without mutating anything.
    virtual std::optional<gun::GunAmmo> commitReloadFeed(gun::ReloadFeedRequest const&) {
        return std::nullopt;
    }

    // Commit exactly one inventory-fed round, validating the same stack and
    // reserve revision. A non-Ok result performs no mutation. nullopt means
    // stale state or unsupported; callers discard their earlier item snapshot.
    virtual std::optional<gun::InventoryShotPlan> commitInventoryShot(gun::InventoryShotRequest const&) {
        return std::nullopt;
    }

    virtual glm::dvec3 eyePosition() = 0;
    virtual glm::dvec3 lookDirection() = 0;
    virtual std::uint64_t localPlayerId() = 0;
    // Block ray trace between two points; nullopt when the segment is clear.
    virtual std::optional<gun::BlockHit> clipBlocks(glm::dvec3 from, glm::dvec3 to) = 0;
    // Entities whose scan boxes overlap the segment.
    virtual std::vector<gun::CandidateEntity> entitiesAlong(glm::dvec3 from, glm::dvec3 to) = 0;

    virtual void spawnProjectile(gun::ProjectileSpec const& spec, std::uint64_t owner) = 0;
    virtual void damageEntity(gun::EntityHit const& hit, std::uint64_t owner) = 0;
    virtual void spawnHole(gun::BlockHit const& hit) = 0;
    virtual void playSound(std::string const& id, glm::dvec3 at) = 0;
    virtual void applyRecoil(float pitch, float yaw) = 0;
    virtual void showMessage(std::string const& text) = 0;
};

// What one tick did; logged at most once per second.
struct TickReport {
    bool  fired = false;
    int   projectilesSpawned = 0;
    int   entityHits = 0;
    int   blockHits = 0;
    int   expired = 0;
    bool  startedReload = false;
    bool  finishedReload = false;
    std::string note;
};

class GunSession {
public:
    GunSession(EnginePort& port, tacz::pack::GunPackRegistry const& packs);

    // One client tick. Input is polled from the port by the caller and passed in.
    TickReport tick(std::int64_t nowMs, SessionInput const& input);

    [[nodiscard]] gun::GunRuntime const* runtime() const { return runtime_.get(); }
    [[nodiscard]] std::size_t liveProjectiles() const { return projectiles_.size(); }

    // Debug/diagnostic line for the log; cheap enough to call once per tick.
    [[nodiscard]] std::string statusLine() const;

private:
    bool bindHeldGun(tacz::pack::ResourceId const& id, nlohmann::json const& nbt, TickReport& report);
    void stepProjectiles(std::int64_t nowMs, TickReport& report);

    struct TimedProjectile {
        gun::BallisticProjectile projectile;
        std::int64_t lastStepMs = 0;
        bool firstStep = true;
    };
    EnginePort&                       port_;
    tacz::pack::GunPackRegistry const& packs_;
    std::unique_ptr<gun::GunRuntime>  runtime_;
    std::optional<tacz::pack::ResourceId> boundGun_;
    std::optional<std::uint64_t>       boundSlot_;
    std::optional<gun::InstalledAttachments> boundAttachments_;
    std::vector<TimedProjectile>       projectiles_;
    std::uint64_t                     shotCounter_ = 0;
    bool                              aiming_      = false;
    // Values last persisted, used to detect external edits without discarding other NBT.
    std::optional<nlohmann::json>      lastStoredState_;
    bool                              lastShotSucceeded_ = false;
    // Bounded pending rounds are scoped to this binding and canceled on selection change.
    int                               burstRemaining_ = 0;
    std::int64_t                      nextBurstMs_ = 0;
    std::int64_t                      burstPeriodMs_ = 0;
    float                             burstInaccuracy_ = 0;
};

} // namespace tacz::android
