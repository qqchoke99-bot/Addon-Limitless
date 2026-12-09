#include "gun/GunRuntime.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include "gun/AttachmentEffects.h"
#include "pack/AttachmentEffects.h"

namespace tacz::gun {
namespace {

// Avoid undefined float-to-integer conversion or signed addition on malformed packs.
int64_t reloadMillis(float seconds) {
    if (!std::isfinite(seconds) || seconds < 0) return 0;
    constexpr auto limit = std::numeric_limits<int64_t>::max() / 4;
    float const ms = seconds * 1000.f;
    return !std::isfinite(ms) || static_cast<double>(ms) >= static_cast<double>(limit)
        ? limit : static_cast<int64_t>(ms);
}
int64_t saturatingAdd(int64_t start, int64_t duration) {
    return start > std::numeric_limits<int64_t>::max() - duration
        ? std::numeric_limits<int64_t>::max() : start + duration;
}

// Match the upstream shooter's authInputInaccuracy: apply heat after attachment
// modifiers, clamping the result to zero rather than to the unheated spread.
float heatAdjustedInaccuracy(pack::GunData const& data, float base, float heatAmount) {
    if (!data.heat) return base;
    return std::max(0.f, base * heatInaccuracyMod(*data.heat, heatAmount));
}

// GunRecoil.PitchProvider/YawProvider sample the key frames linearly; before the first
// frame the first value is held, after the last frame the last value is held.
float sampleRecoilCurve(std::vector<pack::RecoilKeyFrame> const& frames, float progress, float fallback) {
    if (frames.empty()) return fallback;
    if (progress <= frames.front().time) return frames.front().value.front();
    if (progress >= frames.back().time) return frames.back().value.front();
    for (size_t i = 1; i < frames.size(); ++i) {
        if (progress > frames[i].time) continue;
        auto const& a = frames[i - 1];
        auto const& b = frames[i];
        float span = b.time - a.time;
        if (span <= 0) return b.value.front();
        float t    = (progress - a.time) / span;
        return a.value.front() + (b.value.front() - a.value.front()) * t;
    }
    return frames.back().value.front();
}

// A key frame stores [min, max]; one shot samples uniformly in that range, which is
// what TACZ's RandomValueProvider does.
template <class Rng>
float sampleRange(pack::RecoilKeyFrame const& frame, Rng& rng) {
    if (frame.value.size() < 2) return frame.value.front();
    float lo = std::min(frame.value[0], frame.value[1]);
    float hi = std::max(frame.value[0], frame.value[1]);
    if (hi <= lo) return lo;
    std::uniform_real_distribution<float> dist(lo, hi);
    return dist(rng);
}

template <class Rng>
float recoilAt(std::vector<pack::RecoilKeyFrame> const& frames, float progress, Rng& rng) {
    if (frames.empty()) return 0;
    if (progress <= frames.front().time) return sampleRange(frames.front(), rng);
    if (progress >= frames.back().time) return sampleRange(frames.back(), rng);
    for (size_t i = 1; i < frames.size(); ++i) {
        if (progress > frames[i].time) continue;
        auto const& b = frames[i];
        float       span = b.time - frames[i - 1].time;
        if (span <= 0) return sampleRange(b, rng);
        float t = (progress - frames[i - 1].time) / span;
        float from = sampleRange(frames[i - 1], rng);
        float to   = sampleRange(b, rng);
        return from + (to - from) * t;
    }
    return sampleRange(frames.back(), rng);
}


} // namespace

GunRuntime::GunRuntime(pack::GunData const& data, pack::ItemIdentity const& identity) {
    hold(data, identity);
}

void GunRuntime::hold(pack::GunData const& data, pack::ItemIdentity const& identity,
    std::optional<GunAmmo> const& ammo) {
    Held held;
    held.data     = &data;
    held.identity = identity;
    held.fireMode = data.fireModes.empty() ? std::nullopt : data.fireModes.front();
    held.ammo     = ammo.value_or(initialAmmo(data));
    held.heat     = {};
    held.reload   = {};
    held_         = std::move(held);
}

void GunRuntime::setAttachments(InstalledAttachments const& attachments) {
    if (held_) held_->attachments = attachments;
}

bool GunRuntime::usesSilencedSound() const {
    return held_ && attachmentPacks_ &&
        pack::attachmentUseSilenceSound(*attachmentPacks_, *held_->data, held_->attachments);
}

FireMode GunRuntime::cycleFireMode() {
    if (!held_) return FireMode::Semi;
    auto next = nextFireMode(held_->data->fireModes, held_->fireMode);
    held_->fireMode = next;
    // Cycling the mode cancels a reload, as in AbstractGunItem.
    cancelReload();
    return next.value_or(FireMode::Semi);
}

void GunRuntime::setFireMode(std::optional<FireMode> mode) {
    if (!held_) return;
    held_->fireMode = mode;
}

int GunRuntime::magazineCapacity() const {
    if (!held_) return 0;
    // Extended-mag attachment level: the highest capacity the installed extended mag
    // grants. Absent attachments keep the gun's own magazine size.
    int capacity = held_->data->ammoAmount;
    int const level = attachmentPacks_
        ? pack::attachmentMagLevel(*attachmentPacks_, *held_->data, held_->attachments)
        : static_cast<int>(extendedMagLevel_);
    if (level != 0) capacity = attachmentCapacity(*held_->data, level);
    return std::max(capacity, 0);
}

std::optional<int> GunRuntime::attachmentRpm() const {
    if (!held_ || !rpmModifier_) return std::nullopt;
    int const base = attachmentPacks_
        ? pack::attachmentRpm(*attachmentPacks_, *held_->data, held_->attachments, held_->fireMode)
        : roundsPerMinute(*held_->data, held_->fireMode);
    double const scaled = static_cast<double>(base) * rpmModifier_;
    if (!std::isfinite(scaled)) return std::nullopt;
    return std::max(gun::roundToInt(scaled), 1);
}

bool GunRuntime::startReload(int64_t nowMs) {
    if (!held_) return false;
    auto const& data = *held_->data;
    if (isReloading(held_->reload.type)) return false;
    if (data.reload.type == pack::FeedType::Inventory) return false; // fed straight from inventory
    // Infinite reserve removes the need for ammunition consumption, not reload itself.
    if (held_->ammo.magazine >= magazineCapacity()) return false;

    bool empty = availableRounds(data.bolt.value_or(pack::Bolt::OpenBolt), held_->ammo) < 1;
    float seconds = empty ? data.reload.feed.empty : data.reload.feed.tactical;
    held_->reload.type      = empty ? ReloadStateType::EmptyFeeding : ReloadStateType::TacticalFeeding;
    held_->reload.countDown = reloadMillis(seconds);
    held_->reloadEndsMs     = saturatingAdd(nowMs, held_->reload.countDown);
    return true;
}

void GunRuntime::cancelReload() {
    if (!held_) return;
    held_->reload   = {};
    held_->reloadEndsMs = -1;
}

bool GunRuntime::tick(int64_t nowMs, bool inWater, CommitReloadFeed const& commitFeed) {
    if (!held_) return false;
    auto& held = *held_;
    auto& data = *held.data;
    bool reloadFinished = false;

    // Default heat cooling follows the shared TACZ rule: a fresh draw starts
    // the clock, and the original trigger timestamp is retained across ticks.
    // Gun-specific Lua tick_heat overrides are not yet connected here.
    if (data.heat) {
        if (!held.lastHeatMs) held.lastHeatMs = nowMs;
        coolHeat(*data.heat, held.heat, nowMs, *held.lastHeatMs);
    }

    // Reload countdown. A single tick can jump past both phases (a stutter, or a test
    // stepping straight to the end), so the phases are consumed in a loop rather than
    // relying on one transition per tick.
    while (isReloading(held.reload.type)) {
        if (held.reloadEndsMs > nowMs) {
            held.reload.countDown = held.reloadEndsMs - nowMs;
            break;
        }
        if (isReloadFinishing(held.reload.type)) {
            held.reload        = {};
            held.reloadEndsMs  = -1;
            reloadFinished     = true;
            break;
        }
        // Both pack times are measured from reload start, not consecutive phase
        // durations. Never invent rounds when an authoritative transaction is absent.
        bool const empty = isReloadingEmpty(held.reload.type);
        auto const bolt = data.bolt.value_or(pack::Bolt::OpenBolt);
        if (commitFeed) {
            ReloadFeedRequest request{held.identity, held.ammo, magazineCapacity(), bolt,
                data.reload.type.value_or(pack::FeedType::Magazine), empty, data.reload.infinite};
            auto committed = commitFeed(request);
            if (committed && committed->magazine >= 0 && committed->magazine <= request.capacity)
                held.ammo = *committed;
        }
        float feed = empty ? data.reload.feed.empty : data.reload.feed.tactical;
        float finish = empty ? data.reload.cooldown.empty : data.reload.cooldown.tactical;
        auto const feedMs = reloadMillis(feed);
        auto const finishMs = reloadMillis(finish);
        held.reload.type = empty ? ReloadStateType::EmptyFinishing
                                 : ReloadStateType::TacticalFinishing;
        held.reload.countDown = std::max<int64_t>(0, finishMs - feedMs);
        held.reloadEndsMs = saturatingAdd(held.reloadEndsMs, held.reload.countDown);
    }

    (void)inWater;
    return reloadFinished;
}

ShotEvent GunRuntime::tryShoot(glm::dvec3 const& eyePosition, glm::dvec3 const& direction,
    PlayerGunContext const& context, CommitInventoryShot const& commitInventory) {
    return shootRound(eyePosition, direction, context, std::nullopt, commitInventory);
}

ShotEvent GunRuntime::tryBurstFollowUp(glm::dvec3 const& eyePosition, glm::dvec3 const& direction,
    PlayerGunContext const& context, float preparedInaccuracy, CommitInventoryShot const& commitInventory) {
    if (!held_ || held_->fireMode != FireMode::Burst || !std::isfinite(preparedInaccuracy) ||
        preparedInaccuracy < 0) return {};
    return shootRound(eyePosition, direction, context, preparedInaccuracy, commitInventory);
}

ShotEvent GunRuntime::shootRound(glm::dvec3 const& eyePosition, glm::dvec3 const& direction,
    PlayerGunContext const& context, std::optional<float> burstInaccuracy,
    CommitInventoryShot const& commitInventory) {
    ShotEvent event;
    if (!held_) {
        event.check = ShotCheck::NoAmmo;
        return event;
    }
    auto& held = *held_;
    auto& data = *held.data;
    auto const bolt = data.bolt.value_or(pack::Bolt::OpenBolt);

    event.gunId = held.identity.id;

    // Reloading blocks the trigger outright, independent of the trigger cooldown.
    if (isReloading(held.reload.type)) {
        event.check = ShotCheck::NoAmmo;
        return event;
    }

    if (!burstInaccuracy && held.heat.locked) {
        event.overheated = true;
        event.check      = ShotCheck::NoAmmo;
        return event;
    }

    // Trigger cooldown is checked before the ammo path so a held trigger does not
    // consume a round every tick.
    auto cooldown = burstInaccuracy ? 0 : clientCooldownMs(data, held.fireMode, context.nowMs, held.lastShotMs,
        held.heat.amount, attachmentRpm());
    if (cooldown > 0) {
        event.cooldownMs = cooldown;
        return event;
    }

    if (data.reload.type == pack::FeedType::Inventory) {
        // Do not interpret a stale/fake magazine as inventory, even when a chamber
        // appears loaded. Only the authoritative adapter may commit this round.
        if (!commitInventory) { event.check = ShotCheck::NoAmmo; return event; }
        InventoryShotRequest request{held.identity, held.ammo, bolt, !burstInaccuracy};
        auto result = commitInventory(request);
        if (!result || result->after.magazine < 0 || result->reserveConsumed < 0 ||
            (result->check != ShotCheck::Ok && result->check != ShotCheck::NoAmmo &&
             result->check != ShotCheck::NeedBolt)) {
            event.check = ShotCheck::NoAmmo;
            return event;
        }
        event.check = result->check;
        if (event.check != ShotCheck::Ok) return event;
        held.ammo = result->after;
    } else {
        auto check = burstInaccuracy ? ShotCheck::Ok : prepareShot(bolt, held.ammo);
        event.check = check;
        if (check != ShotCheck::Ok) return event;
        if (!reduceAmmoOnce(bolt, held.ammo)) {
            event.check = ShotCheck::NoAmmo;
            return event;
        }
    }

    // Ammo is committed; the shot happens.
    event.fired          = true;
    event.magazineAfter  = held.ammo.magazine;

    // A burst captures inaccuracy before heat is applied to its first cycle.
    float const preparedHeat = held.heat.amount;
    if (data.heat) {
        addShotHeat(*data.heat, held.heat);
        if (!burstInaccuracy) held.lastHeatMs = context.nowMs;
    }

    auto const type     = inaccuracyType(context.aiming, context.sneaking, context.speedPerTick, context.crawling);
    auto const base = inaccuracy(data, held.fireMode, type);
    auto const modified = attachmentPacks_
        ? pack::attachmentInaccuracy(*attachmentPacks_, data, held.attachments, type, base) : base;
    event.inaccuracy = burstInaccuracy.value_or(heatAdjustedInaccuracy(data, modified, preparedHeat));
    event.overheated    = held.heat.locked;

    // Fire the pellets.
    auto bullet = data.bullet;
    int pellets = std::max(bullet.bulletAmount, 1);
    auto damage = BulletDamage::from(data, held.fireMode);
    auto speed = bulletSpeedPerTick(data, held.fireMode);
    if (attachmentPacks_) {
        // Reuse the same per-attachment calculations as the original Bedrock
        // shooter rather than duplicating modifiers in the Android bridge.
        auto const shot = pack::attachmentShot(*attachmentPacks_, data, held.attachments, held.fireMode);
        pellets = pack::attachmentBulletAmount(*attachmentPacks_, data, held.attachments);
        damage = shot.damage;
        speed = shot.speedPerTick;
        bullet.pierce = shot.pierce;
        bullet.knockback = shot.knockback;
        bullet.ignite = pack::attachmentIgnite(*attachmentPacks_, data, held.attachments);
        bullet.explosion = pack::attachmentExplosion(*attachmentPacks_, data, held.attachments);
        bullet.bulletAmount = pellets;
    }
    for (int pellet = 0; pellet < pellets; ++pellet) {
        auto velocity = spreadVelocity(direction, speed, event.inaccuracy, rng_);
        ProjectileSpec spec;
        spec.position    = eyePosition;
        spec.velocity    = velocity;
        spec.damage      = damage;
        spec.bullet      = bullet;
        spec.pelletIndex = pellet;
        event.projectiles.push_back(std::move(spec));
        // Partial knockback/inheritance is added by the bridge (needs entity velocity).
    }
    if (event.projectiles.empty()) {
        event.projectiles.push_back({eyePosition,
            glm::dvec3{0, 0, static_cast<double>(speed)}, damage, bullet, 0});
    }

    // Recoil, sampled on the shot's time position of the recoil curve.
    applyRecoil(event.recoilPitch, event.recoilYaw, held.fireMode);

    if (!burstInaccuracy) held.lastShotMs = context.nowMs;
    event.cooldownMs = triggerIntervalMs(data, held.fireMode, held.heat.amount, attachmentRpm());

    // A closed-bolt gun that emptied its magazine needs a reload before the next shot;
    // the bridge starts it on the player's reload key, so nothing to do here.
    return event;
}

void GunRuntime::applyRecoil(float& pitch, float& yaw, std::optional<FireMode> mode) {
    if (!held_) return;
    auto const& data = *held_->data;
    (void)mode;
    pitch = recoilAt(data.recoil.pitch, 0.f, rng_);
    yaw   = recoilAt(data.recoil.yaw, 0.f, rng_);
    // Crawling scales recoil in TACZ.
    (void)data.crawlRecoilMultiplier;
}

nlohmann::json GunRuntime::saveState() const {
    nlohmann::json out = nlohmann::json::object();
    if (!held_) return out;
    out["magazine"] = held_->ammo.magazine;
    out["chambered"] = held_->ammo.barrel;
    out["heat"]      = held_->heat.amount;
    out["heat_locked"] = held_->heat.locked;
    if (held_->fireMode) {
        out["fire_mode"] = static_cast<int>(*held_->fireMode);
    }
    if (extendedMagLevel_ != Level::None) {
        out["extended_mag_level"] = static_cast<int>(extendedMagLevel_);
    }
    return out;
}

bool GunRuntime::restoreState(nlohmann::json const& state) {
    if (!held_ || !state.is_object()) return false;
    if (state.contains("magazine") && state.at("magazine").is_number_integer()) {
        held_->ammo.magazine = std::max(state.at("magazine").get<int>(), 0);
    }
    if (state.contains("chambered") && state.at("chambered").is_boolean()) {
        held_->ammo.barrel = state.at("chambered").get<bool>();
    }
    if (state.contains("heat") && state.at("heat").is_number()) {
        held_->heat.amount = std::max(state.at("heat").get<float>(), 0.f);
    }
    if (state.contains("heat_locked") && state.at("heat_locked").is_boolean()) {
        held_->heat.locked = state.at("heat_locked").get<bool>();
    }
    if (state.contains("fire_mode") && state.at("fire_mode").is_number_integer()) {
        held_->fireMode = static_cast<FireMode>(state.at("fire_mode").get<int>());
    }
    if (state.contains("extended_mag_level") && state.at("extended_mag_level").is_number_integer()) {
        extendedMagLevel_ = LevelOf(state.at("extended_mag_level").get<int>());
    }
    return true;
}

pack::ItemIdentity identityFor(pack::ResourceId const& gunId) {
    return pack::ItemIdentity{ pack::ItemKind::Gun, gunId };
}

} // namespace tacz::gun
