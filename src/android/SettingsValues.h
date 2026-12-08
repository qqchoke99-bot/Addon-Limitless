// The TaCZ settings that the player can change on Android, and the parsing of the
// strings the launcher hands back.
//
// Kept apart from `ModSettings` so it has no preloader dependency: the parsing rules are
// unit-tested on the host, and the menu registration is just glue around them.

#pragma once

#include <cstddef>
#include <string>

#include "model/TaczConfig.h"

namespace tacz::android {

struct SettingKey {
    char const* key;
    char const* displayName;
    char const* defaultValue;
};

// The key list, in display order.
[[nodiscard]] SettingKey const* settings(std::size_t& count);

// Reads the current value of `key` as the launcher would display it.
[[nodiscard]] std::string settingValue(model::config::ClientConfig const& config,
    std::string const& key);

// Writes one value into `config`. Returns false (leaving `config` untouched) when the
// key is unknown or the value does not parse — a malformed entry must never reset a
// setting to zero.
bool applySettingValue(model::config::ClientConfig& config, std::string const& key,
    std::string const& value);

} // namespace tacz::android
