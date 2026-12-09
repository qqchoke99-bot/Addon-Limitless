#include "engine/Sessions.hpp"

#include <atomic>
#include <memory>
#include <mutex>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

#include "core/ItemCatalog.hpp"
#include "core/Pagination.hpp"
#include "core/Registry.hpp"
#include "ui/JsonUiComposer.hpp"

namespace lct::engine::session {

namespace {

const EngineOps *gOps = nullptr;
std::atomic<bool> gLifecycle{false};
std::atomic<bool> gConfigEnabled{true};
std::atomic<bool> gRemember{true};

struct Session {
    void *screen = nullptr;
    std::shared_ptr<const Snapshot> snap;
    std::uint64_t snapGen = 0;
    int page = 0;
    bool active = false;
    bool cleanEquip = false; // M13: vanilla Equipment tab filtered to exclude tacz:* items
    bool searching = false;  // player search inside the active custom tab
    std::string activeId;
    void *model = nullptr;
    std::string savedSearch;
    bool internalSwitch = false;
    bool dirty = true;
    std::string restoreId;
    int restoreTicks = 0;
};

std::recursive_mutex gMutex;
std::unordered_map<void *, std::unique_ptr<Session>> gSessions;

std::mutex gLastMutex;
std::string gLastTab;

struct EquipBucket {
    std::unordered_set<std::uint64_t> hashes;
    bool hasSword = false;
    bool hasArmorOrBow = false;
    bool disqualified = false;
};
std::mutex gEquipMutex;
std::unordered_map<void *, EquipBucket> gEquipBuckets;
std::shared_ptr<const std::unordered_set<std::uint64_t>> gCleanEquipHashes;

struct FilterEntry {
    std::shared_ptr<const CompiledTab> tab;
    std::shared_ptr<const std::unordered_set<std::uint64_t>> cleanEquipSet;
    std::string tabId;
    unsigned flip = 0;
    bool searching = false;  // membership AND the game's own text match
};
std::mutex gFilterMutex;
std::unordered_map<void *, FilterEntry> gFilters;
std::atomic<int> gFilterCount{0};

constexpr std::string_view kSentinelPrefix = "\x1e" "lct\x1f";

void setLast(const std::string &id) {
    std::lock_guard lock(gLastMutex);
    gLastTab = id;
}
std::string last() {
    std::lock_guard lock(gLastMutex);
    return gLastTab;
}

std::string makeSentinel(unsigned flip, const std::string &tabId) {
    std::string s(kSentinelPrefix);
    s += (flip & 1u) ? 'b' : 'a';
    s += tabId;
    return s;
}

bool hasSentinel(const std::string &s) {
    return s.size() >= kSentinelPrefix.size() && s.compare(0, kSentinelPrefix.size(), kSentinelPrefix) == 0;
}

Session *find(void *screen) {
    auto it = gSessions.find(screen);
    return it == gSessions.end() ? nullptr : it->second.get();
}

std::size_t count(const Session &s) { return s.snap ? s.snap->tabs.size() : 0; }

int indexOf(const Session &s, const std::string &id) {
    if (!s.snap) return -1;
    for (std::size_t i = 0; i < s.snap->tabs.size(); ++i)
        if (s.snap->tabs[i]->id == id) return static_cast<int>(i);
    return -1;
}

void sync(Session &s) {
    const std::uint64_t gen = registry().generation();
    if (s.snap && gen == s.snapGen) return;
    s.snap = registry().snapshot();
    s.snapGen = s.snap->generation;
    s.page = pages::clampPage(s.page, count(s));
    s.dirty = true;
}

void eraseFilter(void *model) {
    std::lock_guard lock(gFilterMutex);
    if (gFilters.erase(model)) gFilterCount.fetch_sub(1);
}

void deactivate(Session &s, bool restoreSearch) {
    if (!s.active && !s.cleanEquip) return;
    eraseFilter(s.model);
    void *controller = gOps->controller(s.screen);
    if (restoreSearch && controller) gOps->controllerSetSearch(controller, s.savedSearch);
    s.active = false;
    s.cleanEquip = false;
    s.searching = false;
    s.activeId.clear();
    s.model = nullptr;
    s.dirty = true;
}

std::shared_ptr<const std::unordered_set<std::uint64_t>> currentCleanEquipSet() {
    std::lock_guard lock(gEquipMutex);
    return gCleanEquipHashes;
}

bool activateCleanEquipment(Session &s) {
    auto eq = currentCleanEquipSet();
    if (!eq || eq->size() < 20) return false;
    void *controller = gOps->controller(s.screen);
    if (!controller) return false;
    void *model = gOps->model(controller);
    if (!model) return false;
    if (!s.active && !s.cleanEquip) s.savedSearch = gOps->rawSearch(model);
    unsigned flip = 0;
    {
        std::lock_guard lock(gFilterMutex);
        auto [it, inserted] = gFilters.try_emplace(model);
        if (inserted) gFilterCount.fetch_add(1);
        it->second.tab.reset();
        it->second.cleanEquipSet = eq;
        it->second.tabId = "__vanilla_equip__";
        it->second.searching = false;
        flip = ++it->second.flip;
    }
    s.active = false;
    s.cleanEquip = true;
    s.searching = false;
    s.activeId = "__vanilla_equip__";
    s.model = model;
    s.page = 0;
    if (gOps->leftTab(s.screen) != kTabSearch) {
        s.internalSwitch = true;
        gOps->setLeftTab(s.screen, kTabSearch, true);
        s.internalSwitch = false;
    }
    gOps->controllerSetSearch(controller, makeSentinel(flip, "__vanilla_equip__"));
    s.dirty = true;
    return true;
}

// Opens the search box inside the active custom tab: the search text becomes the player's
// (initially empty) and the predicate keeps only tab members that the game's text match shows.
void enterSearch(Session &s) {
    if (!s.active || s.searching) return;
    void *controller = gOps->controller(s.screen);
    if (!controller) return;
    {
        std::lock_guard lock(gFilterMutex);
        auto it = gFilters.find(s.model);
        if (it == gFilters.end()) return;
        it->second.searching = true;
    }
    s.searching = true;
    gOps->controllerSetSearch(controller, std::string());
    s.dirty = true;
}

bool activate(Session &s, int index) {
    if (!s.snap || index < 0 || index >= static_cast<int>(s.snap->tabs.size())) return false;
    void *controller = gOps->controller(s.screen);
    if (!controller) return false;
    void *model = gOps->model(controller);
    if (!model) return false;
    const auto &def = s.snap->tabs[index];
    if (!s.active && !s.cleanEquip) s.savedSearch = gOps->rawSearch(model);
    unsigned flip = 0;
    {
        std::lock_guard lock(gFilterMutex);
        auto [it, inserted] = gFilters.try_emplace(model);
        if (inserted) gFilterCount.fetch_add(1);
        it->second.tab = s.snap->compiled[index];
        it->second.cleanEquipSet.reset();
        it->second.tabId = def->id;
        it->second.searching = false;
        flip = ++it->second.flip;
    }
    s.active = true;
    s.cleanEquip = false;
    s.searching = false;
    s.activeId = def->id;
    s.model = model;
    s.page = pages::pageOfTab(index);
    if (gOps->leftTab(s.screen) != kTabSearch) {
        s.internalSwitch = true;
        gOps->setLeftTab(s.screen, kTabSearch, true);
        s.internalSwitch = false;
    }
    gOps->controllerSetSearch(controller, makeSentinel(flip, def->id));
    s.dirty = true;
    if (gRemember.load()) setLast(def->id);
    return true;
}

void changePage(Session &s, int delta) {
    sync(s);
    const int target = pages::clampPage(s.page + delta, count(s));
    if (target == s.page) return;
    s.page = target;
    s.dirty = true;
    if (target == 0) {
        // back to the vanilla page: show its first category
        deactivate(s, true);
        setLast({});
        s.internalSwitch = true;
        gOps->setLeftTab(s.screen, kTabConstruction, true);
        s.internalSwitch = false;
        return;
    }
    if (s.active && pages::pageOfTab(indexOf(s, s.activeId)) == target) return;
    activate(s, pages::tabIndex(target, 0, count(s)));
}

void selectSlot(Session &s, int slot) {
    sync(s);
    const int idx = pages::tabIndex(s.page, slot, count(s));
    if (idx < 0) return;
    if (s.active && s.activeId == s.snap->tabs[idx]->id && !s.searching) {
        s.dirty = true;
        return;
    }
    activate(s, idx);  // also closes an open in-tab search
}

void maintain(Session &s) {
    sync(s);
    const bool creative = gOps->isCreative(s.screen);
    if (s.active) {
        if (!featureOn() || !creative) {
            deactivate(s, true);
            s.page = 0;
        } else if (!s.searching && !hasSentinel(gOps->lowerSearch(s.model))) {
            deactivate(s, false);  // the player typed a search: vanilla search owns the model
            s.page = 0;
            setLast({});
        } else {
            const int idx = indexOf(s, s.activeId);
            if (idx < 0) {
                deactivate(s, true);  // the provider removed the shown tab
                s.page = 0;
                setLast({});
            } else {
                bool stale = false;
                {
                    std::lock_guard lock(gFilterMutex);
                    auto it = gFilters.find(s.model);
                    if (it == gFilters.end()) {
                        stale = true;
                    } else if (it->second.tab != s.snap->compiled[idx]) {
                        // definition replaced: while searching swap the members in place (the next
                        // keystroke re-filters with the player's text), otherwise re-filter now
                        if (s.searching) it->second.tab = s.snap->compiled[idx];
                        else stale = true;
                    }
                }
                if (stale) activate(s, idx);
            }
        }
    } else if (s.cleanEquip) {
        if (!featureOn() || !creative) {
            deactivate(s, true);
            s.page = 0;
        } else if (!hasSentinel(gOps->lowerSearch(s.model))) {
            deactivate(s, false);
            s.page = 0;
        } else {
            auto latest = currentCleanEquipSet();
            bool needRefresh = false;
            if (latest) {
                std::lock_guard lock(gFilterMutex);
                auto it = gFilters.find(s.model);
                if (it == gFilters.end() || it->second.cleanEquipSet != latest) {
                    needRefresh = true;
                }
            }
            if (needRefresh) activateCleanEquipment(s);
        }
    } else if (featureOn() && creative && s.page == 0 && gOps->leftTab(s.screen) == kTabEquipment) {
        (void)activateCleanEquipment(s);
    } else if (!featureOn() && s.page != 0) {
        s.page = 0;
        s.dirty = true;
    }
    if (!s.restoreId.empty()) {
        if (featureOn() && creative && gOps->controller(s.screen) && gOps->leftTab(s.screen) == kTabSearch) {
            const int idx = indexOf(s, s.restoreId);
            if (idx >= 0) activate(s, idx);
            s.restoreId.clear();
        } else if (++s.restoreTicks > 40) {
            s.restoreId.clear();
        }
    }
}

bool customUi(const Session &s) { return featureOn() && count(s) > 0 && gOps->isCreative(s.screen); }

}  // namespace

void setOps(const EngineOps *ops) { gOps = ops; }
void setConfigEnabled(bool enabled) { gConfigEnabled.store(enabled); }
void setLifecycleActive(bool active) { gLifecycle.store(active); }
void setRememberLastTab(bool remember) { gRemember.store(remember); }
bool featureOn() { return gLifecycle.load(std::memory_order_relaxed) && gConfigEnabled.load(std::memory_order_relaxed); }

void onScreenCreated(void *screen) {
    auto s = std::make_unique<Session>();
    s->screen = screen;
    if (gRemember.load()) s->restoreId = last();
    std::lock_guard lock(gMutex);
    gSessions[screen] = std::move(s);
}

void onScreenDestroyed(void *screen) {
    std::lock_guard lock(gMutex);
    auto it = gSessions.find(screen);
    if (it == gSessions.end()) return;
    if (it->second->active || it->second->cleanEquip) eraseFilter(it->second->model);
    gSessions.erase(it);
}

std::uint32_t onTick(void *screen) {
    std::lock_guard lock(gMutex);
    Session *s = find(screen);
    if (!s) return 0;
    maintain(*s);
    if (!s->dirty) return 0;
    s->dirty = false;
    return 1;
}

bool onNavigationToggle(void *screen, int index) {
    const bool ours = index == ui::kPrevPageIndex || index == ui::kNextPageIndex ||
                      (index >= ui::kSlotIndexBase && index < ui::kSlotIndexBase + pages::kSlotsPerPage);
    std::lock_guard lock(gMutex);
    Session *s = find(screen);
    if (ours) {
        // never forwarded: these values are not InventoryLeftTabIndex entries
        if (!s || !featureOn() || !gOps->isCreative(screen)) return true;
        if (index == ui::kPrevPageIndex) {
            changePage(*s, -1);
        } else if (index == ui::kNextPageIndex) {
            changePage(*s, +1);
        } else {
            selectSlot(*s, index - ui::kSlotIndexBase);
        }
        s->dirty = true;
        return true;
    }
    if (s && s->cleanEquip && index == kTabEquipment) {
        return true;  // already showing clean Equipment tab
    }
    if (s && featureOn() && gOps->isCreative(screen) && index == kTabEquipment) {
        if (activateCleanEquipment(*s)) {
            setLast({});
            return true;
        }
    }
    if (s && s->active && index == kTabSearch) {
        enterSearch(*s);  // search inside the shown custom tab
        s->dirty = true;
        return true;
    }
    return false;
}

void beforeSetLeftTab(void *screen, int tab) {
    std::lock_guard lock(gMutex);
    Session *s = find(screen);
    if (!s || s->internalSwitch) return;
    const bool wasActive = s->active || s->cleanEquip;
    if (wasActive) {
        deactivate(*s, true);
        setLast({});
    }
    if ((wasActive || tab != kTabSearch) && s->page != 0) {
        s->page = 0;  // vanilla categories live on page 0
        s->dirty = true;
    }
}

bool evalBool(void *screen, int id) {
    std::lock_guard lock(gMutex);
    Session *s = find(screen);
    const int tab = gOps->leftTab(screen);
    if (!s) {
        if (id == static_cast<int>(BoolBinding::VanillaVisible)) return true;
        if (id == static_cast<int>(BoolBinding::IsLeftTabSearch)) return tab == kTabSearch;
        return false;
    }
    sync(*s);
    const bool ui = customUi(*s);
    const std::size_t n = count(*s);
    switch (static_cast<BoolBinding>(id)) {
        case BoolBinding::VanillaVisible: return !(ui && s->page > 0);
        case BoolBinding::CustomVisible: return ui && s->page > 0;
        case BoolBinding::NavVisible: return ui;
        case BoolBinding::PrevEnabled: return ui && s->page > 0;
        case BoolBinding::NextEnabled: return ui && s->page < pages::pageCount(n) - 1;
        case BoolBinding::False: return false;
        case BoolBinding::IsLeftTabSearch: return tab == kTabSearch && ((!s->active && !s->cleanEquip) || s->searching);
        default: break;
    }
    const int vis = static_cast<int>(BoolBinding::SlotVisible0);
    const int sel = static_cast<int>(BoolBinding::SlotSelected0);
    if (id >= vis && id < vis + 4) return ui && pages::tabIndex(s->page, id - vis, n) >= 0;
    if (id >= sel && id < sel + 4) {
        const int idx = pages::tabIndex(s->page, id - sel, n);
        return ui && s->active && idx >= 0 && s->snap->tabs[idx]->id == s->activeId;
    }
    const int item = static_cast<int>(BoolBinding::SlotHasItem0);
    if (id >= item && id < item + 4) {
        const int idx = ui ? pages::tabIndex(s->page, id - item, n) : -1;
        if (idx < 0) return false;
        const auto &def = *s->snap->tabs[idx];
        if (!def.iconTexture.empty() && def.iconItem.empty()) return false;
        return catalog().iconFor(def, *s->snap->compiled[idx], s->snap->generation).has_value();
    }
    return false;
}

std::int32_t evalInt(void *screen, int id) {
    const int item = static_cast<int>(IntBinding::SlotItem0);
    if (id < item || id >= item + 4) return 0;
    std::lock_guard lock(gMutex);
    Session *s = find(screen);
    if (!s) return 0;
    sync(*s);
    const int idx = customUi(*s) ? pages::tabIndex(s->page, id - item, count(*s)) : -1;
    if (idx < 0) return 0;
    return catalog().iconFor(*s->snap->tabs[idx], *s->snap->compiled[idx], s->snap->generation).value_or(0);
}

std::string evalString(void *screen, int id) {
    std::shared_ptr<const Snapshot> snap;
    int page = 0;
    bool active = false;
    bool cleanEquip = false;
    std::string activeId;
    bool ui = false;
    {
        std::lock_guard lock(gMutex);
        Session *s = find(screen);
        if (!s) return id == static_cast<int>(StringBinding::TabLabel) ? gOps->vanillaTitle(screen) : std::string();
        sync(*s);
        snap = s->snap;
        page = s->page;
        active = s->active;
        cleanEquip = s->cleanEquip;
        activeId = s->activeId;
        ui = customUi(*s);
    }
    const std::size_t n = snap ? snap->tabs.size() : 0;
    auto title = [](const TabDef &t) { return t.titleKey.empty() ? t.fallbackTitle : t.titleKey; };
    if (id == static_cast<int>(StringBinding::TabLabel)) {
        if (cleanEquip) return "Equipment";
        if (active)
            for (const auto &t : snap->tabs)
                if (t->id == activeId) return title(*t);
        return gOps->vanillaTitle(screen);
    }
    if (id == static_cast<int>(StringBinding::PageText))
        return std::to_string(page + 1) + " / " + std::to_string(pages::pageCount(n));
    const int icon = static_cast<int>(StringBinding::SlotIcon0);
    const int ttl = static_cast<int>(StringBinding::SlotTitle0);
    if (id >= icon && id < icon + 4) {
        const int idx = ui ? pages::tabIndex(page, id - icon, n) : -1;
        if (idx < 0) return kFallbackIcon;
        const auto &tex = snap->tabs[idx]->iconTexture;
        return tex.empty() ? std::string(kFallbackIcon) : tex;
    }
    if (id >= ttl && id < ttl + 4) {
        const int idx = ui ? pages::tabIndex(page, id - ttl, n) : -1;
        return idx < 0 ? std::string() : title(*snap->tabs[idx]);
    }
    return {};
}

std::optional<int> filterDecision(void *model, const ItemView *item) {
    if (gFilterCount.load(std::memory_order_acquire) == 0) return std::nullopt;
    std::shared_ptr<const CompiledTab> tab;
    std::shared_ptr<const std::unordered_set<std::uint64_t>> cleanEquipSet;
    bool searching = false;
    {
        std::lock_guard lock(gFilterMutex);
        auto it = gFilters.find(model);
        if (it == gFilters.end()) return std::nullopt;
        tab = it->second.tab;
        cleanEquipSet = it->second.cleanEquipSet;
        searching = it->second.searching;
    }
    if (cleanEquipSet) {
        if (!hasSentinel(gOps->lowerSearch(model))) return std::nullopt;
        if (!item) return 3;
        if (item->fullName.starts_with("tacz:")) return 3;
        return cleanEquipSet->contains(item->nameHash) ? 1 : 3;
    }
    if (!tab) return std::nullopt;
    if (searching) {
        // in-tab search: non-members are hidden, members go through the game's text match
        if (!item || !tab->matches(*item)) return 3;
        return std::nullopt;
    }
    if (!hasSentinel(gOps->lowerSearch(model))) return std::nullopt;
    if (!item) return 3;                     // not an item entry: filtered out
    return tab->matches(*item) ? 1 : 3;      // 1: shown (as for an empty search), 3: filtered out
}

void observeContainerItem(void *model, std::string_view fullName, std::uint64_t nameHash) {
    if (!model || fullName.empty()) return;
    std::lock_guard lock(gEquipMutex);
    if (gEquipBuckets.size() > 64 && gEquipBuckets.find(model) == gEquipBuckets.end()) {
        gEquipBuckets.clear();
    }
    auto &b = gEquipBuckets[model];
    if (b.disqualified) return;
    if (fullName == "minecraft:cobblestone" || fullName == "minecraft:oak_planks" ||
        fullName == "minecraft:oak_sapling" || fullName == "minecraft:coal" ||
        fullName == "minecraft:apple" || fullName == "minecraft:dirt") {
        b.disqualified = true;
        b.hashes.clear();
        return;
    }
    if (fullName == "minecraft:diamond_sword" || fullName == "minecraft:iron_sword" || fullName == "minecraft:wooden_sword") {
        b.hasSword = true;
    } else if (fullName == "minecraft:iron_helmet" || fullName == "minecraft:diamond_chestplate" || fullName == "minecraft:bow") {
        b.hasArmorOrBow = true;
    }
    if (!fullName.starts_with("tacz:") && b.hashes.size() < 2048) {
        const bool added = b.hashes.insert(nameHash).second;
        if (added && b.hasSword && b.hasArmorOrBow && b.hashes.size() >= 25) {
            if (!gCleanEquipHashes || b.hashes.size() > gCleanEquipHashes->size()) {
                gCleanEquipHashes = std::make_shared<std::unordered_set<std::uint64_t>>(b.hashes);
            }
        }
    }
}

std::string refreshSentinelFor(void *model) {
    std::lock_guard lock(gFilterMutex);
    auto it = gFilters.find(model);
    if (it == gFilters.end() || it->second.searching) return {};  // player text: game refreshes it
    return makeSentinel(++it->second.flip, it->second.tabId);
}

void resetAll() {
    std::lock_guard lock(gMutex);
    for (auto &[screen, s] : gSessions) {
        deactivate(*s, true);
        s->page = 0;
        s->dirty = true;
    }
}

void clearAll() {
    std::lock_guard lock(gMutex);
    for (auto &[screen, s] : gSessions)
        if (s->active || s->cleanEquip) eraseFilter(s->model);
    gSessions.clear();
}

std::size_t sessionCount() {
    std::lock_guard lock(gMutex);
    return gSessions.size();
}

std::optional<Debug> debugState(void *screen) {
    std::lock_guard lock(gMutex);
    Session *s = find(screen);
    if (!s) return std::nullopt;
    return Debug{s->page, s->active, s->activeId, s->searching};
}

}  // namespace lct::engine::session
