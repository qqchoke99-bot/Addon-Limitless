#include "CreativeTabsBridge.hpp"

#include "LeviCreativeTabsAPI.h"

#ifdef TACZ_EMBED_LCT
#include <dlfcn.h>
#include <pl/Logger.hpp>
#include "api/Api.hpp"
#include "config/Config.hpp"
#include "core/Registry.hpp"
#include "engine/EngineBridge.hpp"
#include "engine/GameProfile.hpp"
#include "engine/Sessions.hpp"
#endif

#include <algorithm>
#include <android/log.h>
#include <cctype>
#include <string>
#include <vector>

namespace tacz::android {
namespace {

constexpr const char* kLogTag = "TaCZTabs";

std::string toLowerAscii(std::string_view s) {
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return out;
}

std::string pickIconItem(const std::vector<std::string>& items, const char* preferred) {
    if (preferred && *preferred) {
        for (const auto& it : items) {
            if (it == preferred) return it;
        }
    }
    return items.empty() ? std::string{} : items.front();
}

void dedupSort(std::vector<std::string>& v) {
    std::sort(v.begin(), v.end());
    v.erase(std::unique(v.begin(), v.end()), v.end());
}

const LCT_ApiV1* findExternalLctApi() {
    void* handle = dlopen("libLeviCreativeTabs.so", RTLD_NOW | RTLD_NOLOAD);
    if (!handle) return nullptr;
    using GetApiFn = const LCT_ApiV1* (*)(uint32_t);
    auto fn = reinterpret_cast<GetApiFn>(dlsym(handle, "LCT_GetAPI"));
    const LCT_ApiV1* api = fn ? fn(LCT_ABI_VERSION) : nullptr;
    dlclose(handle);
    return api;
}

#ifdef TACZ_EMBED_LCT
void pinSelfLibrary() {
    // Embedded LCT hooks register callables inside game ScreenController objects; keep .so mapped.
    Dl_info info{};
    if (dladdr(reinterpret_cast<const void*>(&pinSelfLibrary), &info) && info.dli_fname) {
        (void)dlopen(info.dli_fname, RTLD_NOW | RTLD_NODELETE);
    }
}

void configureEmbeddedSettings(const std::filesystem::path& configDir, bool enabled) {
    lct::config::Settings s;
    if (!configDir.empty()) {
        lct::config::LoadReport rep;
        s = lct::config::loadSettings(configDir / "creative_tabs_config.json", &rep);
    }
    s.enabled = enabled;
    s.autoNamespaceTabs = true;         // Still help other third-party packs get tabs!
    s.autoNamespaceSkipCovered = true;
    s.rememberLastTab = true;
    if (s.maxTabs < 64) s.maxTabs = 64;
    // CRITICAL: Exclude "tacz" from auto-namespace fallback so the ugly single "Tacz" tab
    // can NEVER appear alongside or instead of our 9 dedicated TaCZ weapon/ammo/att tabs!
    if (std::find(s.autoNamespaceExclude.begin(), s.autoNamespaceExclude.end(), "tacz") ==
        s.autoNamespaceExclude.end()) {
        s.autoNamespaceExclude.push_back("tacz");
    }

    lct::config::TabsFile tf;
    if (!configDir.empty()) {
        lct::config::LoadReport trep;
        tf = lct::config::loadTabs(configDir / "creative_tabs.json", &trep);
    }
    lct::engine::session::setConfigEnabled(s.enabled);
    lct::engine::session::setRememberLastTab(s.rememberLastTab);
    if (!s.enabled) lct::engine::session::resetAll();
    lct::registry().setMaxTabs(s.maxTabs);
    lct::registry().setAutoNamespaceOptions(lct::config::toAutoOptions(s, tf));
    if (!tf.tabs.empty()) {
        lct::registry().setConfigTabs(tf.tabs);
    }
}
#endif

} // namespace

void CreativeTabsBridge::initEngine(const std::filesystem::path& configDir) {
    std::lock_guard lock(mMutex);
    if (!configDir.empty()) mConfigDir = configDir;

    // 1. Check if user also has the standalone LeviCreativeTabs .levipack enabled.
    //    If so, defer hooking to it to avoid double-hooking CraftingScreenController!
    if (const LCT_ApiV1* ext = findExternalLctApi()) {
        if (!mUsingExternal) {
            mUsingExternal = true;
            mApi = ext;
            mEmbeddedHost.store(false, std::memory_order_release);
            __android_log_print(
                ANDROID_LOG_INFO, kLogTag,
                "Detected standalone libLeviCreativeTabs.so (ABI v%u); using external host (no duplicate hooks)",
                ext->abi_version
            );
        }
        return;
    }

#ifdef TACZ_EMBED_LCT
    if (lct::engine::installed()) {
        configureEmbeddedSettings(mConfigDir, mEnabled);
        lct::engine::setActive(mEnabled);
        lct::api::setAvailable(true);
        mApi = LCT_GetAPI(LCT_ABI_VERSION);
        mEmbeddedHost.store(true, std::memory_order_release);
        return;
    }

    pinSelfLibrary();
    configureEmbeddedSettings(mConfigDir, mEnabled);

    auto image = lct::engine::findGameModule();
    if (!image) {
        if (!mEngineAttempted) {
            __android_log_print(ANDROID_LOG_INFO, kLogTag, "libminecraftpe.so not mapped yet; deferring embedded CreativeTabs hooks");
            mEngineAttempted = true;
        }
        return;
    }

    std::string err;
    auto targets = lct::engine::resolveTargets(*image, &err);
    if (!targets) {
        __android_log_print(ANDROID_LOG_WARN, kLogTag, "Embedded CreativeTabs disabled (resolveTargets): %s", err.c_str());
        mEngineAttempted = true;
        return;
    }

    auto& logger = pl::log::Logger::getOrCreate("TaCZ-CreativeTabs");
    if (!lct::engine::install(*targets, logger)) {
        __android_log_print(ANDROID_LOG_WARN, kLogTag, "Embedded CreativeTabs hook install failed; leaving vanilla tabs unchanged");
        mEngineAttempted = true;
        return;
    }

    // Activate BEFORE Minecraft loads ui/inventory_screen*.json!
    lct::engine::setActive(mEnabled);
    lct::api::setAvailable(true);
    mApi = LCT_GetAPI(LCT_ABI_VERSION);
    mEmbeddedHost.store(true, std::memory_order_release);
    mDirty = true;
    __android_log_print(
        ANDROID_LOG_INFO, kLogTag,
        "Embedded LeviCreativeTabs 1.0.3 engine installed & active (tacz auto-namespace excluded)"
    );
#else
    // The M17 source archive contains LCT patch files but not the framework.
    // Do not silently imply that embedded creative tabs were installed.
    if (!mEngineAttempted) {
        __android_log_print(ANDROID_LOG_WARN, kLogTag,
            "Embedded LeviCreativeTabs source unavailable; TaCZ tabs require a compatible external provider");
        mEngineAttempted = true;
    }
#endif
}

void CreativeTabsBridge::setEnabled(bool enabled) {
    std::lock_guard lock(mMutex);
    mEnabled = enabled;
#ifdef TACZ_EMBED_LCT
    if (mEmbeddedHost.load(std::memory_order_acquire) && lct::engine::installed()) {
        lct::engine::session::setConfigEnabled(enabled);
        if (!enabled) lct::engine::session::resetAll();
        lct::engine::setActive(enabled);
    }
#endif
}

void CreativeTabsBridge::setCatalog(CreativeTabCatalog catalog) {
    std::lock_guard lock(mMutex);
    mCatalog = std::move(catalog);
    mHasCatalog = true;
    mDirty = true;
}

bool CreativeTabsBridge::trySync() {
    std::lock_guard lock(mMutex);
    if (!mHasCatalog) return false;
    if (mPublished.load(std::memory_order_relaxed) && !mDirty) return true;

    if (!mApi) {
        if (const LCT_ApiV1* ext = findExternalLctApi()) {
            mUsingExternal = true;
            mApi = ext;
            mEmbeddedHost.store(false, std::memory_order_release);
        }
#ifdef TACZ_EMBED_LCT
        else if (lct::engine::installed()) {
            mApi = LCT_GetAPI(LCT_ABI_VERSION);
            mEmbeddedHost.store(true, std::memory_order_release);
        }
#endif
        else {
            const LCT_ApiV1* loaded = LCT_LoadApi();
            if (loaded && loaded->abi_version == LCT_ABI_VERSION) {
                mApi = loaded;
            }
        }
        if (!mApi) return false;
    }

    const auto* api = static_cast<const LCT_ApiV1*>(mApi);
    if (!api->create_provider || !api->upsert_tab) return false;

    if (mProvider == 0) {
        LCT_Provider tok = 0;
        const LCT_Status st = api->create_provider("TaCZ-Bedrock", &tok);
        if (st != LCT_OK || tok == 0) {
            if (st != LCT_UNAVAILABLE) {
                __android_log_print(ANDROID_LOG_WARN, kLogTag, "create_provider failed (status=%d)", st);
            }
            return false;
        }
        mProvider = tok;
    }

    if (api->remove_provider_tabs) {
        (void)api->remove_provider_tabs(mProvider);
    }

    std::vector<std::string> pistols;
    std::vector<std::string> smgs;
    std::vector<std::string> assaultRifles;
    std::vector<std::string> dmrs;
    std::vector<std::string> sniperRifles;
    std::vector<std::string> shotguns;
    std::vector<std::string> machineGuns;
    std::vector<std::string> heavyWeapons;

    for (const auto& [itemId, rawType] : mCatalog.guns) {
        const std::string t = toLowerAscii(rawType);
        if (t == "pistol" || t == "handgun" || t == "revolver") {
            pistols.push_back(itemId);
        } else if (t == "smg" || t == "submachine_gun") {
            smgs.push_back(itemId);
        } else if (t == "rifle" || t == "ar" || t == "assault_rifle") {
            assaultRifles.push_back(itemId);
        } else if (t == "dmr" || t == "marksman") {
            dmrs.push_back(itemId);
        } else if (t == "sniper" || t == "sniper_rifle") {
            sniperRifles.push_back(itemId);
        } else if (t == "shotgun") {
            shotguns.push_back(itemId);
        } else if (t == "mg" || t == "lmg" || t == "machine_gun") {
            machineGuns.push_back(itemId);
        } else {
            // Launchers (rpg7, m320) and custom/unknown heavy weapons
            heavyWeapons.push_back(itemId);
        }
    }

    std::vector<std::string> attachments = mCatalog.attachments;
    std::vector<std::string> bullets = mCatalog.ammos;
    std::vector<std::string> other = mCatalog.other;

    dedupSort(pistols);
    dedupSort(smgs);
    dedupSort(assaultRifles);
    dedupSort(dmrs);
    dedupSort(sniperRifles);
    dedupSort(shotguns);
    dedupSort(machineGuns);
    dedupSort(heavyWeapons);
    dedupSort(attachments);
    dedupSort(bullets);
    dedupSort(other);

    struct TabSpec {
        const char* id;
        const char* titleKey;
        const char* fallbackTitle;
        const char* preferredIcon;
        int32_t priority;
        const std::vector<std::string>* items;
    };

    // The eight gun-only categories are exactly the user-facing set requested.
    // Null title keys force LCT to use these fallback titles, so the old M14
    // language file cannot rename categories to the previous Snipers/LMG/Misc set.
    const TabSpec specs[] = {
        {"tacz:pistols", nullptr, "Pistols", "tacz:deagle", 10, &pistols},
        {"tacz:smg", nullptr, "SMG", "tacz:hk_mp5a5", 20, &smgs},
        {"tacz:assault_rifles", nullptr, "Assault Rifles", "tacz:ak47", 30, &assaultRifles},
        {"tacz:dmr", nullptr, "DMR", "tacz:scar_mk20", 40, &dmrs},
        {"tacz:sniper_rifles", nullptr, "Sniper Rifles", "tacz:ai_awp", 50, &sniperRifles},
        {"tacz:shotguns", nullptr, "Shotguns", "tacz:spas_12", 60, &shotguns},
        {"tacz:machine_guns", nullptr, "Machine Guns", "tacz:m249", 70, &machineGuns},
        {"tacz:heavy_weapons", nullptr, "Heavy Weapons", "tacz:rpg7", 80, &heavyWeapons},
        {"tacz:attachments", "tacz.creative_tab.attachments", "Attachments", "tacz:att_scope_acog_ta31", 90, &attachments},
        {"tacz:bullets", "tacz.creative_tab.bullets", "Bullets", "tacz:ammo_762x39", 100, &bullets},
        {"tacz:other", "tacz.creative_tab.other", "TaCZ Other", "tacz:gun_smith_table", 110, &other},
    };

    static const char* const kLegacyExcluded[] = {
        "tacz:modern_kinetic_gun",
        "tacz:ammo",
        "tacz:attachment",
    };

    // When talking to an EXTERNAL standalone LeviCreativeTabs, attach include_namespaces=["tacz"]
    // on tacz:other (with all other categorized items excluded) so external LCT marks "tacz" as
    // covered and suppresses its single auto-namespace "Tacz" tab too!
    std::vector<const char*> otherExcl;
    if (mUsingExternal) {
        for (const char* x : kLegacyExcluded) otherExcl.push_back(x);
        for (const auto* lst : {&pistols, &smgs, &assaultRifles, &dmrs, &sniperRifles,
                                &shotguns, &machineGuns, &heavyWeapons, &attachments, &bullets}) {
            for (const auto& s : *lst) otherExcl.push_back(s.c_str());
        }
    }
    static const char* const kTaczNs[] = {"tacz"};

    int okCount = 0;
    for (const auto& sp : specs) {
        if (!sp.items || sp.items->empty()) continue;
        std::vector<const char*> ptrs;
        ptrs.reserve(sp.items->size());
        for (const auto& id : *sp.items) {
            ptrs.push_back(id.c_str());
        }
        const std::string iconItem = pickIconItem(*sp.items, sp.preferredIcon);

        LCT_TabV1 tab = LCT_TAB_V1_INIT;
        tab.id = sp.id;
        tab.title_key = sp.titleKey;
        tab.fallback_title = sp.fallbackTitle;
        tab.icon_item = iconItem.empty() ? nullptr : iconItem.c_str();
        tab.priority = sp.priority;
        tab.include_items = LCT_StringList{ptrs.data(), static_cast<uint32_t>(ptrs.size())};
        if (mUsingExternal && std::string_view(sp.id) == "tacz:other") {
            tab.include_namespaces = LCT_StringList{kTaczNs, 1u};
            tab.exclude_items = LCT_StringList{otherExcl.data(), static_cast<uint32_t>(otherExcl.size())};
        } else {
            tab.exclude_items = LCT_StringList{kLegacyExcluded, static_cast<uint32_t>(sizeof(kLegacyExcluded) / sizeof(kLegacyExcluded[0]))};
        }

        const LCT_Status st = api->upsert_tab(mProvider, &tab);
        if (st == LCT_OK) {
            ++okCount;
        } else {
            __android_log_print(
                ANDROID_LOG_WARN, kLogTag,
                "upsert_tab('%s', %zu items) failed (status=%d)",
                sp.id, sp.items->size(), st
            );
        }
    }

    mDirty = false;
    mTabCount.store(okCount, std::memory_order_relaxed);
    mPublished.store(okCount > 0, std::memory_order_release);
    __android_log_print(
        ANDROID_LOG_INFO, kLogTag,
        "Published %d TaCZ Creative tabs (%s host): PST=%zu SMG=%zu AR=%zu DMR=%zu SNP=%zu SG=%zu MG=%zu HW=%zu ATT=%zu AMMO=%zu OTH=%zu",
        okCount,
        mEmbeddedHost.load(std::memory_order_relaxed) ? "embedded" : "external",
        pistols.size(), smgs.size(), assaultRifles.size(), dmrs.size(), sniperRifles.size(),
        shotguns.size(), machineGuns.size(), heavyWeapons.size(), attachments.size(), bullets.size(), other.size()
    );
    return okCount > 0;
}

void CreativeTabsBridge::shutdown() {
    std::lock_guard lock(mMutex);
    if (mApi && mProvider != 0) {
        const auto* api = static_cast<const LCT_ApiV1*>(mApi);
        if (api->destroy_provider) {
            (void)api->destroy_provider(mProvider);
        }
    }
    mProvider = 0;
    mPublished.store(false, std::memory_order_release);
    mTabCount.store(0, std::memory_order_relaxed);
#ifdef TACZ_EMBED_LCT
    if (mEmbeddedHost.load(std::memory_order_acquire) && lct::engine::installed()) {
        lct::engine::setActive(false);
        lct::api::setAvailable(false);
    }
#endif
}

} // namespace tacz::android
