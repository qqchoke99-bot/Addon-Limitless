// Native screen bridge for the creative inventory of Minecraft Bedrock 1.26.66.1.
//
// Integration summary (all targets verified for this exact build, see docs/REVERSE_ENGINEERING.md):
//  * PackAccessStrategy::getAsset (vtable slot 9; Directory/Baked/Zip) - the vanilla
//    inventory_screen*.json text is composed with four custom tab slots, page arrows and
//    wrapper visibility bindings before the UI system parses it.
//  * CraftingScreenController ctor/dtor - per-screen session and native global bindings.
//  * navigation_tab toggle lambda - custom slot / page events (indices 98..103) are consumed.
//  * CraftingScreenController::_setLeftSideInventoryTab - leaving a custom tab restores vanilla.
//  * CraftingScreenController::tick - session maintenance and binding refresh (DirtyFlag).
//  * CraftingContainerManagerModel search predicate - while a custom tab is shown, the real
//    "recipe_search" FilteredContainerModel keeps only the tab's members, so the vanilla grid,
//    tooltips, groups, scrolling and item transfer act on the genuine creative entries.
//  * CraftingContainerManagerModel incremental population - re-filter once population finishes.
//  * FilteredContainerModel::setItem - observes catalog namespaces for automatic tabs.
// The tab/page/search state machine lives in Sessions.cpp (host-tested against a simulated engine).
#include "engine/EngineBridge.hpp"

#include <array>
#include <cstring>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <pl/Logger.hpp>
#include <pl/memory/Hook.hpp>

#include "api/Api.hpp"
#include "core/Hash.hpp"
#include "core/ItemCatalog.hpp"
#include "core/Registry.hpp"
#include "engine/AssetPath.hpp"
#include "engine/Sessions.hpp"
#include "profiles/Profile126661.hpp"
#include "ui/JsonUiComposer.hpp"

namespace lct::engine {

namespace L = lct::profile::layout;
namespace S = lct::engine::session;

Stats &stats() {
    static Stats s;
    return s;
}

namespace {

pl::log::Logger *gLog = nullptr;

template <typename T>
T readAt(const void *base, std::ptrdiff_t off) {
    T v;
    std::memcpy(&v, static_cast<const std::uint8_t *>(base) + off, sizeof(T));
    return v;
}

const std::string &stringAt(const void *base, std::ptrdiff_t off) {
    // The game links the same libc++_shared.so as this library, so its std::string objects
    // have exactly this layout.
    return *reinterpret_cast<const std::string *>(static_cast<const std::uint8_t *>(base) + off);
}

// ---------------------------------------------------------------------------------------
// Engine function types (AAPCS64, verified from call sites)
using CtorFn = void (*)(void *, void *, void *, void *, void *, void *, void *, void *);
using DtorFn = void (*)(void *);
using TickFn = std::uint32_t (*)(void *);
// Returns the handler's ui::ViewRequest bits (vanilla: 0 = nothing, 1 = refresh).
using NavLambdaFn = std::uint32_t (*)(void *closure, void *event);
using SetLeftTabFn = void (*)(void *screen, int tab, bool persist);
using TabLabelInvokeFn = std::string (*)(void *callable);
using SearchFilterFn = int (*)(void *model, const void *item, int mode);
using PopulateFn = bool (*)(void *model);
using SetItemFn = void (*)(void *model, int slot, const void *item);
using GetAssetFn = bool (*)(void *self, const void *path, std::string *out, bool trustedOnly);
using CtrlSetSearchFn = void (*)(void *controller, const std::string &text);
using ModelSetSearchFn = void (*)(void *model, const std::string &text);
using IsCreativeFn = bool (*)(void *clientModel);
// Value drawn by inventory_item_renderer as #item_id_aux (id * 65536 + aux, 0x8000 = enchanted).
using GetIdAuxFn = std::int32_t (*)(const void *itemStack);

// Bedrock's move-only callable used by ScreenController::bind*: 0x40 bytes, first word is
// a pointer to {move(src,dst), destroy(self), invoke(self)}.
struct EngineCallable {
    const void *const *ops;
    void *capture[7];
};
static_assert(sizeof(EngineCallable) == 0x40);
using BindFn = void (*)(void *screen, const std::uint32_t *nameHash, EngineCallable *getter,
                        EngineCallable *condition);

struct Originals {
    CtorFn ctor = nullptr;
    DtorFn dtor = nullptr;
    TickFn tick = nullptr;
    NavLambdaFn nav = nullptr;
    SetLeftTabFn setLeftTab = nullptr;
    SearchFilterFn searchFilter = nullptr;
    PopulateFn populate = nullptr;
    SetItemFn setItem = nullptr;
} gOrig;

// Separate objects so each can be a template argument of the asset detour.
GetAssetFn gOrigAssetDir = nullptr;
GetAssetFn gOrigAssetBaked = nullptr;
GetAssetFn gOrigAssetZip = nullptr;

struct Calls {
    TabLabelInvokeFn tabLabel = nullptr;
    BindFn bindBool = nullptr;
    BindFn bindString = nullptr;
    BindFn bindInt = nullptr;
    GetIdAuxFn getIdAux = nullptr;
    CtrlSetSearchFn ctrlSetSearch = nullptr;
    ModelSetSearchFn modelSetSearch = nullptr;
    IsCreativeFn isCreative = nullptr;
} gCall;

struct HookRecord {
    void *target;
    void *detour;
};
std::vector<HookRecord> gHooks;
std::atomic<bool> gInstalled{false};
std::atomic<std::uint32_t> gTicks{0};

// ---------------------------------------------------------------------------------------
// Real engine operations for the session state machine
int opLeftTab(void *screen) { return readAt<int>(screen, L::kScreenLeftTab); }
void *opController(void *screen) { return readAt<void *>(screen, L::kScreenManagerController); }
void *opModel(void *controller) {
    // weak_ptr<CraftingContainerManagerModel>: only use the pointer while an owner exists
    void *ctrl = readAt<void *>(controller, L::kControllerModelCtrl);
    if (!ctrl) return nullptr;
    const auto *owners = reinterpret_cast<const std::atomic<long> *>(static_cast<std::uint8_t *>(ctrl) + L::kSharedOwners);
    if (owners->load(std::memory_order_acquire) < 0) return nullptr;
    return readAt<void *>(controller, L::kControllerModel);
}
const std::string &opRawSearch(void *model) { return stringAt(model, L::kModelRawSearch); }
const std::string &opLowerSearch(void *model) { return stringAt(model, L::kModelLowerSearch); }
bool opIsCreative(void *screen) {
    void *clientModel = readAt<void *>(screen, L::kScreenClientModel);
    if (!clientModel || !readAt<void *>(clientModel, L::kClientModelPlayerRef)) return false;
    return gCall.isCreative(clientModel);
}
void opSetLeftTab(void *screen, int tab, bool persist) { gOrig.setLeftTab(screen, tab, persist); }
void opControllerSetSearch(void *controller, const std::string &text) {
    gCall.ctrlSetSearch(controller, text);
    stats().customSelections.fetch_add(1, std::memory_order_relaxed);
}
std::string opVanillaTitle(void *screen) {
    // The #tab_label_text getter only reads its capture (the screen pointer) at +8.
    struct {
        const void *ops;
        void *self;
    } closure{nullptr, screen};
    return gCall.tabLabel(&closure);
}

const S::EngineOps kOps{opLeftTab,    opController, opModel,
                        opRawSearch,  opLowerSearch, opIsCreative,
                        opSetLeftTab, opControllerSetSearch, opVanillaTitle};

// ---------------------------------------------------------------------------------------
// Bindings
void cbMove(EngineCallable *src, EngineCallable *dst) {
    dst->ops = src->ops;
    dst->capture[0] = src->capture[0];
    dst->capture[1] = src->capture[1];
}
void cbDestroy(EngineCallable *) {}
int bindingId(const EngineCallable *c) { return static_cast<int>(reinterpret_cast<std::intptr_t>(c->capture[1])); }
bool cbInvokeBool(EngineCallable *c) {
    try {
        return S::evalBool(c->capture[0], bindingId(c));
    } catch (...) {
        return false;
    }
}
std::string cbInvokeString(EngineCallable *c) {
    try {
        return S::evalString(c->capture[0], bindingId(c));
    } catch (...) {
        return {};
    }
}
bool cbAlways(EngineCallable *) { return true; }

const void *const kBoolOps[3] = {reinterpret_cast<const void *>(&cbMove), reinterpret_cast<const void *>(&cbDestroy),
                                 reinterpret_cast<const void *>(&cbInvokeBool)};
std::int32_t cbInvokeInt(EngineCallable *c) {
    try {
        return S::evalInt(c->capture[0], bindingId(c));
    } catch (...) {
        return 0;
    }
}
const void *const kIntOps[3] = {reinterpret_cast<const void *>(&cbMove), reinterpret_cast<const void *>(&cbDestroy),
                                reinterpret_cast<const void *>(&cbInvokeInt)};
const void *const kStringOps[3] = {reinterpret_cast<const void *>(&cbMove),
                                   reinterpret_cast<const void *>(&cbDestroy),
                                   reinterpret_cast<const void *>(&cbInvokeString)};
const void *const kConditionOps[3] = {reinterpret_cast<const void *>(&cbMove),
                                      reinterpret_cast<const void *>(&cbDestroy),
                                      reinterpret_cast<const void *>(&cbAlways)};

struct BindingName {
    std::string_view name;
    int id;
};

constexpr int bb(S::BoolBinding v, int k = 0) { return static_cast<int>(v) + k; }
constexpr int sb(S::StringBinding v, int k = 0) { return static_cast<int>(v) + k; }

constexpr std::array<BindingName, static_cast<int>(S::BoolBinding::Count)> kBoolBindings{{
    {"#levi_vanilla_visible", bb(S::BoolBinding::VanillaVisible)},
    {"#levi_custom_visible", bb(S::BoolBinding::CustomVisible)},
    {"#levi_nav_visible", bb(S::BoolBinding::NavVisible)},
    {"#levi_prev_enabled", bb(S::BoolBinding::PrevEnabled)},
    {"#levi_next_enabled", bb(S::BoolBinding::NextEnabled)},
    {"#levi_false", bb(S::BoolBinding::False)},
    {ui::kSearchBinding, bb(S::BoolBinding::IsLeftTabSearch)},
    {"#levi_slot_0_visible", bb(S::BoolBinding::SlotVisible0, 0)},
    {"#levi_slot_1_visible", bb(S::BoolBinding::SlotVisible0, 1)},
    {"#levi_slot_2_visible", bb(S::BoolBinding::SlotVisible0, 2)},
    {"#levi_slot_3_visible", bb(S::BoolBinding::SlotVisible0, 3)},
    {"#levi_slot_0_selected", bb(S::BoolBinding::SlotSelected0, 0)},
    {"#levi_slot_1_selected", bb(S::BoolBinding::SlotSelected0, 1)},
    {"#levi_slot_2_selected", bb(S::BoolBinding::SlotSelected0, 2)},
    {"#levi_slot_3_selected", bb(S::BoolBinding::SlotSelected0, 3)},
    {"#levi_slot_0_has_item", bb(S::BoolBinding::SlotHasItem0, 0)},
    {"#levi_slot_1_has_item", bb(S::BoolBinding::SlotHasItem0, 1)},
    {"#levi_slot_2_has_item", bb(S::BoolBinding::SlotHasItem0, 2)},
    {"#levi_slot_3_has_item", bb(S::BoolBinding::SlotHasItem0, 3)},
}};

constexpr std::array<BindingName, static_cast<int>(S::IntBinding::Count)> kIntBindings{{
    {"#levi_slot_0_item", static_cast<int>(S::IntBinding::SlotItem0) + 0},
    {"#levi_slot_1_item", static_cast<int>(S::IntBinding::SlotItem0) + 1},
    {"#levi_slot_2_item", static_cast<int>(S::IntBinding::SlotItem0) + 2},
    {"#levi_slot_3_item", static_cast<int>(S::IntBinding::SlotItem0) + 3},
}};

constexpr std::array<BindingName, static_cast<int>(S::StringBinding::Count)> kStringBindings{{
    {ui::kTitleBinding, sb(S::StringBinding::TabLabel)},
    {"#levi_page_text", sb(S::StringBinding::PageText)},
    {"#levi_slot_0_icon", sb(S::StringBinding::SlotIcon0, 0)},
    {"#levi_slot_1_icon", sb(S::StringBinding::SlotIcon0, 1)},
    {"#levi_slot_2_icon", sb(S::StringBinding::SlotIcon0, 2)},
    {"#levi_slot_3_icon", sb(S::StringBinding::SlotIcon0, 3)},
    {"#levi_slot_0_title", sb(S::StringBinding::SlotTitle0, 0)},
    {"#levi_slot_1_title", sb(S::StringBinding::SlotTitle0, 1)},
    {"#levi_slot_2_title", sb(S::StringBinding::SlotTitle0, 2)},
    {"#levi_slot_3_title", sb(S::StringBinding::SlotTitle0, 3)},
}};

void registerBindings(void *screen) {
    auto bind = [&](BindFn fn, const void *const *ops, const BindingName &bn) {
        const std::uint32_t hash = stringHash32(bn.name);
        EngineCallable getter{};
        getter.ops = ops;
        getter.capture[0] = screen;
        getter.capture[1] = reinterpret_cast<void *>(static_cast<std::intptr_t>(bn.id));
        EngineCallable condition{};
        condition.ops = kConditionOps;
        fn(screen, &hash, &getter, &condition);
    };
    for (const auto &bn : kBoolBindings) bind(gCall.bindBool, kBoolOps, bn);
    for (const auto &bn : kStringBindings) bind(gCall.bindString, kStringOps, bn);
    for (const auto &bn : kIntBindings) bind(gCall.bindInt, kIntOps, bn);
}

// ---------------------------------------------------------------------------------------
// Item identity
struct ItemScratch {
    std::array<std::uint64_t, 64> hashes{};
    std::array<std::string_view, 64> names{};
};

const void *itemOf(const void *stack) {
    if (!stack) return nullptr;
    const void *counter = readAt<const void *>(stack, L::kStackItemCounter);
    if (!counter) return nullptr;
    return readAt<const void *>(counter, 0);
}

bool viewOf(const void *stack, ItemView *view, ItemScratch *scratch) {
    const void *item = itemOf(stack);
    if (!item) return false;
    const std::string &name = stringAt(item, L::kItemFullName);
    view->fullName = name;
    view->nameHash = hashedStringHash(name);
    view->aux = readAt<std::int16_t>(stack, L::kStackAux);
    const auto begin = readAt<std::uintptr_t>(item, L::kItemTagsBegin);
    const auto end = readAt<std::uintptr_t>(item, L::kItemTagsEnd);
    std::size_t n = 0;
    if (begin && end > begin && (end - begin) % L::kHashedStringSize == 0) {
        for (std::uintptr_t p = begin; p < end && n < scratch->hashes.size(); p += L::kHashedStringSize) {
            const std::string &tagName = stringAt(reinterpret_cast<const void *>(p), L::kHashedStringText);
            scratch->hashes[n] = hashedStringHash(tagName);
            scratch->names[n] = tagName;
            ++n;
        }
    }
    view->tagHashes = std::span<const std::uint64_t>(scratch->hashes.data(), n);
    view->tagNames = std::span<const std::string_view>(scratch->names.data(), n);
    return true;
}

// ---------------------------------------------------------------------------------------
// Namespace observation for automatic tabs
std::mutex gSeenMutex;
std::unordered_set<std::uint64_t> gSeenNamespaces;

void observe(const void *stack) {
    ItemView view;
    ItemScratch scratch;
    if (!viewOf(stack, &view, &scratch)) return;
    // catalog entry for tab item icons (render id refreshed every time: ids are per world)
    catalog().observe(view, gCall.getIdAux(stack));
    const std::string_view ns = namespaceOf(view.fullName);
    if (ns.empty()) return;
    const std::uint64_t h = hashedStringHash(ns);
    {
        std::lock_guard lock(gSeenMutex);
        if (!gSeenNamespaces.insert(h).second) return;
    }
    if (registry().observeNamespace(ns) && gLog) gLog->info("Creative catalog namespace discovered: {}", ns);
}

// ---------------------------------------------------------------------------------------
// JSON UI composition (asset loads may run on worker threads)
std::mutex gComposeMutex;
std::unordered_map<std::uint64_t, std::string> gComposeCache;

void composeAsset(const void *path, std::string *out) {
    if (!path || !out || out->empty()) return;
    const auto text = assetPathText(path);
    if (!text) return;
    stats().assetReads.fetch_add(1, std::memory_order_relaxed);
    const auto profile = ui::profileForPath(*text);
    if (!profile) return;
    stats().inventoryUiReads.fetch_add(1, std::memory_order_relaxed);
    if (!S::featureOn()) return;
    const std::string p(*text);
    const std::uint64_t key = hashedStringHash(*out) ^ (static_cast<std::uint64_t>(*profile) << 63);
    {
        std::lock_guard lock(gComposeMutex);
        auto it = gComposeCache.find(key);
        if (it != gComposeCache.end()) {
            if (!it->second.empty()) {
                *out = it->second;
                stats().uiFilesComposed.fetch_add(1);
            }
            return;
        }
    }
    std::string error;
    auto result = ui::compose(*out, *profile, &error);
    std::lock_guard lock(gComposeMutex);
    if (result) {
        gComposeCache[key] = result->text;
        *out = std::move(result->text);
        stats().uiFilesComposed.fetch_add(1);
        if (gLog) gLog->info("Composed creative tab UI into {} ({} slots)", p, result->slotsInjected);
    } else {
        gComposeCache[key] = std::string();
        stats().uiComposeSkipped.fetch_add(1);
        if (gLog) gLog->info("Left {} unchanged: {}", p, error);
    }
}

// ---------------------------------------------------------------------------------------
// Detours (no exception may escape into engine frames)
void hkCtor(void *self, void *a1, void *a2, void *a3, void *a4, void *a5, void *a6, void *a7) {
    gOrig.ctor(self, a1, a2, a3, a4, a5, a6, a7);
    try {
        S::onScreenCreated(self);
        registerBindings(self);
        if (stats().screensOpened.fetch_add(1) == 0 && gLog) {
            const auto &st = stats();
            if (st.uiFilesComposed.load() == 0) {
                gLog->warn("Inventory screen opened without composed creative tab UI (pack asset reads {}, "
                           "inventory UI reads {}, skipped {}); tabs appear after the next resource reload or "
                           "game restart",
                           st.assetReads.load(), st.inventoryUiReads.load(), st.uiComposeSkipped.load());
            } else {
                gLog->info("Creative tab UI active ({} inventory UI file(s) composed)", st.uiFilesComposed.load());
            }
        }
    } catch (...) {
        try {
            S::onScreenDestroyed(self);
        } catch (...) {
        }
    }
}

void hkDtor(void *self) {
    try {
        S::onScreenDestroyed(self);
    } catch (...) {
    }
    gOrig.dtor(self);
}

std::uint32_t hkTick(void *self) {
    std::uint32_t result = gOrig.tick(self);
    try {
        if (S::onTick(self) != 0) result |= L::kDirtyBindings;
        if ((gTicks.fetch_add(1, std::memory_order_relaxed) % 1200u) == 1199u) {
            if (api::pruneUnloadedProviders() > 0 && gLog) gLog->info("Removed tabs of unloaded provider libraries");
        }
    } catch (...) {
    }
    return result;
}

std::uint32_t hkNavigationToggle(void *closure, void *event) {
    constexpr std::uint32_t kHandled = 1;
    void *screen = readAt<void *>(closure, L::kNavigationLambdaScreen);
    const int index = readAt<int>(event, L::kToggleEventIndex);
    try {
        if (S::onNavigationToggle(screen, index)) return kHandled;
    } catch (...) {
        if (index >= ui::kPrevPageIndex) return kHandled;  // injected indices never reach the game
    }
    return gOrig.nav(closure, event);
}

void hkSetLeftTab(void *self, int tab, bool persist) {
    try {
        S::beforeSetLeftTab(self, tab);
    } catch (...) {
    }
    gOrig.setLeftTab(self, tab, persist);
}

int hkSearchFilter(void *model, const void *item, int mode) {
    try {
        ItemView view;
        ItemScratch scratch;
        const bool isItem = viewOf(item, &view, &scratch);
        if (auto decision = S::filterDecision(model, isItem ? &view : nullptr)) {
            stats().filterCalls.fetch_add(1, std::memory_order_relaxed);
            return *decision;
        }
    } catch (...) {
    }
    return gOrig.searchFilter(model, item, mode);
}

bool hkPopulate(void *model) {
    const bool finished = gOrig.populate(model);
    if (finished) {
        try {
            const std::string sentinel = S::refreshSentinelFor(model);
            if (!sentinel.empty()) gCall.modelSetSearch(model, sentinel);  // re-filter late entries
        } catch (...) {
        }
    }
    return finished;
}

void hkSetItem(void *model, int slot, const void *item) {
    gOrig.setItem(model, slot, item);
    try {
        observe(item);
        ItemView view;
        ItemScratch scratch;
        if (viewOf(item, &view, &scratch)) {
            S::observeContainerItem(model, view.fullName, view.nameHash);
        }
    } catch (...) {
    }
}

template <GetAssetFn *Orig>
bool hkGetAsset(void *self, const void *path, std::string *out, bool trustedOnly) {
    const bool r = (*Orig)(self, path, out, trustedOnly);
    if (r) {
        try {
            composeAsset(path, out);
        } catch (...) {
        }
    }
    return r;
}

bool hookOne(std::uintptr_t target, void *detour, void **original, pl::log::Logger &log, const char *name) {
    if (pl::memory::hook(reinterpret_cast<void *>(target), detour, original, pl::memory::HookPriority::Normal) != 0 ||
        !*original) {
        log.error("Hook installation failed: {}", name);
        return false;
    }
    gHooks.push_back({reinterpret_cast<void *>(target), detour});
    return true;
}

}  // namespace

bool install(const ResolvedTargets &targets, pl::log::Logger &log) {
    if (gInstalled.load()) return true;
    gLog = &log;
    auto at = [&](const char *name) -> std::uintptr_t {
        auto it = targets.addresses.find(name);
        return it == targets.addresses.end() ? 0 : it->second;
    };
    gCall.tabLabel = reinterpret_cast<TabLabelInvokeFn>(at("CraftingScreenController_tabLabelTextInvoke"));
    gCall.bindBool = reinterpret_cast<BindFn>(at("ScreenController_bindBool"));
    gCall.bindString = reinterpret_cast<BindFn>(at("ScreenController_bindString"));
    gCall.ctrlSetSearch = reinterpret_cast<CtrlSetSearchFn>(at("CraftingContainerManagerController_setSearchString"));
    gCall.modelSetSearch = reinterpret_cast<ModelSetSearchFn>(at("CraftingContainerManagerModel_setSearchString"));
    gCall.isCreative = reinterpret_cast<IsCreativeFn>(at("ClientInstanceScreenModel_isCreative"));
    gCall.bindInt = reinterpret_cast<BindFn>(at("ScreenController_bindInt"));
    gCall.getIdAux = reinterpret_cast<GetIdAuxFn>(at("ItemStackBase_getIdAuxEnchanted"));
    if (!gCall.tabLabel || !gCall.bindBool || !gCall.bindString || !gCall.ctrlSetSearch || !gCall.modelSetSearch ||
        !gCall.isCreative || !gCall.bindInt || !gCall.getIdAux) {
        log.error("Engine call targets incomplete; creative tabs stay disabled");
        return false;
    }
    S::setOps(&kOps);
    struct Spec {
        const char *name;
        void *detour;
        void **original;
    };
    const Spec specs[] = {
        // UI composition first: it must be in place before the inventory definitions load
        {"DirectoryPackAccessStrategy_getAsset", reinterpret_cast<void *>(&hkGetAsset<&gOrigAssetDir>),
         reinterpret_cast<void **>(&gOrigAssetDir)},
        {"BakedPackAccessStrategy_getAsset", reinterpret_cast<void *>(&hkGetAsset<&gOrigAssetBaked>),
         reinterpret_cast<void **>(&gOrigAssetBaked)},
        {"ZipPackAccessStrategy_getAsset", reinterpret_cast<void *>(&hkGetAsset<&gOrigAssetZip>),
         reinterpret_cast<void **>(&gOrigAssetZip)},
        {"CraftingScreenController_ctor", reinterpret_cast<void *>(&hkCtor), reinterpret_cast<void **>(&gOrig.ctor)},
        {"CraftingScreenController_dtor", reinterpret_cast<void *>(&hkDtor), reinterpret_cast<void **>(&gOrig.dtor)},
        {"CraftingScreenController_tick", reinterpret_cast<void *>(&hkTick), reinterpret_cast<void **>(&gOrig.tick)},
        {"CraftingScreenController_navigationTabLambda", reinterpret_cast<void *>(&hkNavigationToggle),
         reinterpret_cast<void **>(&gOrig.nav)},
        {"CraftingScreenController_setLeftSideInventoryTab", reinterpret_cast<void *>(&hkSetLeftTab),
         reinterpret_cast<void **>(&gOrig.setLeftTab)},
        {"CraftingContainerManagerModel_searchFilter", reinterpret_cast<void *>(&hkSearchFilter),
         reinterpret_cast<void **>(&gOrig.searchFilter)},
        {"CraftingContainerManagerModel_populateStep", reinterpret_cast<void *>(&hkPopulate),
         reinterpret_cast<void **>(&gOrig.populate)},
        {"FilteredContainerModel_setItem", reinterpret_cast<void *>(&hkSetItem),
         reinterpret_cast<void **>(&gOrig.setItem)},
    };
    for (const auto &spec : specs) {
        const std::uintptr_t target = at(spec.name);
        if (!target || !hookOne(target, spec.detour, spec.original, log, spec.name)) {
            uninstall();
            return false;
        }
    }
    gInstalled.store(true);
    api::setCapabilities(LCT_CAP_REGISTRY | LCT_CAP_ENGINE | LCT_CAP_JSON_UI | LCT_CAP_ITEM_TAGS |
                         LCT_CAP_AUX_SELECTORS);
    log.info("Creative tab engine integration active ({} hooks)", gHooks.size());
    return true;
}

void uninstall() {
    S::setLifecycleActive(false);
    S::clearAll();
    for (auto it = gHooks.rbegin(); it != gHooks.rend(); ++it) pl::memory::unhook(it->target, it->detour);
    gHooks.clear();
    gOrig = Originals{};
    gOrigAssetDir = gOrigAssetBaked = gOrigAssetZip = nullptr;
    gInstalled.store(false);
    api::setCapabilities(LCT_CAP_REGISTRY | LCT_CAP_ITEM_TAGS | LCT_CAP_AUX_SELECTORS);
}

void setActive(bool active) {
    S::setLifecycleActive(active && gInstalled.load());
    // On disable every open session returns to its vanilla state.  Hooks stay installed as
    // pass-throughs (injected toggle indices must still never reach the game's tab logic) and
    // the library is pinned, so no registered callable can outlive its code.
    if (!active) S::resetAll();
}

bool installed() { return gInstalled.load(); }

}  // namespace lct::engine
