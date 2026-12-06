#include "gun/GunRuntime.h"

#include <algorithm>
#include <cmath>

#include "gun/AttachmentEffects.h"

namespace tacz::gun {
namespace {

// InaccuracyModifier treats heat as an inaccuracy multiplier on top of the state value.
// TACZ applies it as a maximum of the two (a hot gun never becomes more accurate).
float heatAdjustedInaccuracy(pack::GunData const& data, float base, float heatAmount) {
    if (!data.heat) return base;
    return std::max(base, base * heatInaccuracyMod(*data.heat, heatAmount));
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

std::string fireSoundFor(pack::GunData const& data) {
    // The pack's gun sound is referenced through the gun's index data at load time; the
    // bridge resolves the audio asset. Here we only need a stable identifier.
    return data.script ? data.script->toString() : std::string{};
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
    int level    = 0;
    for (auto const& slot : held_->attachments) {
        if (slot.empty()) continue;
        // Attachment identity strings are pack paths; the bridge sets the level through
        // setExtendedMagLevel when an extended mag is installed.
        (void)slot;
    }
    if (extendedMagLevel_ != Level::None) {
        capacity = attachmentCapacity(*held_->data, static_cast<int>(extendedMagLevel_));
    }
    return std::max(capacity, 0);
}

std::optional<int> GunRuntime::attachmentRpm() const {
    if (!held_ || !rpmModifier_) return std::nullopt;
    int base  = roundsPerMinute(*held_->data, held_->fireMode);
    int value = static_cast<int>(std::lround(static_cast<double>(base) * rpmModifier_));
    return std::max(value, 1);
}

bool GunRuntime::startReload(int64_t nowMs) {
    if (!held_) return false;
    auto const& data = *held_->data;
    if (isReloading(held_->reload.type)) return false;
    if (data.reload.type == pack::FeedType::Inventory) return false; // fed straight from inventory
    if (data.reload.infinite) return false;
    if (held_->ammo.magazine >= magazineCapacity()) return false;

    bool empty = availableRounds(data.bolt.value_or(pack::Bolt::OpenBolt), held_->ammo) < 1;
    float seconds = empty ? data.reload.feed.empty : data.reload.feed.tactical;
    if (!std::isfinite(seconds) || seconds < 0) seconds = 0;
    held_->reload.type      = empty ? ReloadStateType::EmptyFeeding : ReloadStateType::TacticalFeeding;
    held_->reload.countDown = static_cast<int64_t>(seconds * 1000.f);
    held_->reloadEndsMs     = nowMs + held_->reload.countDown;
    return true;
}

void GunRuntime::cancelReload() {
    if (!held_) return;
    held_->reload   = {};
    held_->reloadEndsMs = -1;
}

bool GunRuntime::tick(int64_t nowMs, bool inWater) {
    if (!held_) return false;
    auto& held = *held_;
    auto& data = *held.data;
    bool reloadFinished = false;

    // Heat cooling. TACZ only cools while the gun is drawn and not overheating-locked.
    if (data.heat && !held.heat.locked) {
        auto elapsed = nowMs - held.lastHeatMs;
        if (elapsed > data.heat->coolingDelay) {
            held.heat.amount = std::max(0.f,
                held.heat.amount - static_cast<float>(elapsed) / 1000.f * data.heat->coolingMultiplier);
            held.lastHeatMs  = nowMs;
        }
    } else if (data.heat && held.heat.locked) {
        // Overheat unlocks after over_heat_time.
        if (nowMs - held.lastHeatMs > data.heat->overHeatTime) {
            held.heat = {};
            held.lastHeatMs = nowMs;
        }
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
            held.ammo.magazine = magazineCapacity();
            held.ammo.barrel   = true;
            held.reload        = {};
            held.reloadEndsMs  = -1;
            reloadFinished     = true;
            break;
        }
        // Feeding finished: begin the finishing phase, measured from the end of feeding.
        bool empty = isReloadingEmpty(held.reload.type);
        float seconds = empty ? data.reload.cooldown.empty : data.reload.cooldown.tactical;
        if (!std::isfinite(seconds) || seconds < 0) seconds = 0;
        held.reload.type      = empty ? ReloadStateType::EmptyFinishing
                                      : ReloadStateType::TacticalFinishing;
        held.reload.countDown = static_cast<int64_t>(seconds * 1000.f);
        held.reloadEndsMs += held.reload.countDown;
    }

    (void)inWater;
    return reloadFinished;
}

ShotEvent GunRuntime::tryShoot(glm::dvec3 const& eyePosition, glm::dvec3 const& direction,
    PlayerGunContext const& context) {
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

    if (held.heat.locked) {
        event.overheated = true;
        event.check      = ShotCheck::NoAmmo;
        return event;
    }

    // Trigger cooldown is checked before the ammo path so a held trigger does not
    // consume a round every tick.
    auto cooldown = clientCooldownMs(data, held.fireMode, context.nowMs, held.lastShotMs,
        held.heat.amount, attachmentRpm());
    if (cooldown > 0) {
        event.cooldownMs = cooldown;
        return event;
    }

    auto check = prepareShot(bolt, held.ammo);
    event.check = check;
    if (check != ShotCheck::Ok) {
        return event;
    }
    if (!reduceAmmoOnce(bolt, held.ammo)) {
        event.check = ShotCheck::NoAmmo;
        return event;
    }

    // Ammo is committed; the shot happens.
    event.fired          = true;
    event.magazineAfter  = held.ammo.magazine;
    event.soundId        = fireSoundFor(data);

    // Heat accrues per trigger pull and raises inaccuracy / lowers rpm.
    if (data.heat) {
        addShotHeat(*data.heat, held.heat);
        held.lastHeatMs = context.nowMs;
    }

    auto const type     = inaccuracyType(context.aiming, context.sneaking, context.speedPerTick, context.crawling);
    auto const base     = inaccuracy(data, held.fireMode, type);
    event.inaccuracy    = heatAdjustedInaccuracy(data, base, held.heat.amount);
    event.overheated    = held.heat.locked;

    // Fire the pellets.
    auto const& bullet   = data.bullet;
    int         pellets  = std::max(bullet.bulletAmount, 1);
    auto const  damage   = BulletDamage::from(data, held.fireMode);
    auto const  speed    = bulletSpeedPerTick(data, held.fireMode);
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

    held.lastShotMs  = context.nowMs;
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
