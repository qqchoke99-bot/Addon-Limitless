#pragma once

#include <atomic>
#include <filesystem>
#include <memory>
#include <mutex>
#include <vector>

#include "ll/api/mod/NativeMod.h"

#include "pack/GunPackLoader.h"

namespace tacz {

class TaczMod {

public:
    static TaczMod& getInstance();

    TaczMod();

    [[nodiscard]] ll::mod::NativeMod& getSelf() const { return mSelf; }

    /// @return True if the mod is loaded successfully.
    bool load();

    /// @return True if the mod is enabled successfully.
    bool enable();

    /// @return True if the mod is disabled successfully.
    bool disable();

    /// @return True if the mod is unloaded cleanly (tears down load()-stage hooks).
    bool unload();

    /// Folder scanned for gun packs, the counterpart of Java's `.minecraft/tacz`.
    [[nodiscard]] std::filesystem::path gunPackDir() const { return mSelf.getModDir() / "gunpacks"; }

    // Lock-free acquire read of the active immutable registry snapshot. Retired
    // snapshots remain alive for the mod's lifetime so concurrent readers never UAF.
    [[nodiscard]] pack::GunPackRegistry const& gunPacks() const {
        return *mGunPacksRaw.load(std::memory_order_acquire);
    }

    // Explicit refcounted snapshot for long-lived owners (Lua VM, animation sessions).
    [[nodiscard]] std::shared_ptr<pack::GunPackRegistry const> gunPacksSnapshot() const;

    void reloadGunPacks();

private:
    ll::mod::NativeMod&                                         mSelf;
    mutable std::mutex                                          mGunPacksMutex;
    std::mutex                                                  mReloadMutex;
    std::shared_ptr<pack::GunPackRegistry const>                mGunPacks;
    std::atomic<pack::GunPackRegistry const*>                   mGunPacksRaw{nullptr};
    std::vector<std::shared_ptr<pack::GunPackRegistry const>>   mRetiredPacks;
};

} // namespace tacz
