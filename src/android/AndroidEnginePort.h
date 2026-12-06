// The device implementation of `EnginePort`.
//
// Every method is a call through `EngineCallTable`. Calls whose entry point was not
// resolved log once and then do nothing, so the session keeps running (the gun still
// fires, the ammo still counts) even when a service is missing — which is what happens
// until each offset is verified on the device.

#pragma once

#include <cstdint>
#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

#include <pl/Logger.hpp>

#include "android/EnginePorts.h"
#include "android/GunSession.h"
#include "pack/GunPackLoader.h"

namespace tacz::android {

class AndroidEnginePort final : public EnginePort {
public:
    AndroidEnginePort(EngineCallTable const& calls, void* clientInstance,
        tacz::pack::GunPackRegistry const& packs, pl::log::Logger& logger);

    // 1.26.62.01_RC0: vtable slots 30 and 31 both read a weak reference at
    // `this + 0x240` (slot 30 returns it, slot 31 follows one more pointer). The offset
    // lives in the port so the path can be unit-tested without the engine.
    static constexpr std::uintptr_t kClientInstanceToLevel = 0x240;

    // The client instance pointer changes with the level; the tick hook hands us the
    // current one every frame.
    void setClientInstance(void* clientInstance);
    // The local player is resolved from the client instance through the call table and
    // cached; setting it directly is for tests.
    void setLocalPlayer(void* player) { localPlayer_ = player; }

    std::optional<tacz::pack::ResourceId> heldGun() override;
    nlohmann::json heldGunNbt() override;
    void storeHeldGunNbt(nlohmann::json const& nbt) override;

    glm::dvec3 eyePosition() override;
    glm::dvec3 lookDirection() override;
    std::uint64_t localPlayerId() override;

    std::optional<gun::BlockHit> clipBlocks(glm::dvec3 from, glm::dvec3 to) override;
    std::vector<gun::CandidateEntity> entitiesAlong(glm::dvec3 from, glm::dvec3 to) override;

    // Test hooks for the offset path: a player object is the first field of the weak
    // reference at `kClientInstanceToLevel`, and a synthetic position lets the session
    // shoot from somewhere real until the position call is anchored.
    void setLocalPlayerForTest(void* player) { localPlayer_ = player; }
    void setEyeAndLook(glm::dvec3 eye, glm::dvec3 look) { eye_ = eye; look_ = look; }
    [[nodiscard]] void const* resolvedPlayer() const { return localPlayer_; }
    [[nodiscard]] void const* resolvedLevel() const { return region_; }

    void spawnProjectile(gun::ProjectileSpec const& spec, std::uint64_t owner) override;
    void damageEntity(gun::EntityHit const& hit, std::uint64_t owner) override;
    void spawnHole(gun::BlockHit const& hit) override;
    void playSound(std::string const& id, glm::dvec3 at) override;
    void applyRecoil(float pitch, float yaw) override;
    void showMessage(std::string const& text) override;

    // Set when a call was attempted but its entry point is missing, so the session can
    // report a single line per missing feature instead of one per shot.
    [[nodiscard]] bool warned(EngineCall call) const;

private:
    void warnOnce(EngineCall call);
    [[nodiscard]] bool ready(EngineCall call);
    [[nodiscard]] void* localPlayer();
    [[nodiscard]] void* region();

    EngineCallTable const&              calls_;
    void*                               clientInstance_ = nullptr;
    void*                               localPlayer_    = nullptr;
    void*                               region_         = nullptr;
    tacz::pack::GunPackRegistry const&  packs_;
    pl::log::Logger&                    logger_;
    std::unordered_set<unsigned>        warned_;
    nlohmann::json                      nbt_ = nlohmann::json::object();
    glm::dvec3                          eye_ { 0, 0, 0 };
    glm::dvec3                          look_ { 0, 0, 1 };
};

} // namespace tacz::android
