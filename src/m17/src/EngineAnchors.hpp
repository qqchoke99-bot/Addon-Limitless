#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <string>

#include <glm/gtc/quaternion.hpp>

#include "GunRuntime.hpp"

namespace tacz::android {

// Verified anchors for Minecraft Bedrock 1.26.66.01_RC0 (arm64-v8a)
// BuildID[sha1]: e96ddd68541814923c35460f8b99f27a66c51232
struct AnchorSpec {
    const char* name;
    uintptr_t rva;
    std::array<uint8_t, 16> prologue;
};

struct AnchorReport {
    bool engineFound = false;
    bool buildIdMatched = false;
    uintptr_t engineBase = 0;
    bool screenViewRenderHooked = false;
    bool itemRendererHooked = false;
    bool heldItemBridgeReady = false;
    bool fovHooked = false;
    bool turnDeltaHooked = false;
    bool cameraBonesHooked = false;
    bool thirdPersonPoseHooked = false;
    bool skinHooked = false;
    bool crawlBboxHooked = false;
    bool renderItemHooked = false;
    bool gameTypeReady = false;
    bool packetBridgeReady = false;
    int verifiedPrologues = 0;
    int totalPrologues = 0;
};

class EngineAnchors {
public:
    using FrameCallback = std::function<void(
        const CarrierNbt& held,
        bool heldValid,
        bool inMenu,
        const PlayerKinematics& kin,
        const InventoryAmmoState& invAmmo
    )>;
    using IconResolveCallback = std::function<std::string(const CarrierNbt& item)>;
    using FovCallback = std::function<float(float origFov, bool variableFov)>;
    using CameraBoneCallback = std::function<glm::quat()>;
    using ThirdPersonPoseCallback = std::function<ThirdPersonPoseState()>;
    using PlayerSkinCallback = std::function<void(int width, int height, std::vector<uint8_t> rgba)>;

    // Third-person ItemInHandRenderer::renderItem interception. `world` is the
    // game's camera-space hand matrix from worldMatrixStack; `projection` is the
    // matching projectionMatrixStack top. Return true to suppress the vanilla draw.
    struct ThirdPersonItemView {
        std::string gunId;
        glm::mat4 world{1.0f};
        glm::mat4 projection{1.0f};
    };
    using ThirdPersonItemCallback = std::function<bool(const ThirdPersonItemView&)>;

    struct IconStats {
        uint64_t calls = 0;
        uint64_t taczSeen = 0;
        uint64_t replaced = 0;
    };

    struct NetStats {
        uint64_t commandsSent = 0;
        uint64_t serverCmdsHandled = 0;
        uint64_t scriptEventsExecuted = 0;
        uint64_t recoilApplied = 0;
        uint64_t cameraInjected = 0;
    };

    // Finds libminecraftpe.so, verifies ELF GNU BuildID and every known 16-byte prologue (log-only).
    AnchorReport probe();

    // Installs verified M2 + M5 + M6 + M8.1 + M9 + M10 detours (only when BuildID + prologues match).
    bool installHooks(
        FrameCallback onFrame,
        IconResolveCallback resolveIcon,
        FovCallback onFov = {},
        CameraBoneCallback onCameraBone = {},
        ThirdPersonPoseCallback onThirdPersonPose = {},
        PlayerSkinCallback onPlayerSkin = {},
        ThirdPersonItemCallback onThirdPersonItem = {}
    );
    // Register loaded pack gun IDs ("tacz:ak47" / "ak47"), ammo IDs ("tacz:762x39" / "ammo_762x39"),
    // and attachment IDs ("tacz:scope_acog_ta31" / "att_scope_acog_ta31") so per-item custom items
    // are recognized even when getRawNameId strips "tacz:".
    void registerKnownItemIds(
        const std::vector<std::string>& gunResourceIds,
        const std::vector<std::string>& ammoResourceIds,
        const std::vector<std::string>& attResourceIds = {}
    );
    void setCustomIconsEnabled(bool enabled);
    void setTurnSensitivityScale(float scale);
    void setCrawlState(bool overrideActive, bool gunHeld, bool crawling);
    void setInventoryAmmoQuery(std::string ammoId);
    void addPendingRecoil(float pitchDeg, float yawDeg);
    void clearPendingLook();
    void addPendingLook(float pitchDeg, float yawDeg);
    void queueServerCommand(std::string command);
    void removeHooks();

    // Milestone 12: Polls any pending native workbench open signal sent by scripts/main.js
    // via `scriptevent tacz:wb_open_{gun|ammo|att}`. Returns "" if none pending.
    [[nodiscard]] std::string consumePendingWorkbench();

    // Milestone 14: Polls hit/headshot/kill events sent by scripts/main.js via single-token
    // `scriptevent tacz:hf_{hit|hs|kill|hskill}` for authentic vanilla TaCZ KillAmount & HitMarker.
    struct HitFeedbackBatch {
        uint32_t hits = 0;
        uint32_t headshots = 0;
        uint32_t kills = 0;
        uint32_t headshotKills = 0;
        [[nodiscard]] bool any() const {
            return hits || headshots || kills || headshotKills;
        }
    };
    [[nodiscard]] HitFeedbackBatch consumeHitFeedback();

    [[nodiscard]] const AnchorReport& report() const { return mReport; }
    [[nodiscard]] IconStats iconStats() const;
    [[nodiscard]] NetStats netStats() const;
    // Camera perspective from Options::get(OptionID::ThirdPerson = 3):
    // 0 = FirstPerson, 1 = ThirdPersonBack, 2 = ThirdPersonFront.
    [[nodiscard]] int viewPerspective() const;

private:
    AnchorReport mReport{};
};

} // namespace tacz::android
