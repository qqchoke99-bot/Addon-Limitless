#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <glm/glm.hpp>

#include "gun/LaserColor.h"
#include "model/Animation.h"
#include "model/GeoModel.h"
#include "model/GunModelRules.h"
#include "model/RefitView.h"
#include "model/RigidGunModel.h"
#include "model/ScopeLens.h"
#include "model/ScopeWindow.h"
#include "model/ShellEjection.h"
#include "model/ViewTurnInertia.h"
#include "pack/AdsPreset.h"
#include "pack/GunDisplay.h"

namespace tacz::android {

struct RawRgbaTexture {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> rgba; // Straight RGBA8 (top-down row 0 -> GL v=0)
};

// Immutable decoded 3D caliber brass shell asset (cached per shell model+texture pair).
struct ShellModelAsset {
    uint64_t assetKey = 0;
    std::string modelId;
    model::GeoModel geo;
    model::RigidGunModel rigid;
    RawRgbaTexture texture;
};

// Immutable decoded 3D attachment asset (cached per attachment ID).
struct AttachmentModelAsset {
    uint64_t assetKey = 0;
    std::string attachmentId;
    model::GeoModel geo;
    model::RigidGunModel rigid;
    RawRgbaTexture texture;

    std::optional<std::array<float, 3>> mountOffset;
    std::string adapterNode;
    bool isScope = false;
    bool isSight = false;
    bool showMuzzle = false;
    bool showMount = true;
    int extendedMagLevel = 0;
    float idleScopeHeightAdjust = 0.0f;
    float muzzleFlashOffset = 0.0f;
    std::optional<std::vector<float>> zoom;
    std::optional<std::vector<float>> viewsFov;
    std::optional<std::vector<int>> views;

    std::vector<int> laserBones;
    std::optional<gun::laser::Config> laserConfig;

    // Milestone 9: parsed optic ocular slots (dual-optic scope/sight aware) & lens tint config
    std::vector<model::scope::OcularEntry> oculars;
    model::scope::ScopeLensConfig scopeLens;
};

// Immutable decoded 3D gun asset cached per display ID (uploaded lazily on the EGL thread).
struct GunModelAsset {
    uint64_t assetKey = 0;
    std::string displayId;
    model::GeoModel geo;
    model::RigidGunModel rigid;

    glm::mat4 idleView{1.0f};
    glm::mat4 ironView{1.0f};
    bool hasRefitWhole = false;
    glm::mat4 refitWhole{1.0f};
    std::array<glm::mat4, 6> refitViews{};
    std::array<int, 6> attachLocatorBones{-1, -1, -1, -1, -1, -1}; // scope, muzzle, stock, grip, laser, extended_mag
    std::optional<std::array<float, 3>> thirdPersonScale;
    std::array<std::vector<int>, 2> armPaths; // [0]=left, [1]=right
    int muzzleBone = -1;
    float muzzleScale = 0.75f;
    float idleModelFov = 70.0f;
    float zoomModelFov = 55.0f;
    float ironZoom = 1.2f;
    pack::AdsPreset ads = pack::legacyAdsPreset();
    bool enableTransparency = false;

    // Milestone 8: per-gun 3D brass shell ejection & built-in laser
    std::vector<int> shellWindows;
    std::optional<pack::ShellEjection> shellSettings;
    std::shared_ptr<const ShellModelAsset> shellAsset;
    int gunLaserBone = -1;
    std::optional<gun::laser::Config> gunLaserConfig;

    RawRgbaTexture gunTexture;
    RawRgbaTexture muzzleTexture; // optional; procedural star flash used when empty
};

struct RenderFrame3D {
    bool visible = false;
    bool thirdPerson = false;             // local third-person held-gun pass
    glm::mat4 thirdPersonHand{1.0f};      // raw camera-space hand matrix from renderItem
    glm::mat4 thirdPersonProjection{1.0f}; // matching world projectionMatrixStack top
    uint64_t gunSessionEpoch = 0;
    int64_t nowMs = 0;
    std::shared_ptr<const GunModelAsset> asset;
    animation::Pose pose;

    int ammo = 0;
    bool bulletInBarrel = false;
    float aimProgress = 0.0f;
    float recoilKick = 0.0f;
    float idleTime = 0.0f;
    float meleeProgress = -1.0f; // 0..1 for procedural bash fallback; <0 when idle or Lua clip active
    bool reloading = false;
    bool crawling = false;
    bool refitOpen = false;
    bool workbenchOpen = false;
    bool bgBlurEnabled = true;
    model::refitview::Snapshot refitSnapshot{};
    bool showMuzzleFlash = false;
    float muzzleAgeMs = 100.0f;
    float muzzleRotationDeg = 0.0f;
    float muzzleFlashScaleMul = 1.0f;
    float muzzleFlashOffset = 0.0f;
    bool worldCameraAnimActive = false;

    // Milestone 8: live 3D attachments, scope ADS view, camera turn inertia & brass shell events
    model::GunRenderState gunState{};
    std::array<std::shared_ptr<const AttachmentModelAsset>, 6> attachments;
    bool hasScopeAim = false;
    glm::mat4 scopeAimView{1.0f};
    int scopeViewIndex = 1;
    float activeZoomModelFov = 55.0f;
    float activeZoom = 1.2f;
    float idleScopeHeightAdjust = 0.0f;
    model::ViewTurnFrame viewTurn{};
    std::vector<model::shell::Request> newShells;

    // Milestone 14: authentic vanilla TaCZ first-person 3D tracer beams (upstream TracerCounter.h + HoleAssets.cpp)
    struct TracerRequest {
        glm::vec3 color{1.0f, 0.91f, 0.74f};
        float speed = 120.0f;
        float gravity = 0.08f;
        float spreadX = 0.0f;
        float spreadY = 0.0f;
        float size = 1.0f;
    };
    std::vector<TracerRequest> newTracers;
};

struct Renderer3DStats {
    bool hookInstalled = false;
    bool preUiHookInstalled = false;
    bool drewPreUi = false;
    bool enabled = true;
    bool armsEnabled = true;
    bool shellsEnabled = true;
    bool turnInertiaEnabled = true;
    bool laserEnabled = true;
    bool glReady = false;
    int viewportW = 0;
    int viewportH = 0;
    uint64_t framesDrawn = 0;
    uint32_t lastDrawCalls = 0;
    uint32_t lastTriangles = 0;
    uint32_t activeShells = 0;
    uint32_t drawnAttachments = 0;
    std::string loadedModel;
};

// OpenGL ES 3.0 first-person 3D gun renderer hooked pre-UI (with eglSwapBuffers fallback).
// Renders gun, 3D attachments, tactical arms, spinning 3D brass shells, additive laser beams,
// and muzzle flash into a dedicated RGBA8+DEPTH24 offscreen FBO, then alpha-composites onto
// RenderDragon's framebuffer with full GLES state save & restore.
class GunRenderer3D {
public:
    using SnapshotFn = std::function<RenderFrame3D()>;

    GunRenderer3D();
    ~GunRenderer3D();

    GunRenderer3D(const GunRenderer3D&) = delete;
    GunRenderer3D& operator=(const GunRenderer3D&) = delete;

    bool installHook(SnapshotFn provider);
    void removeHook();

    void setEnabled(bool enabled);
    void setArmsEnabled(bool enabled);
    void setShellsEnabled(bool enabled);
    void setTurnInertiaEnabled(bool enabled);
    void setLaserEnabled(bool enabled);
    void setLaserColorOverride(int rgb24); // -1 = Pack Default; 0x00RRGGBB = custom tactical laser beam color (upstream LaserColor.h)
    void setSyncArmSkinEnabled(bool enabled);
    void setDynamicLightingEnabled(bool enabled);
    void setScopeThermalEnabled(bool enabled);
    void setThermalModeOverride(int mode); // 0=Auto, 1=WhiteHot, 2=BlackHot, 3=Ironbow, 4=NvgGreen, 5=NvgWhite
    void setExperimentalScopeLensEnabled(bool enabled);
    void setPlayerSkin(int width, int height, std::vector<uint8_t> rgba);
    [[nodiscard]] bool hasSyncedPlayerSkin() const;
    void setInMenu(bool inMenu);
    void setInWorld(bool inWorld);
    void setFirstPerson(bool firstPerson);

    [[nodiscard]] Renderer3DStats stats() const;

    struct Impl;

private:
    std::unique_ptr<Impl> mImpl;
};

} // namespace tacz::android
