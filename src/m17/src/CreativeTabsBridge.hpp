#pragma once

#include <atomic>
#include <filesystem>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace tacz::android {

struct CreativeTabCatalog {
    // Pairs of (itemId e.g. "tacz:ak47", gunType e.g. "rifle")
    std::vector<std::pair<std::string, std::string>> guns;
    // Ammo item identifiers e.g. "tacz:ammo_762x39"
    std::vector<std::string> ammos;
    // Attachment item identifiers e.g. "tacz:att_scope_acog_ta31" (non-hidden)
    std::vector<std::string> attachments;
    // Extra items (workbenches, targets, target_minecart, ammo_box)
    std::vector<std::string> other;
};

// Integrated LeviCreativeTabs 1.0.3 host + provider bridge.
// - If no external standalone libLeviCreativeTabs.so is loaded, installs the embedded
//   LeviCreativeTabs engine directly inside libtacz_bedrock.so (single-.levipack setup!),
//   excludes "tacz" from auto-namespace fallback tabs (eliminating the single "Tacz" tab bug),
//   and exports LCT_GetAPI for interoperability with other mods.
// - If an external standalone libLeviCreativeTabs.so IS already loaded, skips duplicate hooks
//   and publishes TaCZ's 9 creative tabs to it via the LCT_ApiV1 C ABI.
class CreativeTabsBridge {
public:
    // Called once during PLMod_Load (and safely retried in PLMod_Enable if libminecraftpe.so
    // wasn't mapped yet) BEFORE Minecraft parses ui/inventory_screen*.json.
    void initEngine(const std::filesystem::path& configDir);

    void setEnabled(bool enabled);
    void setCatalog(CreativeTabCatalog catalog);

    // Publishes/refreshes all 9 TaCZ creative tabs synchronously.
    bool trySync();

    // Unregisters provider / pauses embedded hooks on mod disable/unload.
    void shutdown();

    [[nodiscard]] bool isEmbeddedHost() const { return mEmbeddedHost.load(std::memory_order_acquire); }
    [[nodiscard]] bool isPublished() const { return mPublished.load(std::memory_order_acquire); }
    [[nodiscard]] int publishedTabCount() const { return mTabCount.load(std::memory_order_relaxed); }

private:
    std::mutex mMutex;
    std::filesystem::path mConfigDir;
    CreativeTabCatalog mCatalog;
    bool mHasCatalog = false;
    bool mDirty = false;
    bool mEnabled = true;
    bool mEngineAttempted = false;
    bool mUsingExternal = false;
    const void* mApi = nullptr;
    uint64_t mProvider = 0;
    std::atomic<bool> mEmbeddedHost{false};
    std::atomic<bool> mPublished{false};
    std::atomic<int> mTabCount{0};
};

} // namespace tacz::android
