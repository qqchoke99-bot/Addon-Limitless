#pragma once
// Host-only stand-in for the subset of the pinned ModMenu SDK used by TaCZ.
// This does not reproduce Android libc++ object sizes or prove ABI compatibility.
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace pl::modmenu {
enum class ConfigType { Toggle, SliderInt, SliderFloat, Radio, Color, Keybind, Text };
enum class ButtonBehavior { Click, Hold, Toggle };
enum class ButtonEvent { Click, Down, Up, StateChanged, Scroll };
enum class ButtonIconFormat { Auto, Png, Webp, Svg, Resource };
struct ConfigEntry {
    std::string key, displayName;
    ConfigType type{};
    std::string defaultValue, minValue, maxValue, dependsOn;
};
struct ModuleInfo {
    std::string moduleId, displayName, description, modId;
    bool defaultEnabled{};
    bool hideInHudEditor{};
    std::vector<ConfigEntry> configs;
    std::function<void(std::string_view, bool)> onToggle;
    std::function<void(std::string_view, std::string_view, std::string_view)> onConfigChanged;
    std::function<void(std::string_view, std::string_view, bool)> onKeybind;
};
struct ButtonInfo {
    std::string buttonId, moduleId, displayName, modId, label;
    ButtonBehavior behavior{ButtonBehavior::Click};
    bool defaultVisible{true};
    std::uint32_t normalBgColor{}, activeBgColor{}, borderColor{}, textColor{}, activeTextColor{};
    float widthScale{}, heightScale{1.0f};
    ButtonIconFormat iconFormat{ButtonIconFormat::Auto};
    bool hideLabelWhenIconPresent{true};
    std::vector<unsigned char> iconData;
    std::vector<unsigned char> activeIconData;
    std::function<void(std::string_view, ButtonEvent, float)> onEvent;
};
bool registerModule(ModuleInfo const& info);
void unregisterModule(std::string_view id);
bool registerButton(ButtonInfo const& info);
void unregisterButton(std::string_view id);

class ModuleBuilder {
public:
    ModuleBuilder(std::string id, std::string name) { info_.moduleId = std::move(id); info_.displayName = std::move(name); }
    ModuleBuilder& description(std::string s) { info_.description = std::move(s); return *this; }
    ModuleBuilder& modId(std::string s) { info_.modId = std::move(s); return *this; }
    ModuleBuilder& defaultEnabled(bool b) { info_.defaultEnabled = b; return *this; }
    ModuleBuilder& onToggle(decltype(ModuleInfo::onToggle) cb) { info_.onToggle = std::move(cb); return *this; }
    ModuleBuilder& onConfigChanged(decltype(ModuleInfo::onConfigChanged) cb) { info_.onConfigChanged = std::move(cb); return *this; }
    ModuleBuilder& config(std::string key, std::string name, ConfigType type, std::string value = {},
                          std::string min = {}, std::string max = {}, std::string depends = {}) {
        info_.configs.push_back({std::move(key), std::move(name), type, std::move(value),
                                 std::move(min), std::move(max), std::move(depends)});
        return *this;
    }
    bool registerModule() { return pl::modmenu::registerModule(info_); }
private:
    ModuleInfo info_;
};
class ButtonBuilder {
public:
    ButtonBuilder(std::string id, std::string name) { info_.buttonId = std::move(id); info_.displayName = std::move(name); }
    ButtonBuilder& moduleId(std::string id) { info_.moduleId = std::move(id); return *this; }
    ButtonBuilder& label(std::string label) { info_.label = std::move(label); return *this; }
    ButtonBuilder& behavior(ButtonBehavior b) { info_.behavior = b; return *this; }
    ButtonBuilder& defaultVisible(bool v) { info_.defaultVisible = v; return *this; }
    ButtonBuilder& onEvent(decltype(ButtonInfo::onEvent) cb) { info_.onEvent = std::move(cb); return *this; }
    bool registerButton() { return pl::modmenu::registerButton(info_); }
private:
    ButtonInfo info_;
};
namespace test {
void reset(std::string owner);
void refuseModule(bool refuse);
void refuseButton(std::string id);
int moduleAttempts();
int buttonAttempts(std::string_view id);
ModuleInfo const* module(std::string_view id);
ButtonInfo const* button(std::string_view id);
std::size_t buttonCount();
}
} // namespace pl::modmenu
