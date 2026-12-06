#include "android/GunSession.h"

#include <algorithm>
#include <limits>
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
    burstRemaining_ = 0;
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
            burstRemaining_ = 0;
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

    // Do not change reload/mode while a burst is still in flight. External mode
    // changes invalidate pending shots rather than sending rounds from a different mode.
    if (runtime.fireMode() != tacz::pack::FireMode::Burst) burstRemaining_ = 0;

    // --- reload -------------------------------------------------------------------
    if (input.reload && !burstRemaining_) {
        report.startedReload = runtime.startReload(nowMs);
        if (!report.startedReload) report.note = "reload refused";
    }
    bool feedAttempted = false;
    bool feedRejected = false;
    auto const reloadFinished = runtime.tick(nowMs, input.inWater, [&](gun::ReloadFeedRequest const& request) {
        feedAttempted = true;
        auto result = port_.commitReloadFeed(request);
        feedRejected = !result || result->magazine < 0 || result->magazine > request.capacity;
        return result;
    });
    if (feedRejected) {
        // The selected stack or inventory may have changed. Do not shoot or write
        // our earlier NBT snapshot back over the authoritative state; force a
        // fresh binding next tick instead.
        runtime_.reset(); boundGun_.reset(); boundSlot_.reset(); lastStoredState_.reset();
        burstRemaining_ = 0; lastShotSucceeded_ = false;
        report.note = "reload transaction unavailable or rejected";
        stepProjectiles(report);
        return report;
    }
    if (feedAttempted) {
        // The transaction may have updated other metadata; never merge against
        // the snapshot taken before it committed.
        nbt = port_.heldGunNbt();
        if (!nbt.is_object()) nbt = nlohmann::json::object();
    }
    if (reloadFinished) {
        report.finishedReload = true;
        port_.showMessage("Reload complete");
    }

    if (input.fireSelect && !burstRemaining_) {
        auto mode = runtime.cycleFireMode();
        report.note = mode == tacz::pack::FireMode::Auto  ? "fire mode: auto"
                    : mode == tacz::pack::FireMode::Semi  ? "fire mode: semi"
                                                          : "fire mode: burst";
    }

    // Auto reload is opt-in and starts on release when the gun is actually empty.
    // The engine must still implement atomic reserve/held-stack transactions.
    auto const bolt = runtime.data().bolt.value_or(tacz::pack::Bolt::OpenBolt);
    if (input.autoReload && !burstRemaining_ && !triggerActive &&
        gun::availableRounds(bolt, runtime.ammo()) < 1 && !report.startedReload) {
        report.startedReload = runtime.startReload(nowMs);
    }

    // --- trigger and burst rounds -------------------------------------------------
    gun::PlayerGunContext context;
    context.aiming       = input.aiming;
    context.sneaking     = input.sneaking;
    context.crawling     = input.crawling;
    context.sprinting    = input.sprinting;
    context.onGround     = input.onGround;
    context.inWater      = input.inWater;
    context.speedPerTick = input.speedPerTick;
    context.nowMs        = nowMs;

    auto emit = [&](gun::ShotEvent const& event) {
        report.fired = true;
        auto const owner = port_.localPlayerId();
        bool tracer = gun::tracer::next(shotCounter_, runtime.data().bullet.tracerCountInterval);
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
    };

    bool inventoryRejected = false;
    bool inventoryCommitted = false;
    auto commitInventory = [&](gun::InventoryShotRequest const& request) {
        auto result = port_.commitInventoryShot(request);
        if (!result || result->after.magazine < 0 || result->reserveConsumed < 0 ||
            (result->check != gun::ShotCheck::Ok && result->check != gun::ShotCheck::NoAmmo &&
             result->check != gun::ShotCheck::NeedBolt)) inventoryRejected = true;
        if (result && result->check == gun::ShotCheck::Ok) inventoryCommitted = true;
        return result;
    };

    // A late tick may need several rounds, but a corrupt pack cannot schedule an
    // unbounded loop. Strict > matches CycleTasks' period comparison.
    while (burstRemaining_ > 0 && nowMs > nextBurstMs_) {
        auto event = runtime.tryBurstFollowUp(port_.eyePosition(), port_.lookDirection(),
                                               context, burstInaccuracy_, commitInventory);
        if (!event.fired) { burstRemaining_ = 0; break; }
        emit(event);
        --burstRemaining_;
        if (nextBurstMs_ > std::numeric_limits<std::int64_t>::max() - burstPeriodMs_) {
            burstRemaining_ = 0;
            break;
        }
        nextBurstMs_ += burstPeriodMs_;
    }

    if (!inventoryRejected && !burstRemaining_ && triggerActive &&
        (gun::firesContinuously(runtime.data(), runtime.fireMode()) || !lastShotSucceeded_)) {
        auto event = runtime.tryShoot(port_.eyePosition(), port_.lookDirection(), context, commitInventory);
        if (event.fired) {
            lastShotSucceeded_ = true;
            emit(event);
            if (runtime.fireMode() == tacz::pack::FireMode::Burst) {
                burstRemaining_ = std::clamp(runtime.data().burst.count, 1, 256) - 1;
                burstPeriodMs_ = std::max<std::int64_t>(gun::burstShootIntervalMs(runtime.data()), 1);
                burstInaccuracy_ = event.inaccuracy;
                if (nowMs > std::numeric_limits<std::int64_t>::max() - burstPeriodMs_)
                    burstRemaining_ = 0;
                else nextBurstMs_ = nowMs + burstPeriodMs_;
            }
        } else if (event.check != gun::ShotCheck::Ok && !gun::isReloading(runtime.reload().type)) {
            report.note = std::string("trigger: ") + describe(event.check);
        }
    }

    if (inventoryRejected) {
        runtime_.reset(); boundGun_.reset(); boundSlot_.reset(); lastStoredState_.reset();
        burstRemaining_ = 0; lastShotSucceeded_ = false;
        report.note = "inventory shot transaction unavailable or rejected";
        stepProjectiles(report);
        return report;
    }
    if (inventoryCommitted) {
        nbt = port_.heldGunNbt();
        if (!nbt.is_object()) nbt = nlohmann::json::object();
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
