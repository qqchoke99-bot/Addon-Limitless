#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include "core/TabModel.hpp"

// Per-screen creative tab state machine.  It talks to the game only through EngineOps, so the
// same code runs against the real CraftingScreenController (EngineBridge.cpp) and against the
// simulated engine used by the host tests.
namespace lct::engine::session {

struct EngineOps {
    int (*leftTab)(void *screen);
    void *(*controller)(void *screen);
    void *(*model)(void *controller);
    const std::string &(*rawSearch)(void *model);
    const std::string &(*lowerSearch)(void *model);
    bool (*isCreative)(void *screen);
    void (*setLeftTab)(void *screen, int tab, bool persist);         // original (unhooked) function
    void (*controllerSetSearch)(void *controller, const std::string &text);
    std::string (*vanillaTitle)(void *screen);
};

// Toggle event indices injected by the JSON UI composer.
inline constexpr int kTabConstruction = 1;
inline constexpr int kTabEquipment = 2;
inline constexpr int kTabSearch = 5;

enum class BoolBinding : int {
    VanillaVisible,
    CustomVisible,
    NavVisible,
    PrevEnabled,
    NextEnabled,
    False,
    IsLeftTabSearch,
    SlotVisible0,
    SlotSelected0 = SlotVisible0 + 4,
    SlotHasItem0 = SlotSelected0 + 4,  // tab icon drawn by the item renderer (else texture)
    Count = SlotHasItem0 + 4
};
enum class IntBinding : int { SlotItem0, Count = SlotItem0 + 4 };  // #item_id_aux of the tab icon
enum class StringBinding : int { TabLabel, PageText, SlotIcon0, SlotTitle0 = SlotIcon0 + 4, Count = SlotTitle0 + 4 };

inline constexpr const char *kFallbackIcon = "textures/ui/icon_recipe_item";

void setOps(const EngineOps *ops);
void setConfigEnabled(bool enabled);
void setLifecycleActive(bool active);
void setRememberLastTab(bool remember);
bool featureOn();

void onScreenCreated(void *screen);
void onScreenDestroyed(void *screen);
// Returns ui::DirtyFlag bits to OR into the tick result.
std::uint32_t onTick(void *screen);
// true: the event was consumed; false: forward to the game's handler.
bool onNavigationToggle(void *screen, int index);
// Called before the game's _setLeftSideInventoryTab runs.
void beforeSetLeftTab(void *screen, int tab);

bool evalBool(void *screen, int id);
std::string evalString(void *screen, int id);
std::int32_t evalInt(void *screen, int id);

// Search predicate override: nullopt means "use the game's predicate".
std::optional<int> filterDecision(void *model, const ItemView *item);
// New sentinel to re-filter a model whose population just finished (empty if not custom).
std::string refreshSentinelFor(void *model);

// M13: Dynamically observe non-tacz items belonging to Bedrock's vanilla recipe_equipment container
// so the vanilla Equipment tab stays completely free of tacz:* clutter while custom tabs remain full.
void observeContainerItem(void *model, std::string_view fullName, std::uint64_t nameHash);

// Returns every session to vanilla (used on disable).
void resetAll();
void clearAll();
std::size_t sessionCount();

struct Debug {
    int page;
    bool active;
    std::string activeId;
    bool searching;  // search box open inside the custom tab
};
std::optional<Debug> debugState(void *screen);

}  // namespace lct::engine::session
