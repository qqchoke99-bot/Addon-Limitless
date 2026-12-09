#include "android/ModSettings.h"

#include <cstddef>
#include <mutex>
#include <string_view>

#include <pl/ModMenu.hpp>

#include "config/RuntimeConfig.h"
#include "android/GunTick.h"

// The supplied launcher 1.7.2 AArch64 preloader reads onKeybind at this
// offset. An older SDK supplies a shorter structure under the same symbol name.
// Fail at compile time rather than silently passing an incompatible object.
#if defined(__ANDROID__) && defined(__aarch64__)
static_assert(sizeof(pl::modmenu::ConfigEntry) == 152);
static_assert(sizeof(pl::modmenu::ModuleInfo) == 272);
static_assert(offsetof(pl::modmenu::ModuleInfo, onKeybind) == 224);
static_assert(sizeof(pl::modmenu::ButtonInfo) == 272);
#endif

namespace tacz::android {
namespace {

std::mutex sRegistrationMutex;
bool       sRegistered = false;

} // namespace

bool applySetting(std::string const& key, std::string const& value) {
    if (key == "experimental_held_item_probe") {
        bool const enabled = value == "true" || value == "1" || value == "on";
        if (!enabled && value != "false" && value != "0" && value != "off") return false;
        setHeldItemProbeEnabled(enabled);
        return true;
    }
    auto config = config::clientConfig();
    if (!applySettingValue(config, key, value)) return false;
    config.clamp();
    config::setClientConfig(config);
    return true;
}

bool registerModMenu(pl::log::Logger& logger) {
    std::lock_guard lock(sRegistrationMutex);
    if (sRegistered) return true;
    {
        pl::modmenu::ModuleBuilder module{"tacz", "TaCZ"};
        // The preloader assigns the owner from the synchronous lifecycle callback.
        // The installed directory name is the owner ID and can differ from the
        // package's preferred name, so do not hardcode it here.
        module.description("Timeless and Classics Zero — gun behaviour and client settings.")
              .defaultEnabled(true)
              .onToggle([](std::string_view, bool enabled) {
                  setGunModuleEnabled(enabled);
              })
              .onConfigChanged([](std::string_view, std::string_view key, std::string_view value) {
                  applySetting(std::string(key), std::string(value));
              });

        auto const current = config::clientConfig();
        std::size_t count = 0;
        auto const* all = settings(count);
        for (std::size_t i = 0; i < count; ++i) {
            auto const& entry = all[i];
            auto value = settingValue(current, entry.key);
            if (value.empty()) value = entry.defaultValue;
            // The published defaults are the booleans; everything else is free text so
            // the launcher shows the same control it uses for its own options.
            auto const defaultValue = std::string(entry.defaultValue);
            auto const type = defaultValue == "true" || defaultValue == "false"
                                  ? pl::modmenu::ConfigType::Toggle
                                  : pl::modmenu::ConfigType::Text;
            module.config(entry.key, entry.displayName, type, value);
        }
        module.config("experimental_held_item_probe", "Experimental held-item probe (read-only)",
                      pl::modmenu::ConfigType::Toggle, "false");
        sRegistered = module.registerModule();
        if (!sRegistered) {
            logger.warn("TaCZ: the mod menu refused the module registration; check the preloader log");
        } else {
            logger.info("TaCZ: registered the TaCZ Mod Menu module");
        }
    }
    return sRegistered;
}

void unregisterModMenu() {
    std::lock_guard lock(sRegistrationMutex);
    if (sRegistered) {
        pl::modmenu::unregisterModule("tacz");
        sRegistered = false;
    }
    // A new session must explicitly opt in again to the unverified probe.
    setHeldItemProbeEnabled(false);
}

} // namespace tacz::android
