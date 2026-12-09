#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "GunRenderer3D.hpp"
#include "gun/AllowAttachment.h"
#include "gun/AttachmentEffects.h"
#include "gun/HeatRules.h"
#include "gun/InstalledAttachments.h"
#include "gun/Reload.h"
#include "lua/AnimationStateMachine.h"
#include "lua/GunLogic.h"
#include "lua/ScriptApi.h"
#include "model/Aiming.h"
#include "model/Animation.h"
#include "model/CameraRecoil.h"
#include "model/FunctionalBones.h"
#include "model/GunHud.h"
#include "model/KillAmount.h"
#include "model/RefitView.h"
#include "model/ShellEjection.h"
#include "model/ViewTurnInertia.h"
#include "pack/AttachmentAssets.h"
#include "pack/GunPackLoader.h"

namespace tacz::android {

struct PlayerKinematics {
    bool valid = false;
    float posX = 0.0f;
    float posY = 0.0f;
    float posZ = 0.0f;
    bool hasPosPrev = false;
    float prevPosX = 0.0f;
    float prevPosY = 0.0f;
    float prevPosZ = 0.0f;
    float velX = 0.0f;
    float velY = 0.0f;
    float velZ = 0.0f;
    float aabbHeight = 1.8f;
    float pitchDeg = 0.0f;
    float yawDeg = 0.0f;
    int gameType = -1; // 0=Survival, 1=Creative, 2=Adventure, 6=Spectator, -1=unknown
};

struct AmmoSlotEntry {
    int slot = -1;
    int count = 0;
};

struct InventoryAmmoState {
    bool valid = false;
    std::string queriedAmmoId;
    int totalCount = 0;
    bool creativeBox = false;
    std::vector<AmmoSlotEntry> slots; // loose tacz:ammo slots matching queriedAmmoId
    // Milestone 10: owned attachment counts in main inventory ("tacz:<id>" -> total count)
    std::unordered_map<std::string, int> ownedAttachments;
    // Milestone 12: general main-inventory item counts for live Workbench recipe crafting checks
    std::unordered_map<std::string, int> itemCounts;
};

// Milestone 10: Upstream-aligned runtime config (ClientConfig + ServerGameplayConfig),
// strictly omitting keyboard & mouse hotkey/input settings for Android touch play.
struct AndroidTaczConfig {
    // Touch Controls
    bool fireDragLook = true;                // M16: aim by dragging the firing finger
    float fireDragSensitivity = 1.0f;        // screen-width normalized, 0.25..2.0
    bool holdToAim = false;                  // false = Tap Toggle (default mobile friendly), true = Hold to Aim
    bool holdToCrawl = false;                // false = Tap Toggle, true = Hold to Crawl
    bool autoReload = false;                 // automatically reload when empty on fire/finish
    float zoomSensitivityMult = 0.50f;       // upstream zoomSensitivityBaseMultiplier (0.1..1.5)
    float screenDistanceCoeff = 0.70f;       // upstream screenDistanceCoefficient (0.3..1.5)

    // HUD & Display
    bool killAmountEnable = true;            // upstream killAmountEnable
    float killAmountDurationSec = 3.0f;      // upstream killAmountDurationSecond
    bool hitMarkerEnable = true;             // show crisp hit/headshot/kill actionbar feedback
    std::string crosshairType = "dot";       // dot / cross / circle / square / diamond / none
    bool fpBulletTracer = true;              // upstream firstPersonBulletTracerEnable
    int damageCounterResetSec = 5;           // upstream damageCounterResetTime (1..30s)

    // Gameplay & Ballistics (synced to BP script via /scriptevent tacz:cfg)
    bool survivalAttLock = true;             // M10: lock unowned Refit attachments in Survival
    bool creativeConsumeAmmo = false;        // upstream creativePlayerConsumeAmmo
    bool autoReloadRespawn = false;          // upstream autoReloadWhenRespawn
    bool enableCrawl = true;                 // upstream enableCrawl
    bool airborneInaccuracy = true;          // upstream useHipFireInaccuracyWhileAirborne
    bool destroyGlass = true;                // upstream ammoDestroyGlass
    bool explosiveBreaksBlocks = false;      // upstream explosiveAmmoDestroysBlock
    bool igniteBlock = true;                 // upstream explosiveAmmoIgnitesBlock
    bool igniteEntity = true;                // upstream explosiveAmmoIgnitesEntity
    float damageBaseMult = 1.0f;             // upstream damageBaseMultiplier (0.2..5.0)
    float headshotBaseMult = 1.0f;           // upstream headShotBaseMultiplier (0.5..4.0)
    float armorIgnoreBaseMult = 1.0f;        // upstream armorIgnoreBaseMultiplier (0.0..2.0)
    float bulletSpeedMult = 1.0f;            // upstream globalBulletSpeedModifier (0.25..3.0)
    int soundAlertDistance = 64;             // upstream gunSoundDistance / mob alert radius
    int targetSoundDistance = 128;           // upstream targetSoundDistance
    float gunHurtBobMult = 0.25f;            // upstream gunHurtBobMultiplier
    int maxConcurrentSounds = 16;            // upstream soundConcurrency
    float masterVolume = 1.0f;               // audio gain (0.0..1.5)

    // M11: HUD & Touch Button Layout / Opacity Customization
    float ammoHudX = -1.0f;                  // -1 = default bottom-right; [0..1] normalized top-left X
    float ammoHudY = -1.0f;                  // -1 = default bottom-right; [0..1] normalized top-left Y
    float ammoHudScale = 1.0f;               // 0.50 .. 1.80
    float ammoHudOpacity = 1.0f;             // 0.15 .. 1.00
    float refitHudX = -1.0f;                 // -1 = default top-right; [0..1] normalized top-left X
    float refitHudY = -1.0f;                 // -1 = default top-right; [0..1] normalized top-left Y
    float refitHudScale = 1.0f;              // 0.60 .. 1.50
    float refitHudOpacity = 1.0f;            // 0.20 .. 1.00
    float buttonOpacity = 1.0f;              // 0.15 .. 1.00 (applies to all 8 touch buttons)
    float buttonScale = 1.0f;                // 0.60 .. 1.60 (applies to all 8 touch buttons)
    bool showButtons = true;                 // M13: native HudOverlay touch buttons (zero-flicker contextual hiding)
    bool autoHideButtons = true;             // M15: hide all 8 touch buttons when unequipping a gun; visible while holding a gun or inside HUD Editor
    // M13: Per-button normalized top-left positions (-1 = ergonomic default; [0..1] across exact 0..(sw-bw))
    // Order: 0=fire, 1=aim, 2=reload, 3=mode, 4=inspect, 5=refit, 6=melee, 7=prone
    std::array<float, 8> btnX{-1.f, -1.f, -1.f, -1.f, -1.f, -1.f, -1.f, -1.f};
    std::array<float, 8> btnY{-1.f, -1.f, -1.f, -1.f, -1.f, -1.f, -1.f, -1.f};
    bool hudEditMode = false;                // Live on-screen drag / resize / opacity editor
    bool refitBgBlur = true;                 // Frosted-glass world background blur during Refit / Workbench
    // M15 Bonus (upstream gun/LaserColor.h): customizable tactical laser beam color
    std::string laserColorPreset = "default"; // default|red|green|blue|cyan|gold|violet|pink|white|custom
    float laserHue = 0.0f;                    // [0.0..1.0] HSV hue when laserColorPreset == "custom"
};

enum class CarrierKind {
    None,
    Gun,
    Ammo,
    Attachment,
    AmmoBox,
    TargetMinecart,
};

struct CarrierNbt {
    CarrierKind kind = CarrierKind::None;
    std::string rawName;
    std::string gunId;
    std::string ammoId;
    std::string attachmentId;
    bool hasAmmoCount = false;
    int ammoCount = 0;
    bool hasFireMode = false;
    std::string fireMode;
    bool hasBarrel = false;
    bool bulletInBarrel = false;
};

struct DecodedImage {
    std::string id;
    int width = 0;
    int height = 0;
    std::vector<uint8_t> rgba; // Premultiplied RGBA for Android Bitmap.Config.ARGB_8888
};

struct PackStats {
    size_t packs = 0;
    size_t guns = 0;
    size_t ammos = 0;
    size_t attachments = 0;
    size_t recipes = 0;
    size_t blocks = 0;
    size_t luaDataScripts = 0;
    size_t luaAssetScripts = 0;
    std::string loadedFrom;
    std::vector<std::string> warnings;
};

struct HudSnapshot {
    uint64_t inputEpoch = 0;
    uint64_t revision = 0;
    bool hasGun = false;
    bool hudVisible = true;
    bool holdOnlyHud = true;
    bool holdingGun = false;
    bool boundToNbt = false;
    bool bridgeActive = false;
    bool refitOpen = false;
    bool aimToggleMode = true;

    std::string gunId;
    std::string gunName;
    std::string gunType;
    std::string ammoId;
    std::string ammoName;
    std::string hudImageId;
    int hudImageW = 0;
    int hudImageH = 0;
    size_t gunIndex = 0;
    size_t gunCount = 0;

    int ammo = 0;
    int maxAmmo = 0;
    bool inventoryFeed = false;
    bool creativeAmmo = false;
    bool hasBulletInBarrel = false;
    bool closedBolt = false;
    std::string fireMode = "AUTO";

    bool firing = false;
    bool aiming = false;
    float aimProgress = 0.0f;
    bool reloading = false;
    bool emptyReload = false;
    float reloadProgress = 0.0f;
    bool inspecting = false;
    bool meleeing = false;
    bool crawling = false;
    bool hasHeat = false;
    bool overheated = false;
    float heatProgress = 0.0f;
    bool hideCrosshair = false;

    float recoilKick = 0.0f;
    float damage = 0.0f;
    float speed = 0.0f;
    int rpm = 0;
    int pierce = 1;
    std::vector<std::string> allowedAttachments;

    std::string lastTrigger;
    std::string lastSound;
    size_t activePoseBones = 0;
    bool luaReady = false;
    int shotsFired = 0;

    // Populated by Main.cpp for live M2/M3/M4/M5 inspector telemetry
    bool render3dReady = false;
    bool render3dPreUi = false;
    uint32_t render3dTris = 0;
    uint64_t audioPlayed = 0;
    bool audioStreamReady = false;
    uint64_t iconCalls = 0;
    uint64_t iconsReplaced = 0;
    bool fovHooked = false;
    bool recoilHooked = false;
    bool cameraBonesHooked = false;
    bool crawlHooked = false;
    bool packetReady = false;
    uint64_t commandsSent = 0;
    uint64_t serverCmdsHandled = 0;
    uint64_t scriptEventsExecuted = 0;
    uint64_t cameraInjected = 0;
    float currentWorldFov = 70.0f;
    std::string moveState = "idle";

    // Milestone 8/9: live 3D attachments, optical reticle & touchscreen Refit state
    struct RefitSlotInfo {
        std::string key;       // "scope", "muzzle", ...
        std::string badge;     // "SCP", "MUZ", ...
        bool allowed = false;
        bool installed = false;
        bool builtin = false;
        std::string attId;
        std::string attName;
        std::string iconImageId; // Registered pl::modmenu image ID for installed attachment slot PNG
        int compatCount = 0;   // excluding "None"
        int selectedIdx = 0;   // 0 = None, 1..compatCount = installed index
    };
    struct RefitEntryInfo {
        std::string attId;
        std::string attName;
        std::string iconImageId;
        bool installed = false;
        bool builtin = false;
        bool owned = true;
        int ownedCount = 0;
        bool locked = false;
    };
    int refitSlot = -1; // -1 = whole gun overview, 0..5 = active attachment slot
    int refitPage = 0;  // 0-based page for active slot's dropdown list
    std::array<RefitSlotInfo, 6> refitSlots{};
    std::vector<RefitEntryInfo> refitEntries; // compatible attachments for refitSlot
    int reserveAmmo = 0;      // Survival inventory count of matching ammo item
    bool infiniteAmmo = false; // reload.infinite or creative ammo box
    bool isCreative = true;
    bool creativeConsumeAmmo = false;
    bool survivalAttLock = true;
    bool skinSynced = false;
    int creativeTabsCount = 0;
    std::string crosshairType = "dot";
    std::string refitNotice;  // short transient warning (e.g. "Locked - craft/obtain in Survival")
    // M11: HUD layout / opacity snapshot
    float ammoHudX = -1.0f;
    float ammoHudY = -1.0f;
    float ammoHudScale = 1.0f;
    float ammoHudOpacity = 1.0f;
    float refitHudX = -1.0f;
    float refitHudY = -1.0f;
    float refitHudScale = 1.0f;
    float refitHudOpacity = 1.0f;
    float buttonScale = 1.0f;
    float buttonOpacity = 1.0f;
    bool showButtons = true;
    bool autoHideButtons = true;
    bool fireDragLook = true;
    float fireDragSensitivity = 1.0f;
    std::array<float, 8> btnX{-1.f, -1.f, -1.f, -1.f, -1.f, -1.f, -1.f, -1.f};
    std::array<float, 8> btnY{-1.f, -1.f, -1.f, -1.f, -1.f, -1.f, -1.f, -1.f};
    bool hudEditMode = false;
    bool launcherHudEditor = false; // M15: true while LeviLauncher's built-in HUD Editor is open
    bool refitBgBlur = true;
    bool ammoPercent = false;  // display.ammoPercent (e.g. 000%)
    bool lowAmmo = false;      // M14: exact upstream GunHud.h lowAmmo(ammo, maxAmmo) warning

    // M15 Bonus (upstream model/GunDiagram.h): live base vs modified weapon stats diagram in Refit
    struct GunDiagramStats {
        bool valid = false;
        float baseDamage = 0.0f, effDamage = 0.0f;
        int baseRpm = 0, effRpm = 0;
        int baseMag = 0, effMag = 0;
        float baseAds = 0.2f, effAds = 0.2f;
        float baseSpeed = 120.0f, effSpeed = 120.0f;
        float baseSpreadHip = 2.0f, effSpreadHip = 2.0f;
        float baseSpreadAim = 0.25f, effSpreadAim = 0.25f;
        float recoilPitchMul = 1.0f, recoilYawMul = 1.0f;
        float baseHeadshot = 1.5f, effHeadshot = 1.5f;
        float baseArmorIgnore = 0.0f, effArmorIgnore = 0.0f;
        int basePierce = 1, effPierce = 1;
        float weight = 0.0f;
        float sprintTime = 0.2f;
        float zoom = 1.0f;
        bool silenced = false;
    };
    bool refitShowStats = false;
    GunDiagramStats diagram{};

    // Milestone 14: Authentic vanilla TaCZ KillAmount ("☠ x 01") & HitMarker (hit_marker.png)
    bool killVisible = false;
    std::string killText;
    uint32_t killRgb24 = 0xFFFFFFu;
    float killAlpha = 0.0f;
    float killPopScale = 1.0f;
    bool hitMarkerEnable = true;
    float hitMarkerAlpha = 0.0f;
    float hitMarkerOffset = 4.0f;
    bool hitMarkerRed = false;

    // Milestone 12/13: Authentic upstream Gun Smith Table / Ammo / Attachment Workbench UI state
    struct WbIngredientInfo {
        std::string itemId;      // canonical id (e.g. "minecraft:iron_ingot")
        std::string iconImageId; // crisp 4x nearest-neighbor 16x16 pixel-art icon ("tacz.ing.*")
        std::string label;       // human name ("Iron Ingot")
        int need = 1;            // per-batch count * activeBatch
        int have = 0;            // player inventory count (Creative ignores)
        bool enough = true;
    };
    struct WbRecipeInfo {
        std::string recipeId;    // e.g. "tacz:gun/ak47"
        std::string resultId;    // e.g. "tacz:ak47"
        std::string name;        // localized plain name ("AKM")
        std::string group;       // e.g. "rifle", "pistol", "scope", "ammo"
        std::string iconImageId; // registered pl::modmenu image ID
        int count = 1;           // output stack count per craft
        bool craftable = true;
        // Preview stats (populated for guns/attachments/ammo)
        std::string subtitle;    // e.g. "7.62x39mm • RIFLE" or "SCOPE • x4.0"
        std::string desc;
        float damage = 0.0f;
        int rpm = 0;
        int mag = 0;
        float adsSec = 0.0f;
        float speed = 0.0f;
        std::vector<WbIngredientInfo> ingredients;
    };
    struct WbTabInfo {
        std::string group;       // e.g. "all", "pistol", "rifle", ...
        std::string label;       // short badge label ("ALL", "AR", "SMG", ...)
        std::string fullName;    // full display title ("Rifle", "Pistol", ...)
        std::string iconImageId; // representative slot PNG
        int count = 0;
    };
    bool workbenchOpen = false;
    std::string workbenchKind;      // "gun", "ammo", "attachment"
    std::string workbenchTitle;     // "Gun Smith Table", "Ammo Workbench", "Attachment Workbench"
    int workbenchTabIdx = 0;        // index into workbenchTabs
    int workbenchTabPage = 0;       // horizontal tab page offset
    int workbenchRecipeIdx = 0;     // selected index within filtered workbenchRecipes
    int workbenchScroll = 0;        // first visible row in filtered workbenchRecipes
    int workbenchBatch = 1;         // 1 for guns, 1..16 for ammo, 1..8 for attachments
    int workbenchBatchMax = 1;
    int workbenchPreviewScale = 70; // upstream GunSmithTableScreen previewScale (30..170, default 70)
    bool workbenchOnlyCraftable = false;
    bool workbenchShowInfo = false;
    std::string workbenchPackName;
    std::string workbenchPackVersion;
    std::string workbenchPackDesc;
    std::string workbenchPackLicense;
    std::string workbenchPackAuthors;
    std::string workbenchPackDate;
    std::string workbenchNotice;    // transient toast ("Crafted AKM x1!" / "Missing materials")
    bool workbenchNoticeOk = true;
    std::vector<WbTabInfo> workbenchTabs;
    std::vector<WbRecipeInfo> workbenchRecipes;
    bool thirdPersonPoseHooked = false;
    int installedAttachmentCount = 0;
    bool silenced = false;
    bool hasScope = false;
    bool hasSight = false;
    bool scopeIsMagnified = false;
    float activeZoom = 1.2f;
    int zoomIndex = 0;
    int zoomCount = 1;
    float baseDamage = 0.0f;
    int baseRpm = 0;
    int baseMaxAmmo = 0;
    float adsSeconds = 0.2f;
    float baseAdsSeconds = 0.2f;
    float recoilPitchMul = 1.0f;
    float recoilYawMul = 1.0f;
    float flashScaleMul = 1.0f;
    uint32_t render3dShells = 0;
    uint32_t render3dAtts = 0;

    PackStats stats;

    [[nodiscard]] bool shouldRenderHud() const {
        if (hudEditMode || workbenchOpen) return true;
        if (!hudVisible) return false;
        if (holdOnlyHud && bridgeActive && !holdingGun) return false;
        return true;
    }
};

struct ThirdPersonPoseState {
    bool holdingGun = false;
    std::string gunId;
    std::string animName; // "default", "minigun", "hold"
    float aimProgress = 0.0f;
    bool sprinting = false;
    bool reloading = false;
    float reloadProgress = 0.0f;
    float recoilKick = 0.0f;
    float idleTime = 0.0f;
};

class GunRuntime {
public:
    using LogFn = std::function<void(const std::string&)>;
    using ImageSink = std::function<void(const DecodedImage&)>;
    using FontSink = std::function<void(const std::string& fontId, const unsigned char* data, size_t size)>;
    using SoundSink = std::function<void(const std::string& assetPath, float volume, float pitch)>;
    using SoundStopSink = std::function<void()>;
    using RecoilSink = std::function<void(float pitchDeg, float yawDeg)>;
    using CommandSink = std::function<void(std::string command)>;

    void setLogger(LogFn info, LogFn warn);
    void setImageSink(ImageSink sink);
    void setFontSink(FontSink sink);
    void setSoundSink(SoundSink sink);
    void setSoundStopSink(SoundStopSink sink);
    void setRecoilSink(RecoilSink sink);
    void setCommandSink(CommandSink sink);
    void setLoadoutStoragePath(const std::filesystem::path& path);

    // Searches candidate gunpack directories in order and loads the first one containing a valid pack.
    PackStats loadGunPacks(const std::vector<std::filesystem::path>& candidates);

    // Thread-safe file reader used by background audio decoder.
    [[nodiscard]] std::optional<std::string> readAssetFile(const std::string& assetPath) const;

    // Gun selection (preview cycling or blank Creative carrier selection).
    bool selectGunByIndex(size_t index);
    bool selectGunById(const std::string& idStr);
    bool cycleGun(int delta);

    // Milestone 2: bind held item carrier & NBT state from game thread.
    void setBridgeActive(bool active);
    void syncHeldCarrier(const CarrierNbt& held);

    // Milestone 6: live player motion (walk/run anims + native crawl detection) & inventory ammo feed.
    void syncPlayerKinematics(const PlayerKinematics& kin, double nowSeconds);
    void syncInventoryAmmo(const InventoryAmmoState& inv);
    [[nodiscard]] std::string desiredInventoryAmmoId() const;
    [[nodiscard]] bool isCrawlOverrideActive() const;
    [[nodiscard]] bool isGunActiveForPitchClamp() const;
    [[nodiscard]] bool isCrawling() const;
    void setWorldCameraAnimAvailable(bool available);
    void setWorldCameraBonesHooked(bool hooked);
    [[nodiscard]] glm::quat activeCameraBoneRotation() const;
    void setFirstPerson(bool firstPerson);

    // Called by the native ItemInHandRenderer::renderItem hook while a local
    // third-person gun is being submitted. Returns true only when this runtime
    // can draw that exact gun (and its current attachments) in place of the
    // static third-person attachable.
    bool prepareThirdPersonView(
        const std::string& gunId,
        const glm::mat4& hand,
        const glm::mat4& projection
    );
    void clearThirdPersonView();

    // Resolves a Bedrock resource-pack texture path (without .png), e.g.
    // "textures/tacz_pack/tacz/gun/slot/m249", or empty string if unavailable.
    [[nodiscard]] std::string resolveSlotTexturePath(const CarrierNbt& item) const;

    // Touch button input actions (thread-safe).
    void cancelInputState();
    void setFireHeld(bool held);
    void onAimInput(bool pressedOrState);
    void setAimToggleMode(bool toggleMode);
    void triggerReload();
    void triggerUnload(); // M14 bonus: upstream UnloadAmmo.h (returns mag + chamber ammo to inventory)
    void triggerFireMode();
    void triggerInspect();
    void recordHitFeedback(bool killed, bool headshot, double nowSeconds); // M14: KillAmount + HitMarker
    void triggerRefitToggle();
    void closeRefit();
    void selectRefitSlot(int slot);
    void equipRefitAttachment(int slot, const std::string& attId);
    void stepRefitPage(int delta, int perPage = 8);
    void cycleRefitSlot();
    void stepRefitAttachment(int delta);
    void clearRefitAttachment();
    void toggleRefitStats();
    void cycleScopeZoom();
    [[nodiscard]] bool isRefitOpen() const;
    [[nodiscard]] bool isAiming() const;
    [[nodiscard]] bool hasMultiZoomScope() const;
    [[nodiscard]] ThirdPersonPoseState thirdPersonPoseState() const;
    [[nodiscard]] std::string thirdPersonAnimForGun(const std::string& gunIdStr) const;
    void uploadBuiltinUiImages();
    void triggerMelee();
    void setCrawl(bool crawling);
    void setHudVisible(bool visible);
    void setHoldOnlyHud(bool holdOnly);
    void setAdsFovZoomEnabled(bool enabled);
    void setCameraRecoilEnabled(bool enabled);
    void setAdsLowSensEnabled(bool enabled);
    void setServerBallisticsEnabled(bool enabled);
    void setConfig(const AndroidTaczConfig& cfg);
    [[nodiscard]] AndroidTaczConfig config() const;
    void queueServerConfigSync();
    void triggerOpenWorkbench(const char* kind);
    void openNativeWorkbench(std::string_view kind);
    void closeNativeWorkbench();
    [[nodiscard]] bool isWorkbenchOpen() const;
    [[nodiscard]] bool isInspecting() const;
    void workbenchSelectTab(int tabIdx);
    void workbenchStepTabPage(int delta);
    void workbenchSelectRecipe(int filteredIdx);
    void workbenchScrollRows(int delta);
    void workbenchStepBatch(int delta);
    void workbenchStepPreviewZoom(int delta); // delta==0 resets to 70
    void workbenchToggleCraftableOnly();
    void workbenchToggleInfo();
    void workbenchCraftSelected();
    void resetAllLoadouts();

    // Advances timers, shooting cadence, heat cooling, reload phases, recoil splines & Lua AnimationStateMachine.
    void tick(double nowSeconds);

    // Milestone 5: compute zoomed world FOV for LevelRendererPlayer::getFov hook.
    float computeWorldFov(float nativeFov, bool variableFov, double nowSeconds);
    [[nodiscard]] float aimSensitivityScale() const;

    [[nodiscard]] HudSnapshot snapshot() const;
    [[nodiscard]] RenderFrame3D renderSnapshot3D(double nowSeconds) const;
    [[nodiscard]] const pack::GunPackRegistry& registry() const { return mRegistry; }
    [[nodiscard]] std::vector<std::string> gunIds() const;
    [[nodiscard]] std::vector<std::string> ammoIds() const;
    [[nodiscard]] std::vector<std::string> attachmentIds() const;
    [[nodiscard]] std::vector<std::pair<std::string, std::string>> gunTypeCatalog() const;
    [[nodiscard]] std::vector<std::string> visibleAttachmentIds() const;

    // Strips Minecraft '§' (U+00A7) formatting codes for plain Android Canvas rendering.
    static std::string stripFormattingCodes(std::string_view input);

private:
    void equipLocked(const pack::ResourceId& id, double nowSeconds);
    void fireOneShotLocked(double nowSeconds);
    void startBoltLocked(double nowSeconds);
    void syncAnimCtxLocked(double nowSeconds);
    [[nodiscard]] bool isInventoryFeedLocked() const;
    [[nodiscard]] bool hasUnlimitedInventoryAmmoLocked() const;
    [[nodiscard]] int effectiveInventoryAmmoLocked() const;
    void flushPendingAmmoConsumeLocked(double nowSeconds, bool force);
    void resetCameraAnimLocked();
    void updateCameraAnimLocked(double nowSeconds, float dt);
    [[nodiscard]] lua::ScriptApi makeScriptApiLocked(double nowSeconds) const;
    void sendLuaTriggerLocked(const char* name);
    void ensureHudImageLocked(const pack::GunDisplay* display, bool empty);
    std::string ensureAttachmentIconImageLocked(const pack::ResourceId& attId);
    void ensureRefitIconsUploadedLocked();
    void saveCurrentMagStateLocked();
    void consumeSurvivalReserveLocked(int count);
    [[nodiscard]] bool hasUnlimitedReserveLocked() const;
    void ensureModelAssetLocked(const pack::ResourceId& displayId, const pack::GunDisplay* display);
    void rebuildCompatibleAttachmentsLocked();
    void refreshAttachmentStateLocked(bool adjustMagCapacity);
    std::shared_ptr<const AttachmentModelAsset> loadAttachmentModelLocked(const pack::ResourceId& attId);
    std::shared_ptr<const ShellModelAsset> loadShellModelLocked(const pack::ResourceId& gunId);
    void playAttachmentSoundLocked(const pack::ResourceId& attId, std::string_view key);
    void loadLoadoutsFromDiskLocked();
    void saveLoadoutsToDiskLocked() const;
    [[nodiscard]] std::optional<std::string> resolveSoundAssetLocked(const pack::ResourceId& soundId) const;
    [[nodiscard]] bool animHasPlayableSoundsLocked(std::string_view animName) const;
    void playDisplaySoundLocked(std::string_view key, float fallbackVol = 1.0f);
    void playSoundResourceLocked(const pack::ResourceId& soundId, float volume, float pitch);
    void dispatchAnimSoundsLocked(const std::string& animName, double from, double to);
    float nextRandomUnitLocked();
    [[nodiscard]] std::string slotTexForGunLocked(const pack::ResourceId& gunId) const;
    [[nodiscard]] std::string slotTexForAmmoLocked(const pack::ResourceId& ammoId) const;
    [[nodiscard]] std::string slotTexForAttachmentLocked(const pack::ResourceId& attId) const;
    [[nodiscard]] std::string toBedrockSlotPathLocked(const pack::ResourceId& slotId) const;
    void logInfo(const std::string& msg) const;
    void logWarn(const std::string& msg) const;

    mutable std::mutex mMutex;
    LogFn mInfo;
    LogFn mWarn;
    ImageSink mImageSink;
    SoundSink mSoundSink;
    RecoilSink mRecoilSink;
    CommandSink mCommandSink;

    pack::GunPackRegistry mRegistry;
    PackStats mStats;
    std::vector<pack::ResourceId> mSortedGuns;
    size_t mSelectedIdx = 0;

    const pack::GunEntry* mCurrentGun = nullptr;
    const pack::GunDisplay* mCurrentDisplay = nullptr;
    std::vector<pack::FireMode> mAvailableModes;
    size_t mFireModeIdx = 0;

    animation::AnimationFile mAnimations;
    lua::AnimationContext mAnimCtx;
    std::unique_ptr<lua::AnimationStateMachine> mStateMachine;
    std::unique_ptr<lua::GunLogic> mGunLogic;
    std::unordered_map<std::string, std::string> mSoundStemMap;
    bool mLuaReady = false;
    size_t mLastPoseBones = 0;

    // Milestone 2 carrier binding state
    bool mBridgeActive = false;
    bool mHoldOnlyHud = true;
    bool mHoldingGun = false;
    bool mBoundToNbt = false;
    std::string mLastNbtGunId;

    // Live gun state
    int mAmmo = 0;
    int mMaxAmmo = 30;
    bool mBarrel = false;
    bool mFireHeld = false;
    bool mSemiLatched = false;
    int mBurstRemaining = 0;
    double mNextShotTime = 0.0;
    double mLastShotTime = -10.0;
    int mShotsFired = 0;

    bool mAimToggleMode = true;
    bool mAiming = false;
    float mAimProgress = 0.0f;

    bool mReloading = false;
    bool mReloadEmpty = false;
    bool mReloadFed = false;
    gun::ReloadState mReloadState{};
    double mReloadStart = 0.0;
    float mReloadFeedDur = 1.5f;
    float mReloadEndDur = 2.0f;

    bool mBolting = false;
    int64_t mBoltTimestampMs = 0;
    double mBoltMinEnd = 0.0;

    bool mInspecting = false;
    double mInspectEnd = 0.0;
    bool mMeleeing = false;
    double mMeleeEnd = 0.0;
    bool mCrawlRequested = false; // Touch button toggle intent
    bool mNativeCrawling = false; // Observed from player AABB height < 1.0f
    bool mCrawling = false;
    bool mRefitOpen = false;
    bool mHudVisible = true;

    gun::HeatState mHeatState{};
    int64_t mHeatTimestampMs = 0;
    double mHeatTickAccum = 0.0;
    float mRecoilKick = 0.0f;

    // Milestone 6/7: tick-decoupled smooth 60/120 Hz walk/run kinematics for Lua movement track
    bool mHasPrevPos = false;
    float mTickPosX = 0.0f;
    float mTickPosY = 0.0f;
    float mTickPosZ = 0.0f;
    double mLastKinTime = -1.0;
    double mLastPosChangeTime = -1.0;
    double mActualWalkDist = 0.0;
    double mWalkDist = 0.0;
    float mTickSpeed = 0.0f;
    float mSmoothHorizSpeed = 0.0f;
    float mSmoothFwdDot = 0.0f;
    float mSmoothRightDot = 0.0f;
    bool mWalkMoving = false;
    bool mInputUp = false;
    bool mInputDown = false;
    bool mInputLeft = false;
    bool mInputRight = false;
    bool mSprinting = false;
    double mSprintCandidateSince = -1.0;
    double mSprintDropSince = -1.0;
    bool mCrouching = false;
    bool mOnGround = true;
    double mLastGroundedTime = 0.0;
    bool mKinValid = false;
    bool mFirstPerson = true;
    bool mThirdPersonViewValid = false;
    std::string mThirdPersonGunId;
    glm::mat4 mThirdPersonHand{1.0f};
    glm::mat4 mThirdPersonProjection{1.0f};
    bool mIsCreative = false;
    bool mGameTypeKnown = false;
    std::string mLastMoveState = "idle";
    double mLastMoveTrigTime = -1.0;

    // Milestone 6: inventory ammo feed (minigun / reload.type == "inventory")
    InventoryAmmoState mInvAmmo;
    int mPendingConsumeTotal = 0;
    int mPendingConsumeSlot = -1;
    int mPendingConsumeSlotCount = 0;
    double mLastConsumeFlushTime = 0.0;
    int mLastObservedInvTotal = -1;

    // Milestone 6: frame-to-frame camera bone animation deltas (zero net drift)
    bool mWorldCameraAnimAvailable = false;
    float mCamAnimAppliedPitchDeg = 0.0f;
    float mCamAnimAppliedYawDeg = 0.0f;

    double mLastTick = -1.0;
    uint64_t mRevision = 1;
    std::string mLastTrigger;
    std::string mLastSound;

    std::string mActiveHudImageId;
    int mActiveHudImageW = 0;
    int mActiveHudImageH = 0;
    std::vector<std::string> mUploadedImageIds;
    std::map<std::string, std::pair<int, int>> mImageDims;
    mutable std::map<std::string, std::string> mSlotTexCache;

    // Milestone 3: 3D model asset LRU cache (up to 8 guns) & live skeletal pose
    uint64_t mNextAssetKey = 1;
    std::shared_ptr<const GunModelAsset> mCurrentModel;
    std::list<std::shared_ptr<GunModelAsset>> mModelLru;
    std::unordered_map<std::string, std::list<std::shared_ptr<GunModelAsset>>::iterator> mModelCache;
    animation::Pose mLatestPose;
    double mStartTime = -1.0;
    double mMuzzleShotTime = -10.0;
    float mMuzzleRotationDeg = 0.0f;
    double mMeleeStart = -10.0;
    double mMeleeDuration = 0.42;
    bool mMeleeHasLuaClip = false;

    // Milestone 5: real camera recoil splines, world ADS FOV zoom & server ballistics
    bool mAdsFovZoomEnabled = true;
    bool mCameraRecoilEnabled = true;
    bool mAdsLowSensEnabled = true;

    // Milestone 8: 3D attachments, live Refit controller, stat modifiers, brass shells & turn inertia
    struct EffectiveStats {
        float damage = 6.0f;
        float speed = 120.0f;
        int rpm = 600;
        int pierce = 1;
        float spreadHip = 2.0f;
        float spreadAim = 0.25f;
        float headshotMult = 1.5f;
        float armorIgnore = 0.0f;
        float knockback = 0.0f;
        float adsSeconds = 0.2f;
        float recoilPitchMul = 1.0f;
        float recoilYawMul = 1.0f;
        bool silenced = false;
        float muzzleFlashScale = 1.0f;
        float muzzleFlashOffset = 0.0f;
        int extendedMagLevel = 0;
        int maxAmmo = 30;
        float zoom = 1.2f;
        float zoomModelFov = 55.0f;
        int scopeViewIndex = 1;
        int zoomCount = 1;
        bool isScope = false;
        bool isSight = false;
        float idleScopeHeightAdjust = 0.0f;
        float meleeDamage = 5.5f;
        float meleeRange = 2.8f;
        float meleeKnockback = 0.65f;
    };

    std::filesystem::path mLoadoutPath;
    gun::AttachmentTagTable mAttTags;
    std::unordered_map<std::string, gun::InstalledAttachments> mGunLoadouts;
    gun::InstalledAttachments mActiveInstalled{};
    pack::RenderAttachments mActiveRenderAtts{};
    std::array<std::vector<pack::ResourceId>, 6> mCompatAtts{};
    std::array<std::shared_ptr<const AttachmentModelAsset>, 6> mActiveAttModels{};
    std::unordered_map<std::string, std::shared_ptr<const AttachmentModelAsset>> mAttModelCache;
    std::unordered_map<std::string, std::shared_ptr<const ShellModelAsset>> mShellModelCache;
    model::GunRenderState mActiveGunState{};
    EffectiveStats mEffStats{};
    HudSnapshot::GunDiagramStats mDiagramStats{};
    int mScopeZoomIndex = 0;
    int mRefitDesiredSlot = -1;
    int mRefitPage = 0;
    bool mRefitShowStats = false; // M15: upstream GunPropertyDiagrams toggle in Refit (default hidden per GunDiagram.h)
    bool mBuiltinUiUploaded = false;
    struct SavedMagState {
        int ammo = 0;
        bool barrel = false;
        size_t fireModeIdx = 0;
        float heat = 0.0f;
    };
    std::unordered_map<std::string, SavedMagState> mSavedGunMags;
    double mRefitFrozenWalkDist = 0.0;
    bool mWorldCameraBonesHooked = false;
    mutable model::refitview::Controller mRefitView;
    uint64_t mGunSessionEpoch = 1;
    mutable std::vector<model::shell::Request> mPendingShells;
    std::mt19937 mShellRng{0x7AC25E11u};
    bool mShellEmittedThisShot = false;
    model::ViewTurnBob mViewTurnBob;
    bool mHasTurnAngles = false;
    double mLastTurnTime = -1.0;
    double mTurnTickAccum = 0.0;
    model::ViewTurnFrame mLatestViewTurn{};
    bool mServerBallisticsEnabled = true;
    model::CameraRecoil mCameraRecoil;
    model::WorldAimFov mWorldAimFov;
    double mLastFovTime = -1.0;
    float mLastBaseFov = 70.0f;
    float mLastRenderedFov = 70.0f;
    int mTracerCounter = 0;
    std::mt19937 mRecoilRng{0x7AC2B3D9u};

    // Milestone 10: upstream-aligned runtime config (minus KBM input) & Survival attachment ownership
    AndroidTaczConfig mConfig{};
    bool mConfigSyncPending = true;
    int mConfigSyncBurstLeft = 3;
    double mLastCfgSyncTime = -10.0;
    std::unordered_map<std::string, int> mOwnedAttachments;
    std::unordered_map<std::string, int> mInvItemCounts;
    bool mHasInvScan = false;
    std::string mRefitNotice;
    double mRefitNoticeUntil = -1.0;

    // Milestone 12: font/audio-stop sinks + native authentic Workbench UI state
    FontSink mFontSink;
    SoundStopSink mStopSoundSink;
    bool mWbOpen = false;
    std::string mWbKind; // "gun", "ammo", "attachment"
    int mWbTabIdx = 0;
    int mWbTabPage = 0;
    int mWbRecipeIdx = 0;
    int mWbScroll = 0;
    int mWbBatch = 1;
    int mWbPreviewScale = 70;
    bool mWbOnlyCraftable = false;
    bool mWbShowInfo = false;
    std::string mWbNotice;
    bool mWbNoticeOk = true;
    double mWbNoticeUntil = -1.0;
    struct CachedWbRecipe {
        std::string recipeId;
        std::string resultId;
        std::string tableKey; // "gun", "ammo", "attachment"
        std::string group;
        std::string name;
        std::string subtitle;
        std::string desc;
        std::string slotPngPath;
        std::string imageId;
        int count = 1;
        float damage = 0.0f;
        int rpm = 0;
        int mag = 0;
        float adsSec = 0.0f;
        float speed = 0.0f;
        struct Mat {
            std::vector<std::string> itemIds; // canonical alternatives (incl. tag expansions)
            std::string displayId;
            std::string label;
            int count = 1;
        };
        std::vector<Mat> materials;
    };
    std::vector<CachedWbRecipe> mWbCatalog;
    bool mWbCatalogBuilt = false;
    void ensureWorkbenchCatalogLocked();
    void ensureVisibleWorkbenchIconsLocked();
    std::string ensureSlotImageUploadedLocked(const std::string& assetPath, const std::string& imgId);
    int countInventoryMatLocked(const CachedWbRecipe::Mat& m) const;
    bool isRecipeCraftableLocked(const CachedWbRecipe& r, int batch) const;
    void buildWorkbenchViewLocked(
        std::vector<HudSnapshot::WbTabInfo>& outTabs,
        std::vector<const CachedWbRecipe*>& outFiltered
    ) const;

    // Milestone 14: vanilla TaCZ KillAmount, HitMarker, and per-caliber 3D tracer beams
    model::killamount::KillAmountState mKillAmount;
    model::hud::HitMarker mHitMarker;
    int64_t mLastKillPopMs = -1;
    mutable std::vector<RenderFrame3D::TracerRequest> mPendingTracers;
    std::unordered_map<std::string, glm::vec3> mTracerColorCache;
    glm::vec3 resolveTracerColorLocked(const pack::GunEntry& gun, const pack::GunDisplay* display);

    // Lightweight xorshift64 PRNG for sound pitch/volume spread & muzzle flash roll
    uint64_t mRngState = 0x9E3779B97F4A7C15ULL;
};

} // namespace tacz::android
