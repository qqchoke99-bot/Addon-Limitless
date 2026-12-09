#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <vector>
#include "GunRuntime.hpp"

namespace tacz::android {

struct UiRect {
    float x = 0.0f;
    float y = 0.0f;
    float w = 0.0f;
    float h = 0.0f;
    [[nodiscard]] bool contains(float px, float py, float pad = 0.0f) const {
        return px >= (x - pad) && px <= (x + w + pad) &&
               py >= (y - pad) && py <= (y + h + pad);
    }
};

enum class RefitTouchActionKind {
    None,
    Close,
    UnloadGun,   // M14 bonus: upstream UnloadAmmo.h one-tap mag+chamber unload inside Refit
    ToggleStats, // M15 bonus: upstream GunDiagram.h live weapon property diagram toggle inside Refit
    SelectSlot,
    UnloadSlot,
    EquipEntry,
    PageUp,
    PageDown,
    // Milestone 12: Native authentic Gun Smith Table / Workbench UI actions
    WbClose,
    WbSelectTab,
    WbTabPrev,
    WbTabNext,
    WbSelectRecipe,
    WbScrollUp,
    WbScrollDown,
    WbBatchMinus,
    WbBatchPlus,
    WbToggleCraftable,
    WbToggleInfo,
    WbZoomIn,
    WbZoomOut,
    WbZoomReset,
    WbCraft,
};

struct RefitTouchAction {
    RefitTouchActionKind kind = RefitTouchActionKind::None;
    int slot = -1;
    int perPage = 8;
    std::string attId;
    uint64_t inputEpoch = 0;
};

struct HudLayoutPatch {
    float ammoX = -1.0f;
    float ammoY = -1.0f;
    float ammoScale = 1.0f;
    float ammoOpacity = 1.0f;
    float refitX = -1.0f;
    float refitY = -1.0f;
    float refitScale = 1.0f;
    float refitOpacity = 1.0f;
    float buttonScale = 1.0f;
    float buttonOpacity = 1.0f;
    std::array<float, 8> btnX{-1.f, -1.f, -1.f, -1.f, -1.f, -1.f, -1.f, -1.f};
    std::array<float, 8> btnY{-1.f, -1.f, -1.f, -1.f, -1.f, -1.f, -1.f, -1.f};
    bool exitEditMode = false;
    bool resetAll = false;
};

class HudOverlay {
public:
    static constexpr int kTouchBtnCount = 8;
    // Order: 0=fire, 1=aim, 2=reload, 3=mode, 4=inspect, 5=refit, 6=melee, 7=prone
    using LayoutCallback = std::function<void(const HudLayoutPatch& patch, bool commit)>;
    using LookCallback = std::function<void(float pitchDegrees, float yawDegrees)>;
    // Epoch belongs to the map that accepted the event, not the map visible at delivery.
    using ButtonCallback = std::function<void(int btnIndex, bool pressed, uint64_t inputEpoch)>;

    // M13: Shared exact box dimensions so LeviLauncher HUD Editor converts
    // raw pixel drags to [0..1] over (sw - boxW, sh - boxH) with ZERO right-side barrier!
    static void computeSharedBoxSize(const std::string& keyBase,
                                     float sw, float sh,
                                     const AndroidTaczConfig& cfg,
                                     float& outW, float& outH);

    explicit HudOverlay(const char* moduleId);

    void setLayoutCallback(LayoutCallback cb);
    void setButtonCallback(ButtonCallback cb);
    void setLookCallback(LookCallback cb);

    // Submits overlay draw commands via pl::modmenu::submitDrawCommands when state changed,
    // and keeps native LeviLauncher HUD editor elements synchronized.
    void render(const HudSnapshot& snap, bool force = false, bool allowDraw = true);
    void clear();

    // Clears any held button state (e.g. when entering pause/inventory menu).
    void releaseAllButtons();
    uint64_t inputEpoch() const {return mInputEpoch.load(std::memory_order_acquire);}

    // M14: Freezes re-submitting HudEditorElement list while LeviLauncher's HUD Editor is actively
    // dragging boxes so Java's drag/collision loop never sees the array mutated underneath it.
    void notifyExternalEditorDrag();
    void unfreezeEditorBoxes();

    // Direct touchscreen handler for both the live HUD Layout Editor (drag/resize/opacity)
    // and the Refit menu (called from pl::input::registerTouchCallback).
    // Returns true if the touch landed on an overlay control and should be consumed.
    bool handleTouch(int action, int pointerId, float x, float y, RefitTouchAction& outAction);

private:
    enum class EditDragTarget {
        None,
        AmmoMove,
        AmmoResize,
        RefitMove,
        RefitResize,
        AmmoAlphaMinus,
        AmmoAlphaPlus,
        RefitAlphaMinus,
        RefitAlphaPlus,
        BtnScaleMinus,
        BtnScalePlus,
        BtnAlphaMinus,
        BtnAlphaPlus,
        BtnMove,
        DoneBtn,
        ResetBtn,
    };

    struct CachedEditHitMap {
        bool active = false;
        float surfW = 1280.0f;
        float surfH = 720.0f;
        UiRect ammoBox{};
        UiRect ammoResize{};
        UiRect ammoAlphaMinus{};
        UiRect ammoAlphaPlus{};
        UiRect refitBox{};
        UiRect refitResize{};
        UiRect refitAlphaMinus{};
        UiRect refitAlphaPlus{};
        std::array<UiRect, kTouchBtnCount> btnBoxes{};
        UiRect btnScaleMinus{};
        UiRect btnScalePlus{};
        UiRect btnAlphaMinus{};
        UiRect btnAlphaPlus{};
        UiRect doneBtn{};
        UiRect resetBtn{};
        HudLayoutPatch cur{};
    };

    struct CachedRefitHitMap {
        bool open = false;
        float surfW = 0.0f;
        float surfH = 0.0f;
        int selectedSlot = -1;
        UiRect closeBtn{};
        bool hasUnloadGun = false;
        UiRect unloadGunBtn{};
        bool hasStatsBtn = false;
        UiRect statsBtn{};
        std::array<UiRect, 6> slots{};
        std::array<bool, 6> slotAllowed{};
        bool hasUnload = false;
        UiRect unloadBtn{};
        int perPage = 8;
        struct EntryHit {
            UiRect rect;
            std::string attId;
        };
        std::vector<EntryHit> entries;
        bool hasPageUp = false;
        UiRect pageUpBtn{};
        bool hasPageDown = false;
        UiRect pageDownBtn{};
        UiRect listBounds{};
    };

    struct CachedWorkbenchHitMap {
        bool open = false;
        UiRect frameBounds{};
        UiRect closeBtn{};
        UiRect tabPrevBtn{};
        UiRect tabNextBtn{};
        struct TabHit { UiRect rect; int tabIdx; };
        std::vector<TabHit> tabs;
        UiRect scrollUpBtn{};
        UiRect scrollDownBtn{};
        UiRect listBounds{};
        struct RowHit { UiRect rect; int filteredIdx; };
        std::vector<RowHit> rows;
        UiRect craftBtn{};
        UiRect batchMinusBtn{};
        UiRect batchPlusBtn{};
        UiRect onlyCraftableChk{};
        UiRect infoBtn{};
        UiRect zoomInBtn{};
        UiRect zoomOutBtn{};
        UiRect zoomResetBtn{};
        bool hasBatch = false;
    };

    struct CachedTouchBtnHitMap {
        std::array<UiRect, kTouchBtnCount> rects{};
        std::array<bool, kTouchBtnCount> visible{};
    };

    void submitNativeEditorBoxes(float sw, float sh,
                                 const UiRect& ammoBox,
                                 const UiRect& refitBox,
                                 const std::array<UiRect, kTouchBtnCount>& btnBoxes);

    const char* mModuleId;
    std::atomic<uint64_t> mInputEpoch{0};
    std::recursive_mutex mRenderMutex; // serialize reload/fallback draws with game-frame draws
    uint64_t mLastRevision = 0;
    uint8_t mLastPressedMask = 0;
    float mLastSurfW = 0.0f;
    float mLastSurfH = 0.0f;
    bool mHadCommands = false;
    bool mHasSubmittedEditor = false;
    UiRect mLastEditorAmmo{};
    UiRect mLastEditorRefit{};
    std::array<UiRect, kTouchBtnCount> mLastEditorBtns{};
    int64_t mLastEditorSubmitMs = 0;
    bool mLastLauncherHudEditor = false;
    std::atomic<int64_t> mEditorFreezeUntilMs{0};

    LayoutCallback mLayoutCb;
    ButtonCallback mButtonCb;
    LookCallback mLookCb;
    bool mFireDragLook = true;
    float mFireDragSensitivity = 1.0f;
    float mFireLastX = 0.0f, mFireLastY = 0.0f;
    float mFireSurfaceW = 1280.0f;

    // Enqueue while mHitMutex protects the corresponding pointer/visibility change.
    // One caller drains outside all hit-map locks; another producer never waits on
    // an in-flight callback. This preserves release-after-press order across threads.
    void queueButtonEventLocked(int index, bool pressed);
    void drainButtonEvents();
    static constexpr size_t kButtonEventCap = 64;
    struct ButtonEvent { int index; bool pressed; uint64_t epoch; };
    std::deque<ButtonEvent> mButtonEvents;
    bool mButtonDispatching = false; // guarded by mHitMutex, including reentrant callbacks
    mutable std::mutex mHitMutex;
    CachedRefitHitMap mHitMap;
    CachedEditHitMap mEditMap;
    CachedWorkbenchHitMap mWbMap;
    CachedTouchBtnHitMap mBtnMap;
    std::array<int, kTouchBtnCount> mBtnPointer{-1, -1, -1, -1, -1, -1, -1, -1};
    std::array<bool, kTouchBtnCount> mBtnPressed{};
    std::vector<int> mWorldPointers;
    int mWbPointer = -1;
    float mWbDownX = 0.0f;
    float mWbDownY = 0.0f;
    bool mWbDownInList = false;
    bool mWbDragged = false;
    int mActivePointer = -1;
    float mDownX = 0.0f;
    float mDownY = 0.0f;
    bool mDownConsumed = false;
    bool mDownInList = false;

    int mEditPointer = -1;
    EditDragTarget mEditTarget = EditDragTarget::None;
    int mEditBtnIdx = -1;
    float mEditStartX = 0.0f;
    float mEditStartY = 0.0f;
    float mEditOrigBoxX = 0.0f;
    float mEditOrigBoxY = 0.0f;
    float mEditOrigScale = 1.0f;
    HudLayoutPatch mEditPending{};
};

} // namespace tacz::android
