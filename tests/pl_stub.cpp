// Host definitions for the preloader API the Android sources reference.
//
// Only the pieces the host build actually links are defined: registering input
// callbacks, and the log print entry point (which is silenced).

#include <android/log.h>

#include <pl/Input.hpp>

#include <cstdarg>

extern "C" int __android_log_print(int, char const*, char const*, ...) {
    return 0;
}

namespace pl::input {
namespace {
TouchCallback sTouch;
KeyCallback   sKey;
} // namespace

void registerTouchCallback(TouchCallback callback) { sTouch = std::move(callback); }
void registerKeyCallback(KeyCallback callback) { sKey = std::move(callback); }

} // namespace pl::input

#include <pl/memory/Hook.hpp>
namespace pl::memory {
namespace { FuncPtr sDetour = nullptr; }
int hook(FuncPtr target, FuncPtr detour, FuncPtr* original, HookPriority) {
    sDetour = detour;
    *original = target;
    return 0;
}
namespace test { FuncPtr installedDetour() { return sDetour; } }
}

// Model the owner/duplicate rules in preloader 0.2.3 for lifecycle glue tests.
#include <pl/ModMenu.hpp>
#include <map>
namespace pl::modmenu {
namespace {
std::string sOwner;
bool sRefuseModule = false;
std::string sRefuseButton;
int sModuleAttempts = 0;
std::map<std::string, int> sButtonAttempts;
std::map<std::string, ModuleInfo> sModules;
std::map<std::string, ButtonInfo> sButtons;
}
bool registerModule(ModuleInfo const& info) {
    ++sModuleAttempts;
    if (sRefuseModule || info.moduleId.empty() || info.displayName.empty() ||
        (!info.modId.empty() && info.modId != sOwner) || sModules.contains(info.moduleId)) return false;
    auto copy = info;
    if (copy.modId.empty()) copy.modId = sOwner;
    auto const key = copy.moduleId;
    sModules.emplace(key, std::move(copy));
    return true;
}
void unregisterModule(std::string_view id) {
    std::string key(id);
    sModules.erase(key);
    for (auto it = sButtons.begin(); it != sButtons.end();) {
        if (it->second.moduleId == key) it = sButtons.erase(it); else ++it;
    }
}
bool registerButton(ButtonInfo const& info) {
    ++sButtonAttempts[info.buttonId];
    if (info.buttonId.empty() || info.moduleId.empty() || info.displayName.empty() ||
        info.buttonId == sRefuseButton || sButtons.contains(info.buttonId) ||
        (!info.modId.empty() && info.modId != sOwner)) return false;
    auto const module = sModules.find(info.moduleId);
    if (module != sModules.end() && !info.modId.empty() &&
        !module->second.modId.empty() && info.modId != module->second.modId) return false;
    auto copy = info;
    if (copy.modId.empty()) copy.modId = sOwner;
    auto const key = copy.buttonId;
    sButtons.emplace(key, std::move(copy));
    return true;
}
void unregisterButton(std::string_view id) { sButtons.erase(std::string(id)); }
namespace test {
void reset(std::string owner) {
    sOwner = std::move(owner); sRefuseModule = false; sRefuseButton.clear();
    sModuleAttempts = 0; sButtonAttempts.clear(); sModules.clear(); sButtons.clear();
}
void refuseModule(bool refuse) { sRefuseModule = refuse; }
void refuseButton(std::string id) { sRefuseButton = std::move(id); }
int moduleAttempts() { return sModuleAttempts; }
int buttonAttempts(std::string_view id) { auto i = sButtonAttempts.find(std::string(id)); return i == sButtonAttempts.end() ? 0 : i->second; }
ModuleInfo const* module(std::string_view id) { auto i = sModules.find(std::string(id)); return i == sModules.end() ? nullptr : &i->second; }
ButtonInfo const* button(std::string_view id) { auto i = sButtons.find(std::string(id)); return i == sButtons.end() ? nullptr : &i->second; }
std::size_t buttonCount() { return sButtons.size(); }
}
} // namespace pl::modmenu
