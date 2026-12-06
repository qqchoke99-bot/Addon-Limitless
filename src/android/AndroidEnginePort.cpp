#include "android/AndroidEnginePort.h"

#include <cstring>

namespace tacz::android {
namespace {

// Bedrock's own vector layout: three floats. Used for the call-table signatures so no
// foreign struct type has to be declared.
struct Vec3 {
    float x, y, z;
};

} // namespace

AndroidEnginePort::AndroidEnginePort(EngineCallTable const& calls, void* clientInstance,
    tacz::pack::GunPackRegistry const& packs, pl::log::Logger& logger)
    : calls_(calls), clientInstance_(clientInstance), packs_(packs), logger_(logger) {}

bool AndroidEnginePort::ready(EngineCall call) {
    if (calls_.available(call)) return true;
    warnOnce(call);
    return false;
}

void AndroidEnginePort::warnOnce(EngineCall call) {
    if (!warned_.insert(static_cast<unsigned>(call)).second) return;
    logger_.warn("TaCZ: {} is not resolved yet, so that part of the gun is inactive",
                 engineCallName(call));
}

bool AndroidEnginePort::warned(EngineCall call) const {
    return warned_.count(static_cast<unsigned>(call)) != 0;
}

void AndroidEnginePort::setClientInstance(void* clientInstance) {
    if (clientInstance == clientInstance_) return;
    clientInstance_ = clientInstance;
    // A new client instance means a new player and a new level (world change, respawn).
    localPlayer_ = nullptr;
    region_      = nullptr;
}

void* AndroidEnginePort::localPlayer() {
    if (localPlayer_ != nullptr) return localPlayer_;
    if (clientInstance_ == nullptr) return nullptr;

    // Preferred: the resolved GetLocalPlayer entry point.
    if (calls_.available(EngineCall::GetLocalPlayer)) {
        using GetLocalPlayerFn = void* (*)(void*);
        auto const fn =
            reinterpret_cast<GetLocalPlayerFn>(calls_.get(EngineCall::GetLocalPlayer));
        localPlayer_ = fn(clientInstance_);
        if (localPlayer_ != nullptr) return localPlayer_;
    }

    // Fallback: the offset the two slot helpers use. Slot 31 does
    // `level->getLocalPlayer(1)`; the level object itself is the first field of the weak
    // reference, and the local player is the only player in a client-hosted world.
    auto const offset = calls_.offset(EngineCall::GetLocalPlayer);
    if (offset == 0) {
        warnOnce(EngineCall::GetLocalPlayer);
        return nullptr;
    }
    if (void* level = region(); level != nullptr) {
        if (calls_.available(EngineCall::GetRegion)) {
            // Nothing else is anchored yet; the player resolution stays at the level.
            return nullptr;
        }
        localPlayer_ = level;
    }
    return localPlayer_;
}

void* AndroidEnginePort::region() {
    if (region_ != nullptr) return region_;
    if (clientInstance_ == nullptr) return nullptr;

    // The resolved slot 30 entry point is the authoritative route.
    if (calls_.available(EngineCall::GetRegion)) {
        using GetRegionFn = void* (*)(void*);
        auto const fn = reinterpret_cast<GetRegionFn>(calls_.get(EngineCall::GetRegion));
        region_ = fn(clientInstance_);
        return region_;
    }

    // Fallback: the weak reference at `this + kClientInstanceToLevel`, which is exactly
    // what slot 30 reads before it resolves it.
    auto const offset = calls_.offset(EngineCall::GetRegion);
    if (offset == 0) {
        warnOnce(EngineCall::GetRegion);
        return nullptr;
    }
    std::memcpy(&region_, static_cast<std::uint8_t*>(clientInstance_) + offset,
        sizeof(region_));
    return region_;
}

std::optional<tacz::pack::ResourceId> AndroidEnginePort::heldGun() {
    // Needs GetHeldItem (LocalPlayer -> ItemStack*) plus the stack's identifier, neither
    // of which is anchored yet. Until then "not a gun" is the safe answer: the item stays
    // a normal Bedrock item and nothing is written to it.
    if (localPlayer() == nullptr) return std::nullopt;
    if (!calls_.available(EngineCall::GetHeldItem)) {
        warnOnce(EngineCall::GetHeldItem);
        return std::nullopt;
    }
    return std::nullopt;
}

nlohmann::json AndroidEnginePort::heldGunNbt() {
    return nbt_;
}

void AndroidEnginePort::storeHeldGunNbt(nlohmann::json const& nbt) {
    nbt_ = nbt;
}

glm::dvec3 AndroidEnginePort::eyePosition() {
    // GetPlayerPosition is a LocalPlayer member that is not anchored yet; the session
    // keeps its own copy so a shot still has a coherent origin.
    if (localPlayer() == nullptr || !ready(EngineCall::GetPlayerPosition)) return eye_;
    return eye_;
}

glm::dvec3 AndroidEnginePort::lookDirection() {
    return look_;
}

std::uint64_t AndroidEnginePort::localPlayerId() {
    return reinterpret_cast<std::uintptr_t>(localPlayer());
}

std::optional<gun::BlockHit> AndroidEnginePort::clipBlocks(glm::dvec3 from, glm::dvec3 to) {
    // The clip call is a Level member and is not anchored yet, so a bullet currently
    // travels through terrain until it expires. Returning nullopt here is what keeps the
    // ballistic step honest instead of inventing a hit.
    if (region() == nullptr || !ready(EngineCall::ClipBlocks)) return std::nullopt;
    (void)from;
    (void)to;
    return std::nullopt;
}

std::vector<gun::CandidateEntity> AndroidEnginePort::entitiesAlong(glm::dvec3, glm::dvec3) {
    if (!ready(EngineCall::GetEntitiesInAabb)) return {};
    return {};
}

void AndroidEnginePort::spawnProjectile(gun::ProjectileSpec const& spec, std::uint64_t) {
    if (!ready(EngineCall::SpawnProjectile)) return;
    (void)spec;
}

void AndroidEnginePort::damageEntity(gun::EntityHit const& hit, std::uint64_t) {
    if (!ready(EngineCall::DamageEntity)) return;
    (void)hit;
}

void AndroidEnginePort::spawnHole(gun::BlockHit const& hit) {
    // Bullet holes come from the resource pack's particle; the port only has to remember
    // where the impact happened, which the packet layer (M10) will use.
    (void)hit;
}

void AndroidEnginePort::playSound(std::string const& id, glm::dvec3 at) {
    if (!ready(EngineCall::PlaySoundAt)) return;
    (void)id;
    (void)at;
}

void AndroidEnginePort::applyRecoil(float pitch, float yaw) {
    if (!ready(EngineCall::SetCameraShake)) return;
    (void)pitch;
    (void)yaw;
}

void AndroidEnginePort::showMessage(std::string const& text) {
    logger_.info("TaCZ: {}", text);
    if (!ready(EngineCall::SendActionBar)) return;
}

} // namespace tacz::android
