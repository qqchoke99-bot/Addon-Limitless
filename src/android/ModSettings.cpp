#include "android/ModSettings.h"

#include <mutex>
#include <string_view>

#include <pl/ModMenu.hpp>

#include "config/RuntimeConfig.h"

namespace tacz::android {
namespace {

std::once_flag sOnce;
bool           sRegistered = false;

} // namespace

bool applySetting(std::string const& key, std::string const& value) {
    auto config = config::clientConfig();
    if (!applySettingValue(config, key, value)) return false;
    config.clamp();
    config::setClientConfig(config);
    return true;
}

bool registerModMenu(pl::log::Logger& logger) {
    std::call_once(sOnce, [&logger] {
        pl::modmenu::ModuleBuilder module{"tacz", "TaCZ"};
        module.modId("tacz_android")
              .description("Timeless and Classics Zero — gun behaviour and client settings.")
              .defaultEnabled(true)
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
        sRegistered = module.registerModule();
        if (!sRegistered) {
            logger.warn("TaCZ: the mod menu refused the module registration");
        }
    });
    return sRegistered;
}

} // namespace tacz::android
