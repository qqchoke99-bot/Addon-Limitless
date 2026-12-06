#include "android/GunSession.h"

#include <algorithm>
#include <string>

#include "gun/ShootRules.h"
#include "gun/TracerCounter.h"

namespace tacz::android {
namespace {

char const* describe(gun::ShotCheck check) {
    switch (check) {
    case gun::ShotCheck::Ok:       return "ok";
    case gun::ShotCheck::NoAmmo:   return "no ammo";
    case gun::ShotCheck::NeedBolt: return "needs bolt";
    }
    return "?";
}

} // namespace

GunSession::GunSession(EnginePort& port, tacz::pack::GunPackRegistry const& packs)
    : port_(port), packs_(packs) {}

bool GunSession::bindHeldGun(tacz::pack::ResourceId const& id, nlohmann::json const& nbt,
    TickReport& report) {
    runtime_.reset();
    boundGun_.reset();
    boundSlot_.reset();
    lastStoredState_.reset();
    lastShotSucceeded_ = false;
    auto const* entry = packs_.gun(id);
    if (entry == nullptr) {
        report.note = "held item is not a loaded gun: " + id.toString();
        return false;
    }
    runtime_ = std::make_unique<gun::GunRuntime>(entry->data, gun::identityFor(entry->id));
    runtime_->restoreState(nbt);
    boundGun_ = id;
    report.note = "holding " + id.toString();
    return true;
}

TickReport GunSession::tick(std::int64_t nowMs, SessionInput const& input) {
    TickReport report;
    aiming_ = input.aiming;

    // --- held gun -----------------------------------------------------------------
    auto held = port_.heldGun();
    if (!held) {
        if (runtime_) {
            // Switching away from the gun commits its state and clears the session.
            runtime_.reset();
            boundGun_.reset();
            boundSlot_.reset();
            lastStoredState_.reset();
            lastShotSucceeded_ = false;
            report.note = "put the gun away";
        }
        stepProjectiles(report);
        return report;
    }

    auto const slot = port_.heldGunSlot();
    if (!boundGun_ || !(*boundGun_ == *held) || slot != boundSlot_) {
        if (!bindHeldGun(*held, port_.heldGunNbt(), report)) {
            stepProjectiles(report);
            return report;
        }
        boundSlot_ = slot;
    }

    auto& runtime = *runtime_;

    // Re-read known state fields when any changed externally, even when magazine is
    // unchanged. Unrelated NBT (attachments, ownership, etc.) is preserved below.
    auto nbt = port_.heldGunNbt();
    if (!nbt.is_object()) nbt = nlohmann::json::object();
    static constexpr char const* kStateKeys[] = {
        "magazine", "chambered", "heat", "heat_locked", "fire_mode", "extended_mag_level"
    };
    bool externalChange = !lastStoredState_.has_value();
    if (lastStoredState_) {
        for (auto const* key : kStateKeys) {
            auto const it = nbt.find(key);
            if (it != nbt.end() && (!lastStoredState_->contains(key) ||
                                    *it != lastStoredState_->at(key))) {
                externalChange = true;
                break;
            }
        }
    }
    if (externalChange) runtime.restoreState(nbt);
    lastStoredState_.reset();
    bool const triggerActive = input.triggerHeld || input.triggerPressed;
    if (!input.triggerHeld || input.triggerReleased) lastShotSucceeded_ = false;

    // --- reload -------------------------------------------------------------------
    if (input.reload) {
        report.startedReload = runtime.startReload(nowMs);
        if (!report.startedReload) report.note = "reload refused";
    }
    if (runtime.tick(nowMs, input.inWater)) {
        report.finishedReload = true;
        port_.showMessage("Reloaded");
    }

    if (input.fireSelect) {
        auto mode = runtime.cycleFireMode();
        report.note = mode == tacz::pack::FireMode::Auto  ? "fire mode: auto"
                    : mode == tacz::pack::FireMode::Semi  ? "fire mode: semi"
                                                          : "fire mode: burst";
    }

    // Auto reload is opt-in and starts on release when the gun is actually empty.
    // Inventory/reserve handling still needs a real engine bridge.
    auto const bolt = runtime.data().bolt.value_or(tacz::pack::Bolt::OpenBolt);
    if (input.autoReload && !triggerActive &&
        gun::availableRounds(bolt, runtime.ammo()) < 1 && !report.startedReload) {
        report.startedReload = runtime.startReload(nowMs);
    }

    // --- trigger ------------------------------------------------------------------
    // Continuous modes can fire again after their cooldown; semi/non-continuous burst
    // require a release after a successful pull. Burst follow-up rounds are not yet wired.
    if (triggerActive && (gun::firesContinuously(runtime.data(), runtime.fireMode()) ||
                              !lastShotSucceeded_)) {
        gun::PlayerGunContext context;
        context.aiming       = input.aiming;
        context.sneaking     = input.sneaking;
        context.crawling     = input.crawling;
        context.sprinting    = input.sprinting;
        context.onGround     = input.onGround;
        context.inWater      = input.inWater;
        context.speedPerTick = input.speedPerTick;
        context.nowMs        = nowMs;

        auto event = runtime.tryShoot(port_.eyePosition(), port_.lookDirection(), context);
        report.fired = event.fired;
        if (event.fired) {
            lastShotSucceeded_ = true;
            auto const owner = port_.localPlayerId();
            auto const interval = runtime.data().bullet.tracerCountInterval;
            bool tracer = gun::tracer::next(shotCounter_, interval);
            for (auto const& spec : event.projectiles) {
                auto projectile = gun::BallisticProjectile::spawn(
                    spec.bullet, spec.damage, spec.position, spec.velocity, owner);
                projectile.setTracer(tracer);
                projectiles_.push_back(std::move(projectile));
                ++report.projectilesSpawned;
            }
            auto const* entry = packs_.gun(*boundGun_);
            auto const* display = entry && entry->index.display
                ? packs_.gunDisplay(*entry->index.display) : nullptr;
            if (display) {
                auto const sound = display->sounds.find("shoot");
                if (sound != display->sounds.end())
                    port_.playSound(sound->second.toString(), port_.eyePosition());
            }
            port_.applyRecoil(event.recoilPitch, event.recoilYaw);
            if (event.overheated) port_.showMessage("Overheated");
        } else if (event.check != gun::ShotCheck::Ok && !gun::isReloading(runtime.reload().type)) {
            report.note = std::string("trigger: ") + describe(event.check);
        }
    }

    stepProjectiles(report);

    // Merge the session's state rather than replacing unrelated item metadata.
    auto stored = runtime.saveState();
    for (auto it = stored.begin(); it != stored.end(); ++it) nbt[it.key()] = it.value();
    lastStoredState_ = stored;
    port_.storeHeldGunNbt(nbt);
    return report;
}

void GunSession::stepProjectiles(TickReport& report) {
    for (auto& projectile : projectiles_) {
        if (!projectile.alive()) continue;
        gun::WorldSample world;
        auto const from = projectile.position();
        auto const to   = projectile.motion().next();
        world.block     = port_.clipBlocks(from, to);
        world.entities  = port_.entitiesAlong(from, to);

        auto const result = projectile.step(world);
        switch (result.kind) {
        case gun::BallisticResult::Kind::HitEntity:
            if (result.entity) {
                port_.damageEntity(*result.entity, projectile.shooter());
                ++report.entityHits;
            }
            break;
        case gun::BallisticResult::Kind::HitBlock:
            if (result.block && result.spawnHole) {
                port_.spawnHole(*result.block);
            }
            ++report.blockHits;
            break;
        case gun::BallisticResult::Kind::Expired:
            ++report.expired;
            break;
        default:
            break;
        }
    }
    // Drop everything that stopped: hits, blocks and expired bullets.
    projectiles_.erase(
        std::remove_if(projectiles_.begin(), projectiles_.end(),
            [](gun::BallisticProjectile const& projectile) { return !projectile.alive(); }),
        projectiles_.end());
}

std::string GunSession::statusLine() const {
    if (!runtime_) return "no gun";
    auto const& runtime = *runtime_;
    auto const& data = runtime.data();
    std::string line = boundGun_ ? boundGun_->toString() : std::string("?");
    line += " | mag ";
    line += std::to_string(runtime.ammo().magazine);
    line += "/";
    line += std::to_string(std::max(data.ammoAmount, 0));
    if (data.heat) {
        line += " | heat ";
        line += std::to_string(static_cast<int>(runtime.heat().amount));
    }
    if (gun::isReloading(runtime.reload().type)) {
        line += " | reloading ";
        line += std::to_string(runtime.reloadRemainingMs());
        line += "ms";
    }
    line += " | bullets ";
    line += std::to_string(projectiles_.size());
    return line;
}

} // namespace tacz::android
